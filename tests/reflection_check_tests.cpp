// The rules of the water reflection checks (R2 depth stores, R3 culling): header-only, no GPU needed.
#include <cstdio>
#include <cstring>

#include "hle/nvn/reflection_check.h"
#include "hle/nvn/reflection_clip.h"

using namespace dsr::hle::nvn::water;

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            fprintf(stderr, "  FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                          \
        }                                                                        \
    } while (0)

static void SettingBitsStaySeparate() {
    for (auto depth : {DepthMode::Simulate, DepthMode::Drop})
        for (auto cull : {CullMode::Verify, CullMode::Skip})
            for (int bits = 0; bits < 4; ++bits) {
                const auto c = ControlsFor(bits, depth, cull);
                CHECK(c.depth_watch == ((bits & 1) != 0));
                CHECK(c.cull_check == ((bits & 2) != 0));
                CHECK(c.depth_drop == ((bits & 1) && depth == DepthMode::Drop));
                CHECK(c.cull_skip == ((bits & 2) && cull == CullMode::Skip));
            }
}

// #782: a clear pass was predicted safe, then a texture upload split it and the second part loaded its depth.
static void DepthIsKeptWhateverCullingDoes() {
    for (auto cull : {CullMode::Verify, CullMode::Skip})
        for (int bits = 0; bits < 4; ++bits) {
            const auto c = ControlsFor(bits, DepthMode::Simulate, cull);
            const bool predicted = DiscardDepth(600, 0, true, false);
            CHECK(predicted && !DropsDepth(c, predicted));
        }
    const auto drop = ControlsFor(1, DepthMode::Drop, CullMode::Verify);
    CHECK(DropsDepth(drop, true) && !DropsDepth(drop, false));
}

static void ProofSaysWhyItWaits() {
    Proof p;
    p.Observe(5);
    CHECK(p.Blocked() == Proof::NewView);
    p.Observe(6);
    CHECK(p.Blocked() == Proof::Warming);
    p.Observe(7);
    CHECK(p.Blocked() == Proof::Free);
    p.pending = true;
    CHECK(p.Blocked() == Proof::Pending);
    p.Result(true);
    CHECK(p.Blocked() == Proof::Visible);
    Proof q;
    for (uint64_t f : {5, 6, 7, 9}) q.Observe(f);
    CHECK(q.Blocked() == Proof::NewView);
}

static void MotionTellsCameraFromNewMesh() {
    Motion m;
    CHECK(m.See(1, 100, 10) == Motion::NewMesh);
    CHECK(m.See(1, 100, 11) == Motion::Same);
    CHECK(m.See(1, 101, 12) == Motion::Moved);
    CHECK(m.See(1, 101, 20) == Motion::Gap);
    CHECK(m.See(2, 101, 20) == Motion::NewMesh);
    for (uint64_t mesh = 3; mesh < 5000; ++mesh) m.See(mesh, 1, 21);
    CHECK(m.Size() <= Motion::kMax);
}

static void CoverageCountsAViewOnce() {
    Coverage c;
    CHECK(c.Due(7, 10));
    CHECK(c.Mark(7, 10));
    CHECK(!c.Due(7, 10) && !c.Due(7, 129));
    CHECK(c.Due(7, 130));     // the same view again, two seconds later
    CHECK(!c.Mark(7, 130));   // a repeat, not new coverage
    CHECK(!c.Due(7, 131));
    CHECK(c.Due(8, 131));
    for (uint64_t k = 100; k < 100 + 2 * Coverage::kMax; ++k) c.Mark(k, 200);
    CHECK(c.Size() <= Coverage::kMax);
    CHECK(!c.Mark(999999, 201));  // full: never claims new coverage it cannot remember
    CHECK(c.Due(999999, 202));
}

static void BudgetIsPerFrame() {
    CheckBudget b;
    for (unsigned i = 0; i < CheckBudget::kOutside; ++i) CHECK(b.Outside(10));
    CHECK(!b.Outside(10));
    CHECK(b.Outside(11));
    // One control draw a frame, a different one each frame.
    unsigned first = 0, second = 0, taken = 0;
    for (unsigned i = 0; i < 8; ++i) if (b.Control(16)) { first = i; ++taken; }
    for (unsigned i = 0; i < 8; ++i) if (b.Control(17)) { second = i; ++taken; }
    CHECK(taken == 2 && first != second);
    CHECK(b.Outside(17));  // the control draw does not use up the other budget
}

static void OnlyAPredictionCanBeContradicted() {
    CHECK(Contradicts(CheckKind::Proof, true) && Contradicts(CheckKind::Outside, true));
    CHECK(!Contradicts(CheckKind::Control, true));
    CHECK(!Contradicts(CheckKind::Proof, false) && !Contradicts(CheckKind::Outside, false));
}

static void CostIsEstimatedFromSamples() {
    CostSample c;
    unsigned timed = 0;
    for (int i = 0; i < 64; ++i)
        if (c.Next(16)) {
            c.Add(100);
            ++timed;
        }
    CHECK(timed == 4 && c.calls == 64 && c.samples == 4);
    CHECK(c.TotalNs() == 6400);
    CostSample off;
    for (int i = 0; i < 64; ++i) CHECK(!off.Next(0));
    CHECK(off.calls == 64 && off.TotalNs() == 0);
}

static void ProgramsHaveTheirOwnCounters() {
    CHECK(ProgramIndex(0xa083e92aa5b4c639ull) == 0);
    CHECK(ProgramIndex(0xb4279ed4401fd029ull) == 1);
    CHECK(ProgramIndex(0x3d9395ce1628a935ull) == 2);
    CHECK(ProgramIndex(1) < 0 && !ReflectionProgram(1) && ReflectionProgram(0xb4279ed4401fd029ull));
}

static void GroupLimitIsNotMalformedData() {
    struct Vertex { float x, y, z; uint32_t selector; } v[17]{};
    for (unsigned i = 0; i < 17; ++i) v[i].selector = i;
    const auto* data = reinterpret_cast<const uint8_t*>(v);
    ClipProgram::Groups g;
    bool too_many = true;
    CHECK(ClipProgram::GroupVertices(g, data, sizeof(Vertex) * 16, 16, 12, 4, &too_many) && !too_many && g.size() == 16);
    CHECK(!ClipProgram::GroupVertices(g, data, sizeof v, 16, 12, 4, &too_many) && too_many && g.empty());
    CHECK(!ClipProgram::GroupVertices(g, data, sizeof v - 1, 16, 12, 4, &too_many) && !too_many);
}

int RunReflectionCheckTests() {
    SettingBitsStaySeparate();
    DepthIsKeptWhateverCullingDoes();
    ProofSaysWhyItWaits();
    MotionTellsCameraFromNewMesh();
    CoverageCountsAViewOnce();
    BudgetIsPerFrame();
    OnlyAPredictionCanBeContradicted();
    CostIsEstimatedFromSamples();
    ProgramsHaveTheirOwnCounters();
    GroupLimitIsNotMalformedData();
    return failures;
}

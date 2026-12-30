// early_depth.h: in which passes of a frame a depth image is copied before the pass starts. Header-only.
#include <cstdint>
#include <cstdio>

#include "hle/nvn/early_depth.h"

using namespace dsr::hle::nvn;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what, int line) {
    if (ok) return;
    ++g_failures;
    fprintf(stderr, "early_depth_tests.cpp:%d: %s\n", line, what);
}
#define CHECK(c) Check((c), #c, __LINE__)

// One frame of a game reading depth in the passes given (from 0). `written`: depth was written in that pass before
// the read. Returns the splits; `copies` counts the copies made before passes.
struct Game {
    EarlyDepthPlaces places;
    bool several;
    uint64_t now = 1000;
    int copies = 0;
    int Frame(std::initializer_list<int> reads, bool written = false, int passes = 6) {
        int splits = 0;
        now++;
        for (int ord = 0; ord < passes; ord++) {
            bool current = false;
            if (auto* p = places.Due(uint32_t(ord), now)) {
                places.Arm(*p);
                copies++;
                current = true;
            }
            for (int r : reads) {
                if (r != ord) continue;
                if (written) current = false;
                places.Read(current, now);
                if (!current) {
                    splits++;
                    places.Learn(uint32_t(ord), 0x1000, 7, now, !written, several);
                }
            }
        }
        return splits;
    }
};

void TestTwoPasses() {
    Game g{{}, true};
    CHECK(g.Frame({1, 3}) == 2);  // the first time: nothing is known
    for (int i = 0; i < 300; i++) CHECK(g.Frame({1, 3}) == 0);
    CHECK(g.copies == 600);
    // Off, as it was: each split took the other's place, so both went on splitting.
    Game old{{}, false};
    for (int i = 0; i < 50; i++) CHECK(old.Frame({1, 3}) == 2);
    CHECK(old.copies == 0);
}

void TestOnePassIsTheSame() {
    for (bool several : {false, true}) {
        Game g{{}, several};
        CHECK(g.Frame({2}) == 1);
        for (int i = 0; i < 300; i++) CHECK(g.Frame({2}) == 0);
        CHECK(g.copies == 300);
    }
}

void TestNoLongerNeeded() {
    Game g{{}, true};
    g.Frame({1, 3});
    for (int i = 0; i < 500; i++) g.Frame({1});  // pass 3 stops reading depth
    CHECK(g.copies == 500 + 10);  // ten copies nobody read, then none
    CHECK(g.Frame({1, 3}) == 1);  // learned again
    CHECK(g.Frame({1, 3}) == 0);
    // Missing for a few frames only: kept.
    for (int i = 0; i < 9; i++) g.Frame({1});
    CHECK(g.Frame({1, 3}) == 0);
    // With one place it stays as it was: 120 frames.
    Game old{{}, false};
    old.Frame({3});
    for (int i = 0; i < 500; i++) old.Frame({});
    CHECK(old.copies == 120);
}

void TestWrittenInPass() {
    // A copy before the pass can't help: nothing is remembered and none is made.
    Game g{{}, true};
    for (int i = 0; i < 300; i++) CHECK(g.Frame({3}, true) == 1);
    CHECK(g.copies == 0);
    // As it was: tried, then paused.
    Game old{{}, false};
    for (int i = 0; i < 300; i++) old.Frame({3}, true);
    CHECK(old.copies == int(EarlyDepthPlaces::kMissesToRest));
}

void TestRest() {
    // Known from before, then always written: given up, and the other pass is not affected.
    Game g{{}, true};
    g.Frame({1, 3});
    EarlyDepthPlaces& p = g.places;
    for (uint32_t i = 0; i < EarlyDepthPlaces::kMissesToRest; i++) {
        g.now++;
        auto* one = p.Due(1, g.now);
        CHECK(one);
        if (!one) return;
        p.Arm(*one);
        CHECK(p.Read(true, g.now));
        auto* three = p.Due(3, g.now);
        CHECK(three);
        if (!three) return;
        p.Arm(*three);
        CHECK(!p.Read(false, g.now));
        three->frame = g.now;
    }
    CHECK(!p.Due(3, g.now + 1) && p.Due(1, g.now + 1));
    CHECK(p.Describe(3, g.now).resting && !p.Describe(1, g.now).resting);
}

void TestArmed() {
    EarlyDepthPlaces p;
    p.Learn(1, 0x10, 2, 100, true, true);
    p.Learn(3, 0x10, 2, 100, true, true);
    // Copied before pass 1, not read there, copied again before pass 3: the read is that one's alone.
    p.Arm(*p.Due(1, 110));
    p.Arm(*p.Due(3, 110));
    CHECK(p.Read(true, 200));
    CHECK(!p.Read(true, 200));  // a second read of the same copy settles nothing
    CHECK(!p.Due(1, 201) && p.Due(3, 201));
    // Only misses in a row count: one good copy starts them over.
    for (uint32_t i = 0; i < 3 * EarlyDepthPlaces::kMissesToRest; i++) {
        const uint64_t now = 201 + i;
        auto* t = p.Due(3, now);
        CHECK(t);
        if (!t) return;
        p.Arm(*t);
        p.Read(i % 100 == 0, now);
        t->frame = now;
    }
}

void TestDescribe() {
    EarlyDepthPlaces p;
    CHECK(!p.Describe(1, 5).remembered);
    p.Learn(1, 0x10, 2, 5, true, true);
    CHECK(p.Describe(1, 5).remembered && !p.Describe(1, 5).other_pass);
    CHECK(p.Describe(4, 5).remembered && p.Describe(4, 5).other_pass);
    CHECK(!p.Describe(1, 6 + EarlyDepthPlaces::kKeepSeveral).remembered);
}

void TestLimits() {
    // More passes than places: the one not needed for longest goes.
    EarlyDepthPlaces p;
    for (uint32_t i = 0; i < EarlyDepthPlaces::kPlaces; i++) p.Learn(i, 0x10, 2, 100 + i, true, true);
    p.Learn(9, 0x10, 2, 110, true, true);
    CHECK(!p.Due(0, 111) && p.Due(1, 111) && p.Due(9, 111));
    // Read without a copy made before the pass: nothing to settle.
    CHECK(!p.Read(true, 111));
    // Learned again: the same place, with its new copy image.
    p.Learn(9, 0x20, 3, 112, true, true);
    auto* n = p.Due(9, 112);
    CHECK(n && n->snap == 0x20 && n->snap_serial == 3 && p.Due(1, 111));
}
}  // namespace

int RunEarlyDepthTests() {
    TestTwoPasses();
    TestOnePassIsTheSame();
    TestNoLongerNeeded();
    TestWrittenInPass();
    TestRest();
    TestArmed();
    TestDescribe();
    TestLimits();
    return g_failures;
}

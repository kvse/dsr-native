// effect_depth.h: which draws test depth in their shader instead of in hardware. Header-only, so it also runs alone.
#include <cstdio>

#include "hle/nvn/effect_depth.h"

using namespace dsr::hle::nvn;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what, int line) {
    if (ok) return;
    ++g_failures;
    fprintf(stderr, "effect_depth_tests.cpp:%d: %s\n", line, what);
}
#define CHECK(c) Check((c), #c, __LINE__)

// The dust of the Demon Ruins cutscene: blended, tests less-or-equal against the main depth, doesn't write it.
EffectDraw Dust() {
    EffectDraw d;
    d.depth_test = d.blended = d.depth_ready = true;
    d.func = 4;
    return d;
}

void TestSetting() {
    CHECK(!EffectDepthOn(0, true));
    CHECK(EffectDepthOn(1, true));    // default: Qualcomm's own driver only
    CHECK(!EffectDepthOn(1, false));
    CHECK(EffectDepthOn(2, false));   // every driver, for testing
    CHECK(EffectDepthOn(3, true));    // as 1, with draws that have a depth offset
    CHECK(!EffectDepthOn(3, false));
}

void TestWhichDraws() {
    CHECK(TestsEffectInShader(Dust()));
    EffectDraw d = Dust();
    d.depth_test = false;
    CHECK(!TestsEffectInShader(d));
    d = Dust();
    d.depth_write = true;  // a shader test can't replace the write
    CHECK(!TestsEffectInShader(d));
    d = Dust();
    d.blended = false;  // solid things stay on the hardware test
    CHECK(!TestsEffectInShader(d));
    d = Dust();
    d.stencil_test = true;
    CHECK(!TestsEffectInShader(d));
    d = Dust();
    d.depth_offset = true;  // gl_FragCoord.z may not have the offset
    CHECK(!TestsEffectInShader(d));
    d.any_offset = true;    // effect_depth_test = 3
    CHECK(TestsEffectInShader(d));
    d = Dust();
    d.func = 8;  // always: nothing to test
    CHECK(!TestsEffectInShader(d));
    d = Dust();
    d.depth_ready = false;  // not written yet, or a clear is pending: a copy would force a separate clear
    CHECK(!TestsEffectInShader(d));
}

// Build #829 did nothing: every dust draw has the offset switched on. Only an offset that moves something counts.
void TestOffset() {
    CHECK(!MovesDepth(false, 0, 0));
    CHECK(!MovesDepth(false, 1, 4));
    CHECK(!MovesDepth(true, 0, 0));
    CHECK(MovesDepth(true, 1.5f, 0));
    CHECK(MovesDepth(true, 0, -2));
}

void TestSplitLimit() {
    EffectDraw d = Dust();
    d.splits_pass = true;
    d.splits_this_frame = kMaxEffectSplits - 1;
    CHECK(TestsEffectInShader(d));
    d.splits_this_frame = kMaxEffectSplits;
    CHECK(!TestsEffectInShader(d));
    d.splits_pass = false;  // the copy is current: costs nothing, whatever was split before
    CHECK(TestsEffectInShader(d));
}
}  // namespace

int RunEffectDepthTests() {
    TestSetting();
    TestWhichDraws();
    TestOffset();
    TestSplitLimit();
    return g_failures;
}

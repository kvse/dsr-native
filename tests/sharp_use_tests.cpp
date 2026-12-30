// sharp_use.h: when a draw has to look for sharp HUD images among its textures. Header-only, so it also runs alone.
#include <cstdint>
#include <cstdio>

#include "hle/nvn/sharp_use.h"

using dsr::hle::nvn::SharpUse;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what, int line) {
    if (ok) return;
    ++g_failures;
    fprintf(stderr, "sharp_use_tests.cpp:%d: %s\n", line, what);
}
#define CHECK(c) Check((c), #c, __LINE__)

// The 3D world is drawn before the HUD: no sharp image yet, nothing to look for.
void TestWorldBeforeHud() {
    SharpUse use;
    for (int i = 0; i < 1000; ++i) CHECK(!use.MustLook());
    CHECK(use.skipped == 1000 && use.looked == 0);
}

// The game copies the HUD's image into the one it shows with an ordinary draw: from the HUD's start on every draw looks.
void TestCopyAfterHudIsFound() {
    SharpUse use;
    CHECK(!use.MustLook());
    use.Start();
    CHECK(use.MustLook());
    CHECK(use.MustLook());
    CHECK(use.looked == 2 && use.skipped == 1);
}

// Each frame starts without sharp images, however many the last one had.
void TestEveryFrameStartsOver() {
    SharpUse use;
    for (int frame = 0; frame < 3; ++frame) {
        CHECK(!use.MustLook());
        use.Start();
        use.Start();
        CHECK(use.MustLook());
        use.FrameEnd();
    }
    CHECK(use.looked == 3 && use.skipped == 3);
}
}  // namespace

int RunSharpUseTests() {
    TestWorldBeforeHud();
    TestCopyAfterHudIsFound();
    TestEveryFrameStartsOver();
    return g_failures;
}

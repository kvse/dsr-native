// The touch controls' A / B / X / Y send what the game's button icons show (hle/input.h, #184).
#include <cstdint>
#include <cstdio>

#include "hle/input.h"

using namespace dsr::input;

static int g_failed = 0;
#define EXPECT(c) \
    do { \
        if (!(c)) { \
            printf("touch_face: line %d: %s\n", __LINE__, #c); \
            g_failed++; \
        } \
    } while (0)

int RunTouchFaceTests() {
    g_failed = 0;
    // Xbox or PlayStation icons with the swap on: the game shows A for the Switch's B, and so on.
    EXPECT(SwapFaceButtons(kA) == kB);
    EXPECT(SwapFaceButtons(kB) == kA);
    EXPECT(SwapFaceButtons(kX) == kY);
    EXPECT(SwapFaceButtons(kY) == kX);
    // Several at once, and every other button stays.
    EXPECT(SwapFaceButtons(kA | kX | kZR) == (kB | kY | kZR));
    EXPECT(SwapFaceButtons(kA | kB) == (kA | kB));
    const uint64_t others = 0xFFFFull & ~uint64_t(kA | kB | kX | kY);
    EXPECT(SwapFaceButtons(others) == others);
    EXPECT(SwapFaceButtons(0) == 0);
    return g_failed;
}

// Copies of the picture nobody reads (hle/nvn/copy_use.h) and when a frame is split (hle/nvn/split_auto.h).
#include <cstdio>

#include "hle/nvn/copy_use.h"
#include "hle/nvn/split_auto.h"

using dsr::hle::nvn::CopyUse;
using dsr::hle::nvn::SplitFrames;

static int g_failed = 0;
#define EXPECT(c) \
    do { \
        if (!(c)) { \
            printf("copy_use: line %d: %s is false\n", __LINE__, #c); \
            g_failed++; \
        } \
    } while (0)

int RunCopyUseTests() {
    g_failed = 0;
    {
        // Never read: left out once kLearn copies in a row went unread, not before.
        CopyUse u;
        bool early = false;
        for (uint32_t i = 0; i < CopyUse::kLearn; i++) early |= u.Copy();
        EXPECT(!early);
        EXPECT(u.Copy());
        EXPECT(u.Copy());
        // Read after all: said once (the reader got an old picture), and never left out again.
        EXPECT(u.Read());
        EXPECT(!u.Read());
        bool again = false;
        for (uint32_t i = 0; i < CopyUse::kLearn * 3; i++) again |= u.Copy();
        EXPECT(!again);
    }
    {
        // Read every time: always drawn.
        CopyUse u;
        bool skipped = false, late = false;
        for (uint32_t i = 0; i < CopyUse::kLearn * 3; i++) {
            skipped |= u.Copy();
            late |= u.Read();
        }
        EXPECT(!skipped);
        EXPECT(!late);
    }
    {
        // Read now and then: the count starts over at every read.
        CopyUse u;
        bool skipped = false;
        for (uint32_t i = 0; i < CopyUse::kLearn * 4; i++) {
            skipped |= u.Copy();
            if (i % (CopyUse::kLearn / 2) == 0) u.Read();
        }
        EXPECT(!skipped);
    }
    // Known exactly (at least = at most): off above 90 %, on again below 75 %, as before.
    EXPECT(SplitFrames(true, 0.90, 0.90, 0.3));
    EXPECT(!SplitFrames(true, 0.91, 0.91, 0.3));
    EXPECT(!SplitFrames(false, 0.75, 0.75, 0.3));
    EXPECT(SplitFrames(false, 0.74, 0.74, 0.3));
    // Slow submissions: never.
    EXPECT(!SplitFrames(true, 0.10, 0.10, 0.6));
    EXPECT(!SplitFrames(false, 0.10, 0.10, 0.6));
    // Known as a range: changed only when all of it says so.
    EXPECT(SplitFrames(true, 0.60, 0.99, 0.3));
    EXPECT(!SplitFrames(false, 0.60, 0.99, 0.3));
    return g_failed;
}

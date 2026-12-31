// capture_parts.h: which parts of a captured frame differ from a played one. Header-only, so it also runs alone.
#include <cstdio>
#include <initializer_list>

#include "hle/nvn/capture_parts.h"

using namespace dsr::hle::nvn;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what, int line) {
    if (ok) return;
    ++g_failures;
    fprintf(stderr, "capture_parts_tests.cpp:%d: %s\n", line, what);
}
#define CHECK(c) Check((c), #c, __LINE__)

void TestCaptureParts() {
    // Frames that are not captured are never changed, whatever the setting.
    for (int setting = 0; setting < 8; setting++)
        for (int part : {kCaptureClears, kCaptureDepthCopies, kCaptureCounts})
            CHECK(!CaptureChanges(false, setting, part));
    // The default: a captured frame is drawn like a played one.
    CHECK(!CaptureChanges(true, 0, kCaptureClears));
    CHECK(!CaptureChanges(true, 0, kCaptureDepthCopies));
    CHECK(!CaptureChanges(true, 0, kCaptureCounts));
    // Each part comes back on its own, to find the one that opens holes.
    CHECK(CaptureChanges(true, 1, kCaptureClears));
    CHECK(!CaptureChanges(true, 1, kCaptureDepthCopies));
    CHECK(!CaptureChanges(true, 1, kCaptureCounts));
    CHECK(CaptureChanges(true, 2, kCaptureDepthCopies));
    CHECK(!CaptureChanges(true, 2, kCaptureClears));
    CHECK(CaptureChanges(true, 4, kCaptureCounts));
    CHECK(!CaptureChanges(true, 4, kCaptureClears));
    // 7: captures as they were up to now.
    for (int part : {kCaptureClears, kCaptureDepthCopies, kCaptureCounts}) CHECK(CaptureChanges(true, 7, part));
}
}  // namespace

int RunCapturePartsTests() {
    TestCaptureParts();
    return g_failures;
}

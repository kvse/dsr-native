// depth_split.h: why a render pass was split to copy its depth for a shader, and whether that was avoidable.
// Header-only, so it also runs alone.
#include <cstdint>
#include <cstdio>
#include <string>

#include "hle/nvn/depth_split.h"

using namespace dsr::hle::nvn;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what, int line) {
    if (ok) return;
    ++g_failures;
    fprintf(stderr, "depth_split_tests.cpp:%d: %s\n", line, what);
}
#define CHECK(c) Check((c), #c, __LINE__)
bool Has(const std::string& s, const char* part) { return s.find(part) != std::string::npos; }

// A split in a pass that loaded its depth, where nothing wrote depth since and no copy was asked for at its start.
SplitFacts Plain() {
    SplitFacts f;
    f.copied = true;
    f.copy_writes = 4;
    f.pass_writes = f.writes = 5;
    return f;
}

void TestKinds() {
    SplitFacts f = Plain();
    CHECK(ClassifySplit(f) == SplitKind::NotRemembered);
    // This image was not written since its copy, only another one was: no copy was needed at all.
    f.copy_writes = 5;
    CHECK(ClassifySplit(f) == SplitKind::CopyStillGood);
    f.copied = false;  // the same numbers without a copy mean nothing
    CHECK(ClassifySplit(f) == SplitKind::NotRemembered);
    // Depth was written in this pass before the read: a copy from its start would be wrong, whatever else holds.
    f = Plain();
    f.writes = 6;
    f.remembered = f.resting = f.other_pass = f.cleared = true;
    CHECK(ClassifySplit(f) == SplitKind::WrittenInPass);
    // The pass began by clearing: before it, the image held something else.
    f = Plain();
    f.cleared = f.remembered = f.resting = true;
    CHECK(ClassifySplit(f) == SplitKind::Cleared);
}

void TestWhyNoEarlyCopy() {
    SplitFacts f = Plain();
    f.remembered = true;
    CHECK(ClassifySplit(f) == SplitKind::OtherReason);
    f.other_pass = true;  // the one remembered place is another pass of the frame
    CHECK(ClassifySplit(f) == SplitKind::OtherPass);
    f.resting = true;  // turned off for a while, wherever it was
    CHECK(ClassifySplit(f) == SplitKind::Resting);
}

void TestAvoidable() {
    int avoidable = 0;
    for (int k = 0; k < int(SplitKind::Count); k++) avoidable += Avoidable(SplitKind(k));
    CHECK(avoidable == int(SplitKind::Count) - 2);
    CHECK(!Avoidable(SplitKind::WrittenInPass) && !Avoidable(SplitKind::Cleared));
    for (const char* n : kSplitKindNames) CHECK(n && *n);
}

void TestStats() {
    SplitStats s;
    CHECK(s.Empty());
    // A frame with water: two splits, one of them reopened on the same targets.
    s.Split(SplitKind::CopyStillGood, 1280, 720, 0xab, 2);
    s.PassStarted(true);
    s.Split(SplitKind::WrittenInPass, 1280, 720, 0xcd, 3);
    s.PassStarted(false);
    s.PassStarted(true);  // reopened by something else: not this split's
    s.EndFrame(true);
    // Two frames without: one split.
    s.Split(SplitKind::CopyStillGood, 1280, 720, 0xab, 2);
    s.EndFrame(false);
    s.PassStarted(true);  // the next frame's first pass does not belong to a split of the last one
    s.EndFrame(false);
    CHECK(!s.Empty());
    const std::string r = s.Report();
    CHECK(Has(r, "3 splits, 2 avoidable"));
    CHECK(Has(r, "copy was still good 2 (1 reopened)"));
    CHECK(Has(r, "depth written in the pass 1 (0 reopened)"));
    CHECK(!Has(r, "resting"));
    CHECK(Has(r, "with water 2.00 splits a frame (1 frames), without 0.50 (2 frames)"));
    const std::string p = s.Places();
    CHECK(Has(p, "1280x720 pass 2 fs 00000000000000ab: 2, copy was still good"));
    CHECK(p.find("00000000000000ab") < p.find("00000000000000cd"));  // most frequent first
    s.Reset();
    CHECK(s.Empty() && s.Places().empty());
}

void TestStaysSmall() {
    SplitStats s;
    for (uint64_t i = 0; i < 5000; i++) s.Split(SplitKind::Resting, 1, 1, i, 1);
    CHECK(s.places() <= SplitStats::kMaxPlaces);
    CHECK(Has(s.Report(), "5000 splits, 5000 avoidable"));
}
}  // namespace

int RunDepthSplitTests() {
    TestKinds();
    TestWhyNoEarlyCopy();
    TestAvoidable();
    TestStats();
    TestStaysSmall();
    return g_failures;
}

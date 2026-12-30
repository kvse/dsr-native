// lookup_memo.h and geo_timing.h: what a draw remembers about its textures, and what the geometry step reports.
// Header-only, so it also runs alone.
#include <cstdint>
#include <cstdio>

#include "hle/nvn/geo_timing.h"
#include "hle/nvn/lookup_memo.h"

using namespace dsr::hle::nvn;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what, int line) {
    if (ok) return;
    ++g_failures;
    fprintf(stderr, "draw_lookup_tests.cpp:%d: %s\n", line, what);
}
#define CHECK(c) Check((c), #c, __LINE__)

void TestMemoRemembers() {
    LookupMemo<int, 16> memo;
    CHECK(!memo.Find(0) && !memo.Find(5));  // key 0 is a key like any other: nothing is found in an empty table
    memo.Insert(5, 50);
    memo.Insert(0, 7);
    CHECK(memo.Find(5) && *memo.Find(5) == 50);
    CHECK(memo.Find(0) && *memo.Find(0) == 7);
    memo.Insert(5, 51);
    CHECK(memo.Find(5) && *memo.Find(5) == 51);
}

// An image was replaced: nothing found before may be used, what is found from then on may.
void TestMemoForgets() {
    LookupMemo<int, 16> memo;
    memo.Insert(5, 50);
    memo.Insert(6, 60);
    memo.Forget();
    CHECK(!memo.Find(5) && !memo.Find(6));
    memo.Insert(5, 52);
    CHECK(memo.Find(5) && *memo.Find(5) == 52);
    CHECK(!memo.Find(6));
}

// More keys than places: an entry may be lost, but never answers for another key.
void TestMemoNeverMixesKeys() {
    LookupMemo<uint64_t, 16> memo;
    int found = 0;
    for (uint64_t k = 0; k < 1000; ++k) {
        memo.Insert(k << 20 | k, k);
        CHECK(memo.Find(k << 20 | k) && *memo.Find(k << 20 | k) == k);
    }
    for (uint64_t k = 0; k < 1000; ++k)
        if (const uint64_t* v = memo.Find(k << 20 | k)) {
            ++found;
            CHECK(*v == k);
        }
    CHECK(found > 0 && found <= 16);
}

void TestGeoOutcome() {
    const GeoCounters b{10, 20, 30, 40, 50, 60, 70};
    auto after = [&](auto change) {
        GeoCounters a = b;
        change(a);
        return GeoOutcomeOf(b, a);
    };
    CHECK(after([](GeoCounters& a) { a.reused++; }) == GeoOutcome::SameList);
    CHECK(after([](GeoCounters& a) { a.reused++; a.watched++; }) == GeoOutcome::Watched);
    CHECK(after([](GeoCounters& a) { a.reused++; a.hashed_ahead++; }) == GeoOutcome::HashedAhead);
    CHECK(after([](GeoCounters& a) { a.reused++; a.hashed_here++; }) == GeoOutcome::HashedHere);
    // New geometry is hashed as well: the copy is what it is reported as.
    CHECK(after([](GeoCounters& a) { a.copied++; a.hashed_here++; }) == GeoOutcome::Copied);
    CHECK(after([](GeoCounters& a) { a.rewritten++; a.streamed += 64; }) == GeoOutcome::StreamedCopy);
    CHECK(after([](GeoCounters& a) { a.rewritten++; }) == GeoOutcome::StreamedReuse);
    // Changed for the second time just now: hashed, then streamed.
    CHECK(after([](GeoCounters& a) { a.rewritten++; a.hashed_ahead++; a.streamed += 64; }) == GeoOutcome::StreamedCopy);
    CHECK(after([](GeoCounters&) {}) == GeoOutcome::Other);
}

void TestRewriteWatch() {
    RewriteWatch w;
    w.Look(1, 100, 10);  // first look: nothing to compare with
    CHECK(w.same_bytes == 0 && w.changed_bytes == 0 && w.settled_bytes == 0);
    w.Look(1, 101, 10);
    CHECK(w.changed_bytes == 10 && w.same_bytes == 0);
    for (unsigned i = 0; i < RewriteWatch::kSettled; ++i) w.Look(1, 101, 10);
    CHECK(w.same_bytes == 10 * RewriteWatch::kSettled && w.settled_bytes == 10);
    w.Look(1, 101, 10);
    CHECK(w.settled_bytes == 20);
    w.Look(1, 102, 10);  // written again: no longer settled
    w.Look(1, 102, 10);
    CHECK(w.settled_bytes == 20 && w.changed_bytes == 20);
    w.Look(2, 102, 10);  // another range with the same content
    CHECK(w.changed_bytes == 20 && w.same_bytes == 10 * (RewriteWatch::kSettled + 2));
    w.ResetStats();
    CHECK(w.same_bytes == 0 && w.changed_bytes == 0 && w.settled_bytes == 0);
    w.Look(1, 102, 10);  // the report forgets the numbers, not the ranges
    CHECK(w.same_bytes == 10);
}

void TestRewriteWatchStaysSmall() {
    RewriteWatch w;
    for (uint64_t k = 0; k < 5 * RewriteWatch::kMaxRanges; ++k) w.Look(k, k, 1);
    CHECK(w.ranges() <= RewriteWatch::kMaxRanges);
}
}  // namespace

int RunDrawLookupTests() {
    TestMemoRemembers();
    TestMemoForgets();
    TestMemoNeverMixesKeys();
    TestGeoOutcome();
    TestRewriteWatch();
    TestRewriteWatchStaysSmall();
    return g_failures;
}

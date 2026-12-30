// lookup_memo.h: what a draw remembers about its textures.
// Header-only, so it also runs alone.
#include <cstdint>
#include <cstdio>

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

}  // namespace

int RunDrawLookupTests() {
    TestMemoRemembers();
    TestMemoForgets();
    TestMemoNeverMixesKeys();
    return g_failures;
}

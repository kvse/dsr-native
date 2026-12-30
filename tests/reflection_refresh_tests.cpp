// reflection_refresh.h: when the water's reflection is drawn, reused or left out. Header-only, so it also runs alone.
#include <cstdint>
#include <cstdio>

#include "hle/nvn/reflection_refresh.h"

using namespace dsr::hle::nvn::water;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what, int line) {
    if (ok) return;
    ++g_failures;
    fprintf(stderr, "reflection_refresh_tests.cpp:%d: %s\n", line, what);
}
#define CHECK(c) Check((c), #c, __LINE__)

constexpr uint64_t kSource = 7;

void TestSettingValues() {
    CHECK(ReflectionsFor(-1) == Reflections::Original && ReflectionsFor(0) == Reflections::Original);
    CHECK(ReflectionsFor(1) == Reflections::HalfRate);
    CHECK(ReflectionsFor(2) == Reflections::Off && ReflectionsFor(3) == Reflections::Original);
}

void TestOriginalAlwaysDraws() {
    Refresh r;
    for (uint64_t f = 10; f < 20; ++f) CHECK(r.Begin(Reflections::Original, f, kSource, true) == Refresh::Draw);
}

void TestOffNeverDraws() {
    Refresh r;
    CHECK(r.Begin(Reflections::Off, 10, kSource, false) == Refresh::Blank);
    CHECK(r.Begin(Reflections::Off, 10, kSource, true) == Refresh::Blank);
    CHECK(r.Begin(Reflections::Off, 11, kSource, true) == Refresh::Blank);
}

void TestHalfRateAlternates() {
    Refresh r;
    for (uint64_t f = 10; f < 30; ++f)
        CHECK(r.Begin(Reflections::HalfRate, f, kSource, true) == (f % 2 ? Refresh::Reuse : Refresh::Draw));
}

// Nothing usable was kept (first frame, new image, every draw left out): draw.
void TestNothingKept() {
    Refresh r;
    CHECK(r.Begin(Reflections::HalfRate, 10, kSource, false) == Refresh::Draw);
    CHECK(r.Begin(Reflections::HalfRate, 11, kSource, false) == Refresh::Draw);
    CHECK(r.Begin(Reflections::HalfRate, 12, kSource, true) == Refresh::Reuse);
}

// The water was out of view for a while, or the game made a new target: the kept image shows something old.
void TestOldImageIsNotReused() {
    Refresh r;
    CHECK(r.Begin(Reflections::HalfRate, 10, kSource, true) == Refresh::Draw);
    CHECK(r.Begin(Reflections::HalfRate, 12, kSource, true) == Refresh::Draw);
    CHECK(r.Begin(Reflections::HalfRate, 13, kSource + 1, true) == Refresh::Draw);
    CHECK(r.Begin(Reflections::HalfRate, 14, kSource + 1, true) == Refresh::Reuse);
}

// Two waters in one frame share the kept image: neither may show the other's reflection.
void TestTwoWatersAlwaysDraw() {
    Refresh r;
    CHECK(r.Begin(Reflections::HalfRate, 10, kSource, true) == Refresh::Draw);
    CHECK(r.Begin(Reflections::HalfRate, 11, kSource, true) == Refresh::Reuse);
    CHECK(r.Begin(Reflections::HalfRate, 11, kSource, true) == Refresh::Draw);  // the second one appears
    for (uint64_t f = 12; f < 16; ++f) {
        CHECK(r.Begin(Reflections::HalfRate, f, kSource, true) == Refresh::Draw);
        CHECK(r.Begin(Reflections::HalfRate, f, kSource, true) == Refresh::Draw);
    }
    CHECK(r.Begin(Reflections::HalfRate, 16, kSource, true) == Refresh::Draw);   // one again: its own image first
    CHECK(r.Begin(Reflections::HalfRate, 17, kSource, true) == Refresh::Reuse);
}
}  // namespace

int RunReflectionRefreshTests() {
    TestSettingValues();
    TestOriginalAlwaysDraws();
    TestOffNeverDraws();
    TestHalfRateAlternates();
    TestNothingKept();
    TestOldImageIsNotReused();
    TestTwoWatersAlwaysDraw();
    return g_failures;
}

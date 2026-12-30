// pass_method.h and driver_cost.h: which drivers get prepared render passes, and what the timing of the driver's calls
// reports. Header-only, so it also runs alone.
#include <cstdint>
#include <cstdio>
#include <string>

#include "hle/nvn/driver_cost.h"
#include "hle/nvn/pass_method.h"

using namespace dsr::hle::nvn;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what, int line) {
    if (ok) return;
    ++g_failures;
    fprintf(stderr, "driver_cost_tests.cpp:%d: %s\n", line, what);
}
#define CHECK(c) Check((c), #c, __LINE__)
bool Has(const std::string& s, const char* part) { return s.find(part) != std::string::npos; }

constexpr uint32_t kQualcomm = 0x5143, kArm = 0x13B5, kImagination = 0x1010, kSamsung = 0x144D;

void TestPassMethod() {
    // Every Adreno on Qualcomm's own driver, whatever the model.
    CHECK(ChoosePasses(true, kQualcomm, "Adreno (TM) 740", false, true) == PassMethod::Qualcomm);
    CHECK(ChoosePasses(true, kQualcomm, "Adreno (TM) 810", false, true) == PassMethod::Qualcomm);
    // Turnip starts a pass cheaply; so nothing changes there, nor on other GPUs.
    CHECK(ChoosePasses(true, kQualcomm, "Turnip Adreno (TM) 740", false, true) == PassMethod::Dynamic);
    CHECK(ChoosePasses(true, kArm, "Mali-G57", false, true) == PassMethod::Dynamic);
    CHECK(ChoosePasses(true, kImagination, "PowerVR B-Series BXM-8-256", false, true) == PassMethod::Dynamic);
    // driver_lean = 0: as before.
    CHECK(ChoosePasses(true, kQualcomm, "Adreno (TM) 740", false, false) == PassMethod::Dynamic);
    // Xclipse needs the objects for its picture, whatever driver_lean says, also by name alone.
    CHECK(ChoosePasses(true, kSamsung, "Samsung Xclipse 530", false, false) == PassMethod::Xclipse);
    CHECK(ChoosePasses(true, 0, "Samsung Xclipse 940", false, false) == PassMethod::Xclipse);
    // The player's own setting, and drivers that offer nothing else, come first.
    CHECK(ChoosePasses(true, kQualcomm, "Adreno (TM) 740", true, true) == PassMethod::Setting);
    CHECK(ChoosePasses(true, kArm, "Mali-G57", true, false) == PassMethod::Setting);
    CHECK(ChoosePasses(false, kQualcomm, "Adreno (TM) 620", true, true) == PassMethod::Unsupported);
    CHECK(ChoosePasses(false, kSamsung, "Samsung Xclipse 530", false, true) == PassMethod::Unsupported);
}

int g_fake_calls = 0;
int FakeCall(int a, int b) { return ++g_fake_calls, a * 10 + b; }
void FakeVoid(int* out) { ++*out; }

void TestWrapPassesCallsOn() {
    g_driver_cost = {};
    int (*fn)(int, int) = &FakeCall;
    WrapDriverCall<DriverCall::Draw>(fn);
    const auto wrapped = fn;
    WrapDriverCall<DriverCall::Draw>(fn);  // loaded again after a renderer restart: must not call itself
    CHECK(fn == wrapped && fn != &FakeCall);
    void (*none)(int*) = nullptr;
    WrapDriverCall<DriverCall::Barrier>(none);  // a function the driver does not have stays missing
    CHECK(!none);
    void (*v)(int*) = &FakeVoid;
    WrapDriverCall<DriverCall::Index>(v);
    int timed = 0, hits = 0;
    for (uint32_t i = 0; i < DriverCost::kEvery * 3; i++) {
        g_driver_cost.BeginBuffer();
        timed += g_driver_cost.on;
        CHECK(fn(4, 2) == 42);
        v(&hits);
        g_driver_cost.EndBuffer();
        CHECK(fn(1, 1) == 11);  // outside a command buffer: passed on, not timed
    }
    CHECK(timed == 3 && hits == int(DriverCost::kEvery) * 3 && g_fake_calls == int(DriverCost::kEvery) * 6);
    CHECK(g_driver_cost.entries[int(DriverCall::Draw)].calls == 3);
    CHECK(g_driver_cost.entries[int(DriverCall::Index)].calls == 3);
}

void TestReport() {
    DriverCost c;
    for (uint32_t i = 0; i < DriverCost::kEvery + 1; i++) c.BeginBuffer();
    c.Add(DriverCall::Index, 5000);
    c.Add(DriverCall::BeginPass, 100'000);
    c.Add(DriverCall::BeginPass, 500'000);  // long calls are part of the cost and named apart too
    const std::string s = c.Take(0);
    CHECK(Has(s, "2 of 18 command buffers timed, 0.6 ms in the driver:"));
    CHECK(Has(s, "begin pass 0.6 ms (2 calls, 300.00 us each; 1 over 0.2 ms: 0.5 ms)"));
    CHECK(Has(s, "index buffer 0.0 ms (1 calls, 5.00 us each)"));
    CHECK(s.find("begin pass") < s.find("index buffer"));  // the most expensive first
    CHECK(!Has(s, "scissor"));                             // functions never called are left out
    CHECK(c.buffers == 0 && c.sampled == 0 && c.entries[int(DriverCall::BeginPass)].calls == 0);
    // Reading the clock is taken off, never below nothing.
    c.Add(DriverCall::Draw, 3000);
    c.Add(DriverCall::Vertex, 10);
    const std::string t = c.Take(1000);
    CHECK(Has(t, "draw 0.0 ms (1 calls, 2.00 us each)") && Has(t, "vertex buffers 0.0 ms (1 calls, 0.00 us each)"));
}

void TestNames() {
    for (const char* n : kDriverCallNames) CHECK(n && *n);
    CHECK(std::string(kDriverCallNames[int(DriverCall::BeginPassObject)]) == "begin pass object");
    CHECK(std::string(kDriverCallNames[int(DriverCall::End)]) == "end commands");
}
}  // namespace

int RunDriverCostTests() {
    TestPassMethod();
    TestWrapPassesCallsOn();
    TestReport();
    TestNames();
    return g_failures;
}

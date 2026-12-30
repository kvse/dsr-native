// pass_method.h: which drivers get prepared render passes. Header-only, so it also runs alone.
#include <cstdint>
#include <cstdio>

#include "hle/nvn/pass_method.h"

using namespace dsr::hle::nvn;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what, int line) {
    if (ok) return;
    ++g_failures;
    fprintf(stderr, "pass_method_tests.cpp:%d: %s\n", line, what);
}
#define CHECK(c) Check((c), #c, __LINE__)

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
}  // namespace

int RunPassMethodTests() {
    TestPassMethod();
    return g_failures;
}

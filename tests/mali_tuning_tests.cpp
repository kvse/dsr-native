// mali_tuning.h: Mali-G1-Ultra (Dimensity 9500) detection, All-Big-Core CPU topology,
// thermal zone matching, and Vulkan performance profile selection.
#include <cstdint>
#include <cstdio>

#include "common/chip_temps.h"
#include "hle/nvn/mali_tuning.h"

using namespace dsr::hle::nvn;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what, int line) {
    if (ok) return;
    ++g_failures;
    fprintf(stderr, "mali_tuning_tests.cpp:%d: %s\n", line, what);
}
#define CHECK(c) Check((c), #c, __LINE__)

constexpr uint32_t kQualcomm = 0x5143, kArm = 0x13B5, kImagination = 0x1010, kSamsung = 0x144D;

void TestGpuDetection() {
    CHECK(IsArmMaliGpu(kArm, "Mali-G1-Ultra MC12"));
    CHECK(IsArmMaliGpu(0, "Mali-G1-Ultra"));
    CHECK(IsArmMaliGpu(0, "Immortalis-G925 MC12"));
    CHECK(!IsArmMaliGpu(kQualcomm, "Adreno (TM) 830"));
    CHECK(!IsArmMaliGpu(kSamsung, "Samsung Xclipse 940"));
    CHECK(!IsArmMaliGpu(kImagination, "PowerVR B-Series BXM-8-256"));

    // Mali-G1-Ultra naming variants.
    CHECK(IsMaliG1Ultra(kArm, "Mali-G1-Ultra"));
    CHECK(IsMaliG1Ultra(kArm, "Mali-G1-Ultra MC12"));
    CHECK(IsMaliG1Ultra(kArm, "Mali-G1-Ultra MC12 r0p1"));
    CHECK(IsMaliG1Ultra(kArm, "Arm Mali-G1 Ultra MC12"));
    CHECK(IsMaliG1Ultra(0, "Immortalis-G1-Ultra"));
    // Non-G1-Ultra GPUs must not match.
    CHECK(!IsMaliG1Ultra(kArm, "Immortalis-G925 MC12"));
    CHECK(!IsMaliG1Ultra(kArm, "Mali-G720"));
    CHECK(!IsMaliG1Ultra(kArm, "Mali-G57 MC2"));
    CHECK(!IsMaliG1Ultra(kQualcomm, "Mali-G1-Ultra"));  // wrong vendor id
}

void TestDimensity9500SocAndDriver() {
    CHECK(IsDimensity9500Soc("MT6993", "", ""));
    CHECK(IsDimensity9500Soc("", "mt6993", ""));
    CHECK(IsDimensity9500Soc("MediaTek Dimensity 9500", "mt6993", "mt6993"));
    CHECK(!IsDimensity9500Soc("MT6991", "mt6991", "mt6991"));  // Dimensity 9400
    CHECK(!IsDimensity9500Soc("MT6989", "mt6989", "mt6989"));  // Dimensity 9300
    CHECK(!IsDimensity9500Soc("SM8750", "sun", "qcom"));

    CHECK(IsMalisx2Driver("malisx2", "libvulkan_malisx2.so"));
    CHECK(IsMalisx2Driver("malisx2.zip", "vulkan.so"));
    CHECK(!IsMalisx2Driver("system", ""));
    CHECK(!IsMalisx2Driver("Turnip_Gen8_V39", "vulkan.adreno.so"));
}

void TestAllBigCoreTopology() {
    // MediaTek Dimensity 9500: 4x C1-Pro 2.70 GHz + 3x C1-Premium 3.50 GHz + 1x C1-Ultra 4.21 GHz.
    const long d9500[8] = {2700000, 2700000, 2700000, 2700000, 3500000, 3500000, 3500000, 4210000};
    CHECK(IsAllBigCoreTopology(d9500, 8, false));
    CHECK(IsAllBigCoreTopology(d9500, 8, true));

    // Snapdragon 8 Gen 2 (3x Cortex-A510 @ 2.02 GHz): NOT all-big-core.
    const long sd8g2[8] = {2016000, 2016000, 2016000, 2803200, 2803200, 2803200, 2803200, 3187200};
    CHECK(!IsAllBigCoreTopology(sd8g2, 8, false));

    // Snapdragon 845 (4x A55 @ 1.77 GHz + 4x A75 @ 2.80 GHz): NOT all-big-core.
    const long sd845[8] = {1766400, 1766400, 1766400, 1766400, 2803200, 2803200, 2803200, 2803200};
    CHECK(!IsAllBigCoreTopology(sd845, 8, false));

    // Helio G80 (6x A55 @ 1.80 GHz + 2x A75 @ 2.00 GHz): NOT all-big-core.
    const long g80[8] = {1800000, 1800000, 1800000, 1800000, 1800000, 1800000, 2000000, 2000000};
    CHECK(!IsAllBigCoreTopology(g80, 8, false));

    // Known Dimensity 9500 SoC overrides even if sysfs max freqs are unreadable.
    const long unreadable[8] = {};
    CHECK(IsAllBigCoreTopology(unreadable, 8, true));
    CHECK(!IsAllBigCoreTopology(unreadable, 8, false));
}

void TestChooseMaliTuning() {
    // Mali-G1-Ultra on Dimensity 9500 with default settings: full performance profile active.
    MaliTuningInput g1;
    g1.vendor_id = kArm;
    g1.device_name = "Mali-G1-Ultra MC12 r0p1";
    g1.usable_cpus = 8;
    g1.all_big_core = true;
    const MaliTuning t = ChooseMaliTuning(g1);
    CHECK(t.is_mali);
    CHECK(t.is_g1_ultra);
    CHECK(t.mali_barriers);
    CHECK(t.tile_turbo);
    CHECK(t.lean_storage);
    CHECK(t.cached_staging);
    CHECK(t.old_swapchain_handover);
    CHECK(t.compiler_threads == 4);

    // Explicit user overrides must always win.
    MaliTuningInput ov = g1;
    ov.mali_barriers_cfg = false;
    ov.mali_barriers_explicit = true;
    ov.tile_turbo_cfg = false;
    ov.tile_turbo_explicit = true;
    ov.gpu_compression_cfg = false;
    ov.gpu_compression_explicit = true;
    ov.staging_memory_cfg = "uncached";
    const MaliTuning to = ChooseMaliTuning(ov);
    CHECK(to.is_g1_ultra);
    CHECK(!to.mali_barriers);
    CHECK(!to.tile_turbo);
    CHECK(!to.lean_storage);
    CHECK(!to.cached_staging);

    // Legacy Mali (e.g. Mali-G57) keeps existing conservative defaults and destroy-first swapchain.
    MaliTuningInput legacy;
    legacy.vendor_id = kArm;
    legacy.device_name = "Mali-G57 MC2";
    legacy.usable_cpus = 8;
    legacy.all_big_core = false;
    const MaliTuning tl = ChooseMaliTuning(legacy);
    CHECK(tl.is_mali);
    CHECK(!tl.is_g1_ultra);
    CHECK(!tl.mali_barriers);
    CHECK(!tl.tile_turbo);
    CHECK(!tl.lean_storage);
    CHECK(!tl.cached_staging);
    CHECK(!tl.old_swapchain_handover);
    CHECK(tl.compiler_threads == 3);

    // Adreno is unaffected by Mali tuning.
    MaliTuningInput adr;
    adr.vendor_id = kQualcomm;
    adr.device_name = "Adreno (TM) 740";
    adr.usable_cpus = 8;
    adr.all_big_core = false;
    const MaliTuning ta = ChooseMaliTuning(adr);
    CHECK(!ta.is_mali);
    CHECK(!ta.is_g1_ultra);
    CHECK(!ta.mali_barriers);
    CHECK(!ta.tile_turbo);
    CHECK(!ta.lean_storage);
    CHECK(!ta.cached_staging);
    CHECK(ta.old_swapchain_handover);
    CHECK(ta.compiler_threads == 3);
}

void TestDimensityThermalZones() {
    using dsr::platform::Chip;
    using dsr::platform::ChipOfZone;
    CHECK(ChipOfZone("mtktsgpu") == Chip::kGpu);
    CHECK(ChipOfZone("mtk_gpu0") == Chip::kGpu);
    CHECK(ChipOfZone("mali_gpu") == Chip::kGpu);
    CHECK(ChipOfZone("gpu_0") == Chip::kGpu);
    CHECK(ChipOfZone("mtktscpu") == Chip::kCpu);
    CHECK(ChipOfZone("mtk_cpu_big0") == Chip::kCpu);
    CHECK(ChipOfZone("cpu_ultra") == Chip::kCpu);
    CHECK(ChipOfZone("gpu_lowf") == Chip::kNone);
}
}  // namespace

int RunMaliTuningTests() {
    TestGpuDetection();
    TestDimensity9500SocAndDriver();
    TestAllBigCoreTopology();
    TestChooseMaliTuning();
    TestDimensityThermalZones();
    return g_failures;
}

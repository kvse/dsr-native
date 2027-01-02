// Mali-G1-Ultra (Arm 5th-gen / MediaTek Dimensity 9500) detection and performance profile.
// Header-only so unit tests can exercise every rule directly on the host.
#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string>

namespace dsr::hle::nvn {

constexpr uint32_t kArmVendorId = 0x13B5;

inline std::string LowerCopy(const char* s) {
    if (!s) return {};
    std::string out(s);
    for (char& c : out) c = char(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

inline bool IsArmMaliGpu(uint32_t vendor, const char* device_name) {
    if (vendor == kArmVendorId) return true;
    const std::string n = LowerCopy(device_name);
    return n.find("mali") != std::string::npos || n.find("immortalis") != std::string::npos;
}

// Arm Mali-G1-Ultra (MC12 on MediaTek Dimensity 9500; reported as "Mali-G1-Ultra",
// "Mali-G1-Ultra MC12", "Mali-G1-Ultra MC12 r0p1", etc.).
inline bool IsMaliG1Ultra(uint32_t vendor, const char* device_name) {
    if (vendor && vendor != kArmVendorId) return false;
    const std::string n = LowerCopy(device_name);
    return n.find("g1-ultra") != std::string::npos || n.find("g1 ultra") != std::string::npos;
}

// MediaTek Dimensity 9500 SoC (MT6993) from Android system properties.
inline bool IsDimensity9500Soc(const char* soc_model, const char* platform, const char* hardware) {
    for (const char* raw : {soc_model, platform, hardware}) {
        const std::string s = LowerCopy(raw);
        if (s.empty()) continue;
        if (s.find("mt6993") != std::string::npos) return true;
        if (s.find("dimensity") != std::string::npos && s.find("9500") != std::string::npos) return true;
    }
    return false;
}

// malisx2 is a custom Vulkan driver for legacy kbase Mali GPUs (G52 / G57 / G610). Loading it on a
// 5th-gen CSF Mali GPU (such as Mali-G1-Ultra on Dimensity 9500) fails and then loading the system
// driver in the same process crashes in a Mali driver thread.
inline bool IsMalisx2Driver(const char* name, const char* lib) {
    const std::string n = LowerCopy(name) + " " + LowerCopy(lib);
    return n.find("malisx2") != std::string::npos;
}

// All-Big-Core CPU layout (e.g. Dimensity 9500: 1x C1-Ultra 4.21 GHz + 3x C1-Premium 3.5 GHz +
// 4x C1-Pro 2.7 GHz). Efficiency clusters (Cortex-A5xx) top out well below 2.3 GHz, so an 8+ core
// chip whose lowest cluster is >= 2.3 GHz has big out-of-order cores everywhere.
inline bool IsAllBigCoreTopology(const long* khz, int count, bool known_all_big_soc) {
    if (known_all_big_soc) return true;
    if (!khz || count <= 0) return false;
    int online = 0;
    long lowest = 0;
    for (int i = 0; i < count; i++) {
        if (khz[i] <= 0) continue;
        online++;
        if (!lowest || khz[i] < lowest) lowest = khz[i];
    }
    return online >= 8 && lowest >= 2'300'000;
}

struct MaliTuning {
    bool is_mali = false;
    bool is_g1_ultra = false;
    // Narrow layout barriers + fragment-only PassEndBarrier so vertex/tiler (DVS) overlaps fragment work.
    bool mali_barriers = false;
    // Layout-scoped barrier stages/access masks + targeted color/depth pass hazards.
    bool tile_turbo = false;
    // Omit VK_IMAGE_USAGE_STORAGE_BIT until a shader writes the image, preserving Arm AFBC compression.
    bool lean_storage = false;
    // Prefer HOST_VISIBLE | HOST_COHERENT | HOST_CACHED staging buffers when the driver offers them.
    bool cached_staging = false;
    // Hand over oldSwapchain instead of destroying first (only legacy Mali drivers needed destroy-first).
    bool old_swapchain_handover = true;
    // Background shader translation / pipeline compiler threads.
    int compiler_threads = 2;
};

struct MaliTuningInput {
    uint32_t vendor_id = 0;
    const char* device_name = "";
    bool mali_barriers_cfg = false;
    bool mali_barriers_explicit = false;
    bool tile_turbo_cfg = false;
    bool tile_turbo_explicit = false;
    bool gpu_compression_cfg = false;
    bool gpu_compression_explicit = false;
    const char* staging_memory_cfg = "auto";
    int usable_cpus = 1;
    bool all_big_core = false;
};

inline MaliTuning ChooseMaliTuning(const MaliTuningInput& in) {
    MaliTuning t;
    t.is_mali = IsArmMaliGpu(in.vendor_id, in.device_name);
    t.is_g1_ultra = IsMaliG1Ultra(in.vendor_id, in.device_name);
    t.mali_barriers = in.mali_barriers_explicit ? in.mali_barriers_cfg : (in.mali_barriers_cfg || t.is_g1_ultra);
    t.tile_turbo = t.is_mali && (in.tile_turbo_explicit ? in.tile_turbo_cfg : (in.tile_turbo_cfg || t.is_g1_ultra));
    t.lean_storage = t.is_g1_ultra && (!in.gpu_compression_explicit || in.gpu_compression_cfg);
    const std::string sm = LowerCopy(in.staging_memory_cfg);
    t.cached_staging = t.is_g1_ultra && sm != "uncached";
    // Legacy Mali (Bifrost G51 driver 18.0, issues #139/#153) crashed on oldSwapchain handover;
    // 5th-gen Mali-G1-Ultra (Vulkan 1.3/1.4 CSF) handles handover cleanly without frame blanking.
    t.old_swapchain_handover = !t.is_mali || t.is_g1_ultra;
    int threads = std::clamp(in.usable_cpus / 2 - 1, 2, 4);
    if ((t.is_g1_ultra || in.all_big_core) && in.usable_cpus >= 8) threads = 4;
    t.compiler_threads = threads;
    return t;
}

}  // namespace dsr::hle::nvn

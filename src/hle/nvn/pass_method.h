// How render passes are started: with the driver's dynamic rendering, or with VkRenderPass and VkFramebuffer objects
// made once and reused.
#pragma once

#include <cstdint>
#include <cstring>

namespace dsr::hle::nvn {

enum class PassMethod {
    Dynamic,      // vkCmdBeginRendering; every other one means objects
    Unsupported,  // the driver has no dynamic rendering
    Setting,      // render_pass_objects = 1
    Xclipse,      // dynamic rendering writes depth in part of the screen only
    Qualcomm,     // dynamic rendering works, but each pass costs much more to start (driver_lean)
};

// Qualcomm's own driver? Turnip reports Qualcomm's vendor id too, and not every build has "Turnip" in its name (V39 on
// the Adreno 810). `driver_id`: VkDriverId, 0 = not known. Qualcomm's versions start at 512, Turnip's are Mesa's.
inline bool QualcommDriver(uint32_t vendor, uint32_t driver_id, uint32_t version, const char* name) {
    constexpr uint32_t kQualcommProprietary = 8;  // VK_DRIVER_ID_QUALCOMM_PROPRIETARY
    return vendor == 0x5143 && (!driver_id || driver_id == kQualcommProprietary) && (version >> 22) >= 512 &&
           !strstr(name, "Turnip");
}

// `dynamic`: the driver offers dynamic rendering.
inline PassMethod ChoosePasses(bool dynamic, uint32_t vendor, uint32_t driver_id, uint32_t version, const char* name,
                               bool setting, bool lean) {
    if (!dynamic) return PassMethod::Unsupported;
    if (setting) return PassMethod::Setting;
    if (vendor == 0x144D || strstr(name, "Xclipse")) return PassMethod::Xclipse;
    if (lean && QualcommDriver(vendor, driver_id, version, name)) return PassMethod::Qualcomm;
    return PassMethod::Dynamic;
}

}  // namespace dsr::hle::nvn

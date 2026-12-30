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

// `dynamic`: the driver offers dynamic rendering. Turnip reports Qualcomm's vendor id too, its name tells it apart.
inline PassMethod ChoosePasses(bool dynamic, uint32_t vendor, const char* name, bool setting, bool lean) {
    if (!dynamic) return PassMethod::Unsupported;
    if (setting) return PassMethod::Setting;
    if (vendor == 0x144D || strstr(name, "Xclipse")) return PassMethod::Xclipse;
    if (lean && vendor == 0x5143 && !strstr(name, "Turnip")) return PassMethod::Qualcomm;
    return PassMethod::Dynamic;
}

}  // namespace dsr::hle::nvn

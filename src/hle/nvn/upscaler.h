#pragma once

#include <array>

namespace dsr::hle::nvn {

// How the 3D picture is enlarged into the screen-sized image (settings.txt fsr, "Upscaler" in the menu).
enum class Upscaler { Off, Fsr1, Sgsr };

// The setting was an on / off switch for FSR 1 (any number but 0) before SGSR came: only 2 is new.
inline Upscaler UpscalerFromSetting(int v) { return v == 0 ? Upscaler::Off : v == 2 ? Upscaler::Sgsr : Upscaler::Fsr1; }

inline const char* UpscalerName(Upscaler u) {
    return u == Upscaler::Off ? "off" : u == Upscaler::Sgsr ? "SGSR" : "FSR 1";
}

// sgsr1.frag's push constants: the size of a source texel, the source's size, the size of an output pixel (0 to 1).
inline std::array<float, 8> SgsrConstants(int src_w, int src_h, int out_w, int out_h) {
    return {1.0f / src_w, 1.0f / src_h, float(src_w), float(src_h), 1.0f / out_w, 1.0f / out_h, 0.0f, 0.0f};
}

}  // namespace dsr::hle::nvn

#pragma once

#include <cmath>

namespace dsr::hle::nvn::water {

// Sizes relative to the actual render targets, independent of the display/upscaler.
struct Plan {
    bool resolve, full, reflections;
};
constexpr Plan ForMode(int mode) {
    return {mode == 1, mode == 2 || mode == 3, mode == 3};
}

inline bool ScaleSurface(float (&dims)[4], unsigned w, unsigned h) {
    if (dims[0] != float(w) || dims[1] != float(h) ||
        !(std::abs(dims[2] * dims[0] - 1.f) < 0.001f && std::abs(dims[3] * dims[1] - 1.f) < 0.001f))
        return false;
    dims[0] *= 2;
    dims[1] *= 2;
    dims[2] *= 0.5f;
    dims[3] *= 0.5f;
    return true;
}

}  // namespace dsr::hle::nvn::water

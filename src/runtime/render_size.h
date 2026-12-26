#pragma once

#include <algorithm>
#include <cmath>

namespace dsr {

// The sizes the settings aspect_ratio, render_scale and docked come to.
// width / height: the resolution given to the game (its 720-line settings, 1280x720 unchanged).
// frame_width / frame_height: what the game draws its 3D picture at. Docked, the game multiplies its
// resolution by 1.5 itself (1280x720 -> 1920x1080); handheld they are the same.
struct RenderSize {
    int width, height, frame_width, frame_height;
};

inline RenderSize ComputeRenderSize(float aspect, float scale, bool docked) {
    scale = std::clamp(scale, 0.4f, 1.0f);
    int height = std::clamp(int(std::lround(720.0f * scale / 8.0f)) * 8, 288, 720);
    int width = std::clamp(int(std::lround(float(height) * aspect / 8.0f)) * 8, 320, 1920);
    // The game's frame buffers are 1920x1080: docked, 1.5 times the size must fit (wider than 16:9).
    if (docked && width > 1280) {
        width = 1280;
        height = std::clamp(int(std::lround(1280.0f / aspect / 8.0f)) * 8, 288, 720);
    }
    return {width, height, docked ? width * 3 / 2 : width, docked ? height * 3 / 2 : height};
}

}  // namespace dsr

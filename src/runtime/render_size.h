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

// Both modes' sizes, and whether the game can go from one to the other while it runs: it has one resolution for both
// (docked draws at 1.5 times it), set when it starts. Wider than 16:9 near 100%, docked needs a smaller one.
struct DockSizes {
    RenderSize handheld, docked;
    bool same_base;
};
inline DockSizes ComputeDockSizes(float aspect, float scale) {
    const RenderSize h = ComputeRenderSize(aspect, scale, false), d = ComputeRenderSize(aspect, scale, true);
    return {h, d, h.width == d.width && h.height == d.height};
}

}  // namespace dsr

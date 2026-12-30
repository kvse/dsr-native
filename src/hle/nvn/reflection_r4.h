#pragma once

#include <algorithm>
#include <cstdint>

namespace dsr::hle::nvn::r4 {

// One profiled frame per step. Bracket each perturbation with normal frames.
enum class Mode { Normal, Quarter, Pixel, Flat, Off };
constexpr Mode Step(unsigned step) {
    constexpr Mode cycle[] = {Mode::Normal, Mode::Quarter, Mode::Normal, Mode::Pixel,
                              Mode::Normal, Mode::Flat, Mode::Normal, Mode::Off};
    return cycle[step % 8];
}
constexpr const char* Name(Mode mode) {
    switch (mode) {
    case Mode::Quarter: return "quarter";
    case Mode::Pixel: return "pixel";
    case Mode::Flat: return "flat";
    case Mode::Off: return "off";
    default: return "normal";
    }
}

// Intersect with the existing guest scissor. Keep the viewport and target dimensions.
inline void Narrow(Mode mode, unsigned size, int32_t& origin, uint32_t& extent) {
    if (mode != Mode::Quarter && mode != Mode::Pixel) return;
    const int64_t span = mode == Mode::Pixel ? 1 : std::max(1u, size / 2);
    const int64_t start = (size - span) / 2;
    const int64_t end = std::min(start + span, int64_t(origin) + extent);
    origin = int32_t(std::max(start, int64_t(origin)));
    extent = uint32_t(std::max<int64_t>(0, end - origin));
}

// 32x32 raw UV bins, an out-of-range counter and sharded material fragment counts.
constexpr unsigned Binding = 104, Grid = 32, Outside = Grid * Grid;
constexpr unsigned Fragments = Outside + 1, Words = Fragments + 256, Bytes = Words * 4;
struct Coverage {
    unsigned fragments = 0, taps = 0, outside = 0, tiles = 0;
    unsigned left = Grid, top = Grid, right = 0, bottom = 0;
    unsigned Rectangle() const { return tiles ? (right - left) * (bottom - top) : 0; }
};
inline Coverage Summarize(const uint32_t* counts) {
    Coverage c;
    for (unsigned i = Fragments; i < Words; ++i) c.fragments += counts[i];
    c.outside = counts[Outside];
    c.taps = c.outside;
    for (unsigned i = 0; i < Outside; ++i) {
        if (!counts[i]) continue;
        ++c.tiles;
        c.taps += counts[i];
        c.left = std::min(c.left, i % Grid);
        c.top = std::min(c.top, i / Grid);
        c.right = std::max(c.right, i % Grid + 1);
        c.bottom = std::max(c.bottom, i / Grid + 1);
    }
    if (!c.tiles) c.left = c.top = 0;
    return c;
}
}  // namespace dsr::hle::nvn::r4

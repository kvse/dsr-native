#pragma once

#include <algorithm>
#include <cstdint>

namespace dsr::hle::nvn {

// A texture copy given another copy's size (a race in the game, #187; see ApplyCopySizeFix in runtime/hooks.cpp).
enum class CopyMixup { None, TooSmall, TooLarge };

// The copy's region (0 = all of the source) against the two images. Only copies between images of the same size,
// from the corner, are judged: those are whole-texture copies.
inline CopyMixup CheckCopySize(int x, int y, int w, int h, int src_w, int src_h, int dst_w, int dst_h) {
    if (x || y || w <= 0 || h <= 0 || src_w != dst_w || src_h != dst_h) return CopyMixup::None;
    if (w > src_w || h > src_h) return CopyMixup::TooLarge;
    return w < src_w || h < src_h ? CopyMixup::TooSmall : CopyMixup::None;
}

struct CopyMixupStats {
    uint64_t too_small = 0, too_large = 0;  // in this window
    uint64_t run = 0, longest_run = 0;      // frames in a row with a copy too small (run goes on across windows)
    void Add(CopyMixup m, uint64_t frame) {
        if (m == CopyMixup::TooLarge) ++too_large;
        if (m != CopyMixup::TooSmall) return;
        ++too_small;
        if (!run || frame > last_frame_ + 1)
            run = 1;
        else if (frame == last_frame_ + 1)
            ++run;
        last_frame_ = frame;
        longest_run = std::max(longest_run, run);
    }
    bool Any() const { return too_small || too_large; }
    void NextWindow() { too_small = too_large = longest_run = 0; }

private:
    uint64_t last_frame_ = 0;
};

}  // namespace dsr::hle::nvn

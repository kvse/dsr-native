#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>
#include <initializer_list>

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

// Bound the complete vertex range (including unused vertices). Only reject on
// the four lateral clip planes, independent of the game's depth convention.
struct Bounds {
    float lo[3]{}, hi[3]{};
    bool valid = false;

    bool Build(const uint8_t* data, size_t bytes, unsigned stride) {
        valid = false;
        if (stride < 12 || bytes < 12 || (bytes - 12) % stride > stride - 12) return false;
        for (size_t i = 0; i <= bytes - 12; i += stride) {
            float v[3];
            std::memcpy(v, data + i, sizeof v);
            for (int j = 0; j < 3; ++j) {
                if (!std::isfinite(v[j])) return false;
                if (!i || v[j] < lo[j]) lo[j] = v[j];
                if (!i || v[j] > hi[j]) hi[j] = v[j];
            }
        }
        valid = true;
        return true;
    }
};

// Require two completed empty queries for this exact projection and mesh.
// A visible result vetoes culling. Refresh even when nothing moves.
struct Proof {
    unsigned empty = 0;
    uint64_t tested = 0;
    bool visible = false, pending = false;
    unsigned consecutive = 0;
    uint64_t last = 0;
    void Observe(uint64_t frame) {
        if (consecutive && last == frame) return;
        if (consecutive && frame == last + 1) {
            if (consecutive < 3) ++consecutive;
        } else {
            consecutive = 1;
            empty = 0;
        }
        last = frame;
    }
    // What keeps this view from being tested or trusted, most lasting reason first.
    enum Block { Free, Visible, Pending, NewView, Warming };
    Block Blocked() const {
        if (visible) return Visible;
        if (pending) return Pending;
        return consecutive >= 3 ? Free : consecutive == 2 ? Warming : NewView;
    }
    bool Ready() const { return Blocked() == Free; }
    void Result(bool samples) {
        pending = false;
        visible |= samples;
        if (!visible && empty < 2) ++empty;
    }
    bool CanSkip(uint64_t frame) const {
        return Ready() && empty == 2 && frame - tested < 120;
    }
};

constexpr bool DiscardDepth(unsigned unused, unsigned misses, bool clear, bool resumed) {
    return clear && !resumed && !misses && unused >= 60;
}

}  // namespace dsr::hle::nvn::water

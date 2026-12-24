#pragma once

#include <algorithm>
#include <cstdint>

namespace dsr::hle::nvn {

// Image-local counterpart of the per-frame ordinal and split tables. Parked images
// carry their counters with them. An image unused since Present has zero passes.
struct DepthPass {
    uint64_t frame = 0;
    uint32_t count = 0;
    uint32_t segment = 0;

    uint32_t Count(uint64_t current) const { return frame == current ? count : 0; }

    uint64_t Begin(uint64_t serial, uint64_t current, bool resumed) {
        if (resumed && Count(current)) {
            segment = std::min<uint32_t>(segment + 1, 255);
        } else {
            count = Count(current) + 1;
            frame = current;
            segment = 0;
        }
        const uint32_t ordinal = std::min<uint32_t>(count - 1, 255);
        return ((serial << 16) | (uint64_t(ordinal) << 8) | segment) + 1;
    }
};

// Whether a pass on a depth image only tests against it (never writes it), learned from its earlier frames. Such a
// pass loads depth and would store the same values again; begun with "store none", memory simply keeps them. A wrong
// guess is never visible: the pass is split before its first depth write, so the only cost is that split.
struct DepthReadOnly {
    static constexpr uint32_t kRun = 8;        // read-only frames in a row before the first prediction
    static constexpr uint32_t kMaxMisses = 6;  // each miss doubles the run needed; after this many, never again
    uint32_t run = 0;
    uint32_t misses = 0;

    bool Predict() const { return misses < kMaxMisses && run >= (kRun << misses); }
    void Ended(bool wrote, bool predicted) {
        if (!wrote) {
            if (run < 1000000) run++;
            return;
        }
        run = 0;
        if (predicted && misses < kMaxMisses) misses++;
    }
};

}  // namespace dsr::hle::nvn

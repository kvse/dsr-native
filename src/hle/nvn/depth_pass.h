#pragma once

#include <algorithm>
#include <cstdint>

namespace dsr::hle::nvn {

// Observe the global invalidations without granting permission to reuse a copy.
// A generation of zero means no snapshot. Otherwise it is the global counter + 1.
struct DepthSnapshotStamp {
    uint64_t generation = 0, source = 0, destination = 0;

    bool OtherWriteOnly(uint64_t src, uint64_t dst, uint64_t last_write, uint64_t global) const {
        return generation && source == src && destination == dst && last_write < generation && generation <= global;
    }
};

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

}  // namespace dsr::hle::nvn

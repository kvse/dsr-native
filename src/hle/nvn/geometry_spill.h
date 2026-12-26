#pragma once

#include <cstdint>

namespace dsr::hle::nvn {

// Only used when the next geometry segment is still in flight. Stream a bounded
// burst in the current slot, keeping space for uniforms and the rest of the draw.
struct GeometrySpill {
    static constexpr uint64_t kLimit = 16ull << 20;
    static constexpr uint64_t kReserve = 8ull << 20;
    uint64_t bytes = 0;

    bool Try(uint64_t aligned_bytes, uint64_t remaining) {
        if (!aligned_bytes || aligned_bytes > kLimit - bytes ||
            remaining < kReserve + aligned_bytes + 15) return false;  // up to 15 bytes to align the stream
        bytes += aligned_bytes;
        return true;
    }
};

}  // namespace dsr::hle::nvn

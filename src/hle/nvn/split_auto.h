// split_submit 2 (automatic): whether frames are sent to the GPU in parts (vk_backend.cpp, SplitAutoCheck).
#pragma once

#include <cstdint>

namespace dsr::hle::nvn {

// PanVK (Mesa's Mali driver): its GPU timestamps miss much of the work (Mali-G68, FristOneRR 4.0.1: 51 % busy by them,
// 100 % by our own clock), so there the time the queue had work is taken from our clock (gpu_queue_time.h).
constexpr uint32_t kPanVkDriverId = 20;  // VK_DRIVER_ID_MESA_PANVK

// `on`: split now. The GPU's share of the time with work, as a range (both ends the same when it is known exactly):
// a change needs the whole range to say so. submit_ms: a submission's average cost on the CPU.
inline bool SplitFrames(bool on, double at_least, double at_most, double submit_ms) {
    if (submit_ms > 0.5) return false;
    return on ? at_least <= 0.90 : at_most < 0.75;
}

}  // namespace dsr::hle::nvn

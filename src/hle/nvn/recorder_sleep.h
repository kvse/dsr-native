#pragma once

#include <algorithm>

namespace dsr::hle::nvn {

// Recorder-local adaptive spin budget. Preserve the original ramp unless opted in.
struct RecorderSpin {
    int us = 60, misses = 0;
    int Budget(bool adaptive, bool gpu_busy) const {
        return adaptive && gpu_busy ? std::min(us, 15) : us;
    }
    void Finish(bool caught, bool adaptive) {
        if (caught) {
            misses = 0;
            us = std::min(us + 20, 200);
        } else if (++misses >= (adaptive ? 2 : 4)) {
            misses = 0;
            us = std::max(us / 2, adaptive ? 5 : 15);
        }
    }
    static bool Pressure(bool high, double ms, double gpu_ms, double wait_ms) {
        // A long gap (pause), missing timestamps or recorder contention exits short-spin mode.
        return ms >= 1000 && ms <= 1500 && wait_ms < 2 && gpu_ms >= ms * (high ? 0.82 : 0.90);
    }
};

}  // namespace dsr::hle::nvn

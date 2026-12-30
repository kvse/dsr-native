#pragma once

#include <cstdint>

namespace dsr::hle::nvn {

// Mode 3 only. Sample once per second, independently of the ten-second diagnostics.
// A single long hitch, a pause or missing timestamps must not trigger extra submits.
struct AdaptiveSubmit {
    static constexpr uint64_t early_draws = 160, normal_draws = 300;
    static constexpr int backlog_limit = 2;
    bool enabled = false;
    bool early = false;

    void Update(double window_ms, double busy, double cost_ms, unsigned boundaries, unsigned gaps) {
        const bool usable = window_ms <= 1500 && boundaries >= 8 && cost_ms <= 0.5;
        enabled = usable && busy <= (enabled ? 0.90 : 0.83);
        early = enabled && gaps >= 4 && gaps * 4 >= boundaries;
    }

    bool CanSplit(uint64_t draws, int64_t elapsed_ns, int backlog, bool first) const {
        if (!enabled || backlog >= backlog_limit) return false;
        return draws >= normal_draws || (first && early && draws >= early_draws && elapsed_ns >= 2000000);
    }

    bool first_batch = false;
    bool TakeWake() {
        const bool wake = first_batch;
        first_batch = false;
        return wake;
    }
};

}  // namespace dsr::hle::nvn

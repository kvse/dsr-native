#pragma once

#include <algorithm>
#include <cstdint>

namespace dsr::hle::nvn {

// Display timing arrives a few frames after submission. After a fast correction,
// don't steer again from frames already in flight when it was made.
struct MailboxFeedback {
    struct Step {
        double error_ms;
        double correction_ms;
        bool suppressed;
        bool predicted = false;
        bool in_flight = false;
    };
    int cooldown = 0;
    uint32_t last_id = 0;
    int direction = 0;
    int64_t corrected_ns = 0;

    // Reports arrive in batches. Only frames started after the last nudge can reflect it.
    // With no usable clock, retain the original three-report cooldown.
    Step Predict(double rd, double aim, double margin, bool early, uint32_t id,
                 double gpu, double typical, int64_t start_ns, int64_t now_ns) {
        const bool timed = start_ns > 0 && start_ns <= now_ns && now_ns - start_ns < 300'000'000;
        const bool pending = timed && corrected_ns && start_ns <= corrected_ns;
        const bool consecutive = last_id && id == last_id + 1;
        last_id = id;
        const double error = margin - aim;
        // Predict persistence only when both the GPU and compositor margin agree.
        // An earlier-than-expected refresh wraps the margin, so it cannot establish a trend.
        int sign = 0;
        if (!early && timed && gpu > 0 && gpu < 2 * rd && typical > 0) {
            if (gpu - typical > 0.10 * rd && error < -0.12 * rd) sign = -1;
            if (typical - gpu > 0.10 * rd && error > 0.12 * rd) sign = 1;
        }
        const bool sustained = consecutive && sign && direction == sign;
        direction = sign;
        if (pending) {
            if (cooldown > 0) --cooldown;
            return {0, 0, true, false, true};
        }
        // An isolated spike uses the normal cooldown. A continuing shift can act on
        // the first fresh report, without waiting for delayed reports to catch up.
        if (sustained && corrected_ns && start_ns > corrected_ns) cooldown = 0;
        const bool cooling = cooldown > 0;
        Step step = Update(rd, aim, margin, early);
        if (sustained && !cooling && !step.correction_ms) {
            const double limit = std::min(1.25, 0.075 * rd);
            step = {0, std::clamp(error * 0.35, -limit, limit), false, true};
            cooldown = 3;
        }
        if (step.correction_ms) corrected_ns = now_ns;
        return step;
    }

    Step Update(double refresh_ms, double aim_ms, double margin_ms, bool early) {
        const double error = margin_ms - aim_ms;
        const double limit = std::min(3.0, 0.18 * refresh_ms);
        double move = 0;
        if (early) {
            // Follow the earlier refresh without advancing a whole margin at once.
            move = std::clamp(error, -limit, 0.0);
        } else if (margin_ms < 0.2 * refresh_ms) {
            move = -limit;
        } else if (margin_ms > std::min(0.95 * refresh_ms, aim_ms + 0.3 * refresh_ms)) {
            move = limit;
        }
        if (cooldown > 0) {
            --cooldown;
            return {0, 0, move != 0};
        }
        if (move != 0) {
            cooldown = 3;
            return {0, move, false};
        }
        return {error, 0, false};
    }
};

}  // namespace dsr::hle::nvn

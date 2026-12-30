// present_mode mailbox: when a submitted frame is handed to Android (vkQueuePresentKHR). Handed over at once, while the
// GPU still has a frame or two to finish before it, it waits in the mailbox unfinished and the next frame replaces it:
// every second frame was never shown (Thor in Docked mode, 2026-12-30). So a frame is handed over when the screen has
// had a refresh to take the frame before it, or when the frame itself is finished, whichever comes first: never late.
#pragma once

#include <cstdint>

namespace dsr::hle::nvn {

// When the compositor has taken a frame finished at `prev_done`: the first refresh after it, and a quarter of one more
// for Android to pass the next one on. `refresh`: the time of any recent refresh. All in ns.
inline int64_t HandOverAt(int64_t prev_done, int64_t refresh, int64_t period) {
    const int64_t apart = prev_done > refresh ? prev_done - refresh : refresh - prev_done;
    if (period <= 0 || apart > 16 * period) return prev_done;  // no usable refresh times (paused)
    int64_t since = (prev_done - refresh) % period;
    if (since < 0) since += period;
    return prev_done - since + period + period / 4;
}

}  // namespace dsr::hle::nvn

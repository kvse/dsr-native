#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <string_view>

namespace dsr::hle::nvn {

// Restrict this experiment to the actual Vulkan device/driver pair from #173.
// Explicit settings.txt overrides make a same-device A/B run possible.
inline bool UseAsyncDrawGuard(int mode, bool async, bool custom, std::string_view gpu, uint32_t driver) {
    return async && (mode == 1 || (mode == -1 && !custom && gpu == "Adreno (TM) 810" && driver == 0x8032004a));
}

// Similar to the main colour pass in skip_prepass. A missing colour draw can
// leave only its prepass depth. Exclude blended effects and depth-only passes.
inline bool ProtectColourDraw(bool tone_map, bool colour, bool blend, bool test, bool write, bool stencil, int func) {
    return colour && !blend && (tone_map || (test && !write && !stencil && (func == 2 || func == 3 || func == 4)));
}

// Render thread only. Spend at most the old allowance for one shader plus
// one pipeline per present, rather than per new job. Scheduler overshoot is
// charged too. Mandatory waits for textures rendered just once stay separate.
struct AsyncDrawBudget {
    using Us = std::chrono::microseconds;
    static constexpr Us kFrame{3500};
    static constexpr Us kRetry{750};
    uint64_t frame = 0;
    Us left = kFrame;
    Us spent{};
    Us peak{};
    unsigned exhausted = 0;
    unsigned shader_rescues = 0, pipeline_rescues = 0;
    unsigned shader_misses = 0, pipeline_misses = 0;

    template <typename Ready, typename Now, typename Sleep>
    bool Wait(uint64_t current, Us limit, Ready ready, Now now, Sleep sleep) {
        if (current != frame) {
            frame = current;
            left = kFrame;
        }
        if (ready()) return true;
        if (left <= Us::zero()) return false;
        const auto start = now();
        const auto until = start + std::min(left, limit);
        while (!ready()) {
            const auto t = now();
            if (t >= until) break;
            sleep(std::min(Us{100}, std::chrono::ceil<Us>(until - t)));
        }
        const auto elapsed = std::chrono::ceil<Us>(now() - start);
        spent += elapsed;
        left -= elapsed;
        peak = std::max(peak, kFrame - left);
        if (left <= Us::zero()) ++exhausted;
        return ready();
    }
};

}  // namespace dsr::hle::nvn

#include "runtime/text_size.h"

#include <algorithm>
#include <atomic>

#include "common/log.h"
#include "runtime/runtime.h"

namespace dsr {
namespace {
std::atomic<float> g_factor{1.0f};
std::atomic<bool> g_installed{false};

float GameLetterScale(float size, float line_height) {
    return LetterScale(size, line_height, g_factor.load(std::memory_order_relaxed));
}
}  // namespace

void InstallTextSize(Runtime& rt) {
    const loader::NsoSegment& text = rt.main_nso.text;
    const int64_t fn = FindLetterScale(reinterpret_cast<const uint32_t*>(rt.main.base() + text.mem_offset), text.size / 4);
    std::string err = "the letter scale function was not found";
    if (fn < 0 ||
        !rt.main.HookFunction(text.mem_offset + uint64_t(fn), reinterpret_cast<void*>(&GameLetterScale), &err)) {
        LOGW("hooks", "text size: the game's own (%s)", err.c_str());
        return;
    }
    g_installed = true;
    SetTextSize(rt.config.text_size);
    LOGI("hooks", "text size: %d%% (main+0x%llx, changeable in game)", rt.config.text_size,
         (unsigned long long)(text.mem_offset + uint64_t(fn)));
}

bool SetTextSize(int percent) {
    g_factor.store(float(std::clamp(percent, 50, 200)) / 100.0f, std::memory_order_relaxed);
    return g_installed;
}

}  // namespace dsr

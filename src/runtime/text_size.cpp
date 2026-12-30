#include "runtime/text_size.h"

#include <algorithm>
#include <atomic>

#include "common/log.h"
#include "runtime/runtime.h"

namespace dsr {
namespace {
std::atomic<float> g_text{1.0f}, g_subtitles{1.0f};
std::atomic<bool> g_installed{false};

float Factor(int percent) { return float(std::clamp(percent, 50, 200)) / 100.0f; }

float GameLetterScale(float size, float line_height) {
    return LetterScale(size, line_height, g_text.load(std::memory_order_relaxed),
                       g_subtitles.load(std::memory_order_relaxed));
}
}  // namespace

void InstallTextSize(Runtime& rt) {
    const loader::NsoSegment &text = rt.main_nso.text, &data = rt.main_nso.data;
    const int64_t fn = FindLetterScale(reinterpret_cast<const uint32_t*>(rt.main.base() + text.mem_offset), text.size / 4);
    uint8_t* d = reinterpret_cast<uint8_t*>(rt.main.base() + data.mem_offset);
    const int64_t sub = FindSubtitleSize(d, data.size);
    std::string err = fn < 0 ? "the letter scale function was not found" : "the text styles were not found";
    if (fn < 0 || sub < 0 ||
        !rt.main.HookFunction(text.mem_offset + uint64_t(fn), reinterpret_cast<void*>(&GameLetterScale), &err)) {
        LOGW("hooks", "text size: the game's own (%s)", err.c_str());
        return;
    }
    memcpy(d + sub, &kSubtitleStyleSize, sizeof(float));
    g_installed = true;
    SetTextSize(rt.config.text_size, rt.config.subtitle_size);
    LOGI("hooks", "text size: %d%%, subtitles %d%% (main+0x%llx, changeable in game)", rt.config.text_size,
         rt.config.subtitle_size, (unsigned long long)(text.mem_offset + uint64_t(fn)));
}

bool SetTextSize(int text_percent, int subtitle_percent) {
    g_text.store(Factor(text_percent), std::memory_order_relaxed);
    g_subtitles.store(Factor(subtitle_percent), std::memory_order_relaxed);
    return g_installed;
}

}  // namespace dsr

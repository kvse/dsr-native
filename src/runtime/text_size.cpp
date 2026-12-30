#include "runtime/text_size.h"

#include <algorithm>
#include <atomic>

#include "common/log.h"
#include "runtime/runtime.h"

namespace dsr {
namespace {
std::atomic<float> g_factor{1.0f};
float g_titles = 1.0f;  // set before the game starts
std::atomic<bool> g_installed{false};

float GameLetterScale(float size, float line_height) {
    return LetterScale(size, line_height, g_factor.load(std::memory_order_relaxed), g_titles);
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
    if (!rt.config.lang_dir.empty()) {  // a language of the app's (Persian): larger titles
        const loader::NsoSegment& data = rt.main_nso.data;
        uint8_t* d = reinterpret_cast<uint8_t*>(rt.main.base() + data.mem_offset);
        const int64_t styles = FindTextStyles(d, data.size);
        if (styles >= 0) {
            MarkTitleStyles(d + styles);
            g_titles = kExtraLanguageTitles;
            LOGI("hooks", "text size: titles %.0f%% (styles at main+0x%llx)", g_titles * 100,
                 (unsigned long long)(data.mem_offset + uint64_t(styles)));
        } else {
            LOGW("hooks", "text size: the text styles were not found, titles stay the game's own size");
        }
    }
    SetTextSize(rt.config.text_size);
    LOGI("hooks", "text size: %d%% (main+0x%llx, changeable in game)", rt.config.text_size,
         (unsigned long long)(text.mem_offset + uint64_t(fn)));
}

bool SetTextSize(int percent) {
    g_factor.store(float(std::clamp(percent, 50, 200)) / 100.0f, std::memory_order_relaxed);
    return g_installed;
}

}  // namespace dsr

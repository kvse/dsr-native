#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace dsr {

struct Runtime;

// Text size (setting text_size, percent). All of the game's text, subtitles included, is laid out and drawn with one
// small function (1.0.3 main+0x7745c0): letter scale = size / the font's line height, for the letters' width, height
// and advance. A line's place and the distance between lines do not come from it, so with a larger result the letters
// grow from the same baseline and stay on the lines drawn in the menus, and centred and right-aligned text is still
// placed by its real width.

constexpr uint32_t kLetterScaleCode[4] = {0x1E2E1002, 0x1E211841, 0x1E200820, 0xD65F03C0};
// fmov s2, #1.0 / fdiv s1, s2, s1 / fmul s0, s1, s0 / ret

// The function's place in `text`, or -1 when it is not there exactly once.
inline int64_t FindLetterScale(const uint32_t* text, size_t words) {
    int64_t found = -1;
    for (size_t i = 0; i + 4 <= words; i++) {
        if (text[i] != kLetterScaleCode[0] || std::memcmp(text + i, kLetterScaleCode, sizeof kLetterScaleCode)) continue;
        if (found >= 0) return -1;
        found = int64_t(i * 4);
    }
    return found;
}

inline float LetterScale(float size, float line_height, float factor) { return 1.0f / line_height * size * factor; }

// Before the game starts.
void InstallTextSize(Runtime& rt);
// From any thread, at once: percent (100 = the game's own). False when this game version has no such patch.
bool SetTextSize(int percent);

}  // namespace dsr

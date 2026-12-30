#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace dsr {

struct Runtime;

// Text size (settings text_size and subtitle_size, percent). All of the game's text is laid out and drawn with one
// small function (1.0.3 main+0x7745c0): letter scale = size / the font's line height, for the letters' width, height
// and advance. A line's place and the distance between lines do not come from it, so with a larger result the letters
// grow from the same baseline and stay on the lines drawn in the menus, and centred and right-aligned text is still
// placed by its real width.
// Subtitles are told apart by their size: every text style (a table of 13: 10pt to 32pt in steps of 2, then the
// subtitles) has the size 24.0 and its own scale, so the subtitles' entry is given a size 1/1024 larger.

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

constexpr size_t kTextStyles = 13, kTextStyleSize = 24;  // name (8), int font kind, float size, scale x, scale y
constexpr float kStyleSize = 24.0f, kSubtitleStyleSize = 24.0f + 1.0f / 1024;

inline float LetterScale(float size, float line_height, float text, float subtitles) {
    return 1.0f / line_height * size * (size == kSubtitleStyleSize ? subtitles : text);
}

// The size field of the subtitles' style in `data`, or -1 when the table is not there exactly once.
inline int64_t FindSubtitleSize(const uint8_t* data, size_t size) {
    int64_t found = -1;
    for (size_t at = 0; at + kTextStyles * kTextStyleSize <= size; at += 8) {
        bool ok = true;
        for (size_t s = 0; ok && s < kTextStyles; s++) {
            struct { int32_t kind; float size, x, y; } e;
            std::memcpy(&e, data + at + s * kTextStyleSize + 8, sizeof e);  // after the name's address
            const bool last = s + 1 == kTextStyles;
            const float want = float(10 + 2 * s) / 24.0f, off = e.x - want;
            ok = e.size == kStyleSize && e.kind == (last ? 2 : 1) &&
                 (last ? e.x > 1.0f && e.y > 1.0f : off > -0.001f && off < 0.001f && e.x == e.y);
        }
        if (!ok) continue;
        if (found >= 0) return -1;
        found = int64_t(at + (kTextStyles - 1) * kTextStyleSize + 12);
    }
    return found;
}

// Before the game starts.
void InstallTextSize(Runtime& rt);
// From any thread, at once: percent (100 = the game's own). False when this game version has no such patch.
bool SetTextSize(int text_percent, int subtitle_percent);

}  // namespace dsr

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

// Titles larger than the rest, for a language of the app's (issue #185). Every text has one of 13 styles: 10pt to 32pt
// in steps of 2, then the subtitles. Each has the size 24.0 and its own scale. The game's menu layout (menu.drb) gives
// item names 28pt, windows' headings 32pt and descriptions 24pt, so 28pt and up are the titles (some numbers and buttons
// in the lists are 28pt too). Their size is made 1/1024 larger, which tells them apart in the function above.
constexpr size_t kTextStyles = 13, kTextStyleBytes = 24;  // name (8), int font, float size, float scale x, y
constexpr size_t kFirstTitleStyle = 9, kSubtitleStyle = 12;
constexpr float kStyleSize = 24.0f, kTitleStyleSize = 24.0f + 1.0f / 1024;
constexpr float kExtraLanguageTitles = 1.2f;

inline float LetterScale(float size, float line_height, float factor, float titles) {
    return 1.0f / line_height * size * (size == kTitleStyleSize ? factor * titles : factor);
}

// The style table's place in `data`, or -1 when it is not there exactly once.
inline int64_t FindTextStyles(const uint8_t* data, size_t bytes) {
    int64_t found = -1;
    for (size_t at = 0; at + kTextStyles * kTextStyleBytes <= bytes; at += 8) {
        bool ok = true;
        for (size_t s = 0; ok && s < kTextStyles; s++) {
            struct { int32_t font; float size, x, y; } e;
            std::memcpy(&e, data + at + s * kTextStyleBytes + 8, sizeof e);  // after the name's address
            const float off = e.x - float(10 + 2 * s) / 24.0f;
            ok = e.size == kStyleSize && (s == kSubtitleStyle ? e.font == 2 && e.x > 1.0f && e.y > 1.0f
                                                              : e.font == 1 && off > -0.001f && off < 0.001f && e.x == e.y);
        }
        if (!ok) continue;
        if (found >= 0) return -1;
        found = int64_t(at);
    }
    return found;
}

inline void MarkTitleStyles(uint8_t* styles) {
    for (size_t s = kFirstTitleStyle; s < kSubtitleStyle; s++)
        std::memcpy(styles + s * kTextStyleBytes + 12, &kTitleStyleSize, sizeof kTitleStyleSize);
}

// Before the game starts.
void InstallTextSize(Runtime& rt);
// From any thread, at once: percent (100 = the game's own). False when this game version has no such patch.
bool SetTextSize(int percent);

}  // namespace dsr

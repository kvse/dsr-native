#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace dsr {

// The game's docked anti-aliasing. Docked, at its top resolution level and with little effect load (looking at the
// sky, right after loading), it draws the world into separate multisampled images and resolves them with
// nvnCommandBufferDownsample into the ones its effects read. It asks its settings for "Boost.MSAA.Enable" first,
// default 1 (1.0.0 main+0x6a19ac: adrp / add x1 the name, bl, mov w2, #1, bl the lookup; one caller, main+0x371af8).
// The loader draws one sample per pixel, so that path only costs two more full-size copies a frame.
// Finds the `mov w2, #1` by the setting's name, which is there once in every build: the offset in `text`, or -1.
// text_addr / ro_addr: where text and rodata are in the image.
inline int64_t FindMsaaDefault(const uint32_t* text, size_t words, uint64_t text_addr, const uint8_t* ro, size_t ro_size,
                               uint64_t ro_addr) {
    static const char16_t kName[] = u"Boost.MSAA.Enable";
    const size_t len = sizeof(kName);
    int64_t name = -1;
    for (size_t i = 0; i + len <= ro_size; i += 2) {
        if (ro[i] != 'B' || std::memcmp(ro + i, kName, len)) continue;
        if (name >= 0) return -1;
        name = int64_t(ro_addr + i);
    }
    if (name < 0) return -1;
    int64_t found = -1;
    for (size_t i = 0; i < words; i++) {
        const uint32_t w = text[i];
        if ((w & 0x9F00001F) != 0x90000001) continue;  // adrp x1
        int64_t imm = int64_t((w >> 5 & 0x7FFFF) << 2 | (w >> 29 & 3));
        if (imm & (1 << 20)) imm -= 1 << 21;
        const int64_t page = int64_t((text_addr + i * 4) & ~uint64_t(0xFFF)) + imm * 4096;
        if (page != (name & ~int64_t(0xFFF)) || i + 1 >= words) continue;
        if (text[i + 1] != (0x91000021u | uint32_t(name & 0xFFF) << 10)) continue;  // add x1, x1, #name
        for (size_t k = i + 2; k < words && k < i + 8; k++) {
            if (text[k] != 0x52800022u && text[k] != 0x320003E2u) continue;  // mov w2, #1 (movz or orr)
            if (found >= 0) return -1;
            found = int64_t(k * 4);
            break;
        }
    }
    return found;
}

}  // namespace dsr

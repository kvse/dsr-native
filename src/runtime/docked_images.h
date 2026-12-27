#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace dsr {

// The images the game draws its docked picture into have fixed sizes, whatever its resolution settings say: colour,
// depth and final picture at 1920x1080 for its top level (1.0.0 main+0x70a20c, +0x70a2a4, +0x70a4e8), colour and depth
// at 1600x900 for the middle one (+0x70a334, +0x70a3cc), and the screen's own images at 1920x1080 (+0x716184, right
// after the handheld ones: GameBuild::display_width). With a render scale the picture filled only their top left part,
// but the game's effects read the whole image: the picture shrank again and the empty rest came with it. The sizes are
// made to follow the picture, as the handheld ones do.
// Each site is `mov w1, #width` and `mov w2, #height` next to each other, then (all but the screen's) mov w4, #1 and
// mov x5, xzr. That is there three times and twice in every build seen; any other count means "not found".
struct DockedImageSite {
    uint64_t at_width, at_height;  // image offsets of the two instructions
    uint32_t width_insn, height_insn;
    int num, den;                  // the size as a multiple of the game's resolution (3/2 or 5/4)
};

// text: the code, text_addr: where it is in the image. display_width: the handheld screen width's instruction.
inline std::vector<DockedImageSite> FindDockedImages(const uint32_t* text, size_t words, uint64_t text_addr,
                                                     uint64_t display_width) {
    // mov wN, #imm as compilers write it: movz, or orr with a bitmask immediate.
    constexpr uint32_t k1920[2] = {0x5280F001, 0x32190FE1}, k1080[2] = {0x52808702, 0x52808702};
    constexpr uint32_t k1600[2] = {0x5280C801, 0x5280C801}, k900[2] = {0x52807082, 0x52807082};
    std::vector<DockedImageSite> out;
    auto pair = [&](size_t i, const uint32_t (&w)[2], const uint32_t (&h)[2], int num, int den) {
        const uint32_t a = text[i], b = text[i + 1];
        const bool aw = a == w[0] || a == w[1], ah = a == h[0] || a == h[1];
        const bool bw = b == w[0] || b == w[1], bh = b == h[0] || b == h[1];
        if (!(aw && bh) && !(ah && bw)) return false;
        const uint64_t at = text_addr + i * 4;
        out.push_back({aw ? at : at + 4, aw ? at + 4 : at, aw ? a : b, aw ? b : a, num, den});
        return true;
    };
    int large = 0, middle = 0, screen = 0;
    for (size_t i = 0; i + 8 < words; i++) {
        bool one = false, null = false;
        for (size_t k = i + 2; k < i + 8; k++) {
            one |= text[k] == 0x320003E4 || text[k] == 0x52800024;  // mov w4, #1
            null |= text[k] == 0xAA1F03E5;                          // mov x5, xzr
        }
        if (!one || !null) continue;
        if (pair(i, k1920, k1080, 3, 2)) large++;
        else if (pair(i, k1600, k900, 5, 4)) middle++;
    }
    if (display_width >= text_addr)
        for (size_t i = size_t(display_width - text_addr) / 4 + 1, n = 0; n < 10 && i + 1 < words; i++, n++)
            if (pair(i, k1920, k1080, 3, 2)) screen++;
    if (large != 3 || middle != 2 || screen != 1) out.clear();
    return out;
}

}  // namespace dsr

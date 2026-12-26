#pragma once

#include <cstdint>
#include <cstring>
#include <vector>

namespace dsr {

// Where the game puts its markers on the 3D world (the lock-on cursor, enemy health bars, damage numbers) when the
// frame is not 1280x720 (issues #178, #179). It projects the target (1.0.0: main+0x4bb370; 1.0.3 has that code in each
// of its three callers), multiplies by the frame's size, and divides both axes by one scale, width / 1280, to get to
// the HUD's 1280x720 layout. That is only right at 16:9: at 20:9 a target in the middle of the screen came out at 288
// of 720 (the lock-on cursor above its head), at 4:3 at 480.
//   Height: the height it multiplies by becomes width * 9/16, so the result is a height in the layout.
//   LimitX / LimitY: a marker is hidden outside the frame, but its position is in the layout by then. The limits become
//   the layout's 1280 / 720 (with a low render scale they hid markers in the right and lower part of the screen).
// Each site loads one of the frame's size floats: adrp xR / ldr xR, [xR, #got] / ldr sN, [xR] (or ld1 {vN.s}[1], [xR]).
// The three become movz wR / movk wR / fmov sN, wR (or mov vN.s[1], wR). xR is not used in between.
struct HudSite {
    enum Kind { Height, LimitX, LimitY } kind;
    uint32_t at[3], from[3];

    void Patched(int width, uint32_t to[3]) const {
        const float value = kind == LimitX ? 1280.0f : kind == LimitY ? 720.0f : float(width) * 9.0f / 16.0f;
        uint32_t bits;
        std::memcpy(&bits, &value, 4);
        const uint32_t r = from[0] & 31, n = from[2] & 31;
        const bool lane = (from[2] & 0xFFFFFC00u) == 0x0D409000u;  // ld1 {vN.s}[1], [xR]
        to[0] = 0x52A00000u | (bits >> 16) << 5 | r;
        to[1] = 0x72800000u | (bits & 0xFFFF) << 5 | r;
        to[2] = (lane ? 0x4E0C1C00u : 0x1E270000u) | r << 5 | n;
    }
};
struct HudSites {
    const char* build_id;
    std::vector<HudSite> sites;
};
// Generated from the three executables; every address load was resolved to the width or height float.
inline const std::vector<HudSites>& HudSiteBuilds() {
    static const std::vector<HudSites> kBuilds = {
        {"5a797a3a", {
            {HudSite::Height, {0x4bb630, 0x4bb638, 0x4bb644}, {0xB000EE09, 0xF9429129, 0xBD400122}},
            {HudSite::LimitX, {0x4ba6cc, 0x4ba6dc, 0x4ba6e4}, {0xD000EE10, 0xF9429610, 0xBD400202}},
            {HudSite::LimitY, {0x4ba704, 0x4ba708, 0x4ba70c}, {0xD000EE11, 0xF9429231, 0xBD400221}},
            {HudSite::LimitX, {0x4c4cb0, 0x4c4cc0, 0x4c4ccc}, {0x9000EDCB, 0xF942956B, 0xBD400162}},
            {HudSite::LimitY, {0x4c4cd8, 0x4c4ce0, 0x4c4cec}, {0x9000EDCA, 0xF942914A, 0xBD400140}},
            {HudSite::LimitX, {0x4f7a84, 0x4f7a8c, 0x4f7a90}, {0xB000EC28, 0xF9429508, 0xBD400101}},
            {HudSite::LimitY, {0x4f7ac0, 0x4f7ac8, 0x4f7acc}, {0xB000EC29, 0xF9429129, 0xBD400121}},
        }},
        {"6569410c", {
            {HudSite::Height, {0x4b4548, 0x4b454c, 0x4b4550}, {0x9000EDE8, 0xF9409D08, 0x0D409102}},
            {HudSite::Height, {0x4b4b44, 0x4b4b48, 0x4b4b5c}, {0x9000EDE9, 0xF9409D29, 0x0D409122}},
            {HudSite::Height, {0x4b4ce0, 0x4b4ce4, 0x4b4ce8}, {0x9000EDE8, 0xF9409D08, 0x0D409101}},
            {HudSite::LimitX, {0x4b3930, 0x4b3940, 0x4b3948}, {0xB000EDF0, 0xF940A210, 0xBD400202}},
            {HudSite::LimitY, {0x4b3968, 0x4b396c, 0x4b3970}, {0xB000EDF1, 0xF9409E31, 0xBD400221}},
            {HudSite::LimitX, {0x4be16c, 0x4be17c, 0x4be188}, {0xD000ED8B, 0xF940A16B, 0xBD400162}},
            {HudSite::LimitY, {0x4be194, 0x4be19c, 0x4be1a8}, {0xD000ED8A, 0xF9409D4A, 0xBD400140}},
            {HudSite::LimitX, {0x4f0cec, 0x4f0cf4, 0x4f0cf8}, {0x9000EC08, 0xF940A108, 0xBD400101}},
            {HudSite::LimitY, {0x4f0d28, 0x4f0d30, 0x4f0d34}, {0x9000EC09, 0xF9409D29, 0xBD400121}},
        }},
        {"df3766a2", {
            {HudSite::Height, {0x4b4548, 0x4b454c, 0x4b4550}, {0x9000EE08, 0xF9409508, 0x0D409102}},
            {HudSite::Height, {0x4b4b44, 0x4b4b48, 0x4b4b5c}, {0x9000EE09, 0xF9409529, 0x0D409122}},
            {HudSite::Height, {0x4b4ce0, 0x4b4ce4, 0x4b4ce8}, {0x9000EE08, 0xF9409508, 0x0D409101}},
            {HudSite::LimitX, {0x4b3930, 0x4b3940, 0x4b3948}, {0xB000EE10, 0xF9409A10, 0xBD400202}},
            {HudSite::LimitY, {0x4b3968, 0x4b396c, 0x4b3970}, {0xB000EE11, 0xF9409631, 0xBD400221}},
            {HudSite::LimitX, {0x4be16c, 0x4be17c, 0x4be188}, {0xD000EDAB, 0xF940996B, 0xBD400162}},
            {HudSite::LimitY, {0x4be194, 0x4be19c, 0x4be1a8}, {0xD000EDAA, 0xF940954A, 0xBD400140}},
            {HudSite::LimitX, {0x4f0cec, 0x4f0cf4, 0x4f0cf8}, {0x9000EC28, 0xF9409908, 0xBD400101}},
            {HudSite::LimitY, {0x4f0d28, 0x4f0d30, 0x4f0d34}, {0x9000EC29, 0xF9409529, 0xBD400121}},
        }},
    };
    return kBuilds;
}

}  // namespace dsr

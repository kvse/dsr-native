// Dust, smoke and other blended effects that test against an ordinary depth buffer, tested in their shader.
//
// Cutscene in the lava area (Thor, Adreno 740, Qualcomm's driver 512.676, captures of 2026-12-31): the hardware depth
// test rejected every dust draw in whole 128x128 blocks whose stored depth was empty (1.0), while a draw tested in its
// shader was kept there. shader_depth_test already does this against depth written through gl_FragDepth; this adds
// the other depth buffers. It brings back effects, not solid geometry lost the same way.
#pragma once

#include <cstdint>

namespace dsr::hle::nvn {

// The shader tests against a copy of the depth. A copy made inside a pass splits it, so only this many a frame.
constexpr uint32_t kMaxEffectSplits = 4;

struct EffectDraw {
    bool depth_test = false, depth_write = false, stencil_test = false, blended = false;
    bool depth_offset = false;  // moved by a polygon offset (MovesDepth)
    bool any_offset = false;    // test those too
    int func = 8;               // NVN depth function; 8 = always
    bool depth_ready = false;   // the depth was written and has no clear pending
    bool splits_pass = false;   // a new copy is needed, and the open pass uses this depth
    uint32_t splits_this_frame = 0;
};

// `setting`: effect_depth_test (settings.txt): 0 = off, 1 = on Qualcomm's own driver, 2 = on every driver,
// 3 = as 1, also for draws moved by a polygon offset.
inline bool EffectDepthOn(int setting, bool qualcomm) { return setting == 2 || (setting > 0 && qualcomm); }

// A polygon offset that is switched on but zero moves nothing (the game leaves it on for its dust).
inline bool MovesDepth(bool on, float factor, float units) { return on && (factor != 0 || units != 0); }

inline bool TestsEffectInShader(const EffectDraw& d) {
    return d.depth_test && !d.depth_write && d.blended && !d.stencil_test && (!d.depth_offset || d.any_offset) && d.func != 8 &&
           d.depth_ready && (!d.splits_pass || d.splits_this_frame < kMaxEffectSplits);
}

}  // namespace dsr::hle::nvn

#pragma once

#include <cstdint>

namespace dsr::hle::nvn {

// sharp_hud: whether any sharp image has been in use this frame. Only then can a draw sample one, so only then are its
// textures looked up to find out (every texture of every draw into the frame, about 1 us a draw on an Adreno 810).
// An image that stops being used later in the frame changes nothing here: looking once too often is harmless.
struct SharpUse {
    uint64_t looked = 0, skipped = 0;  // draws, for the log

    void Start() { any_ = true; }
    void FrameEnd() { any_ = false; }
    bool MustLook() {
        ++(any_ ? looked : skipped);
        return any_;
    }

private:
    bool any_ = false;
};

}  // namespace dsr::hle::nvn

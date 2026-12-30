// Whether anything reads a copy of the picture before the next one replaces it. With lighter_post_fx the game still
// makes the small copies its depth of field and bloom would read (640x360 and 160x90: about 1.5 ms of GPU time a frame
// on a Mali-G68), but those effects are off. Learned per image, not assumed: a copy is left out only after kLearn in a
// row went unread, and a read after that ends it for good for that image.
#pragma once

#include <cstdint>

namespace dsr::hle::nvn {

class CopyUse {
public:
    static constexpr uint32_t kLearn = 120;  // copies: two seconds at 60 fps

    // The game is about to copy into the image. True: leave it out.
    bool Copy() {
        if (never_) return false;
        if (unread_ >= kLearn) return left_out_ = true;
        if (copied_) unread_++;
        copied_ = true;
        return unread_ >= kLearn && (left_out_ = true);
    }
    // Something reads the image. True: the last copy was left out, so it reads an old picture.
    bool Read() {
        const bool late = left_out_;
        never_ |= late;
        left_out_ = copied_ = false;
        unread_ = 0;
        return late;
    }

private:
    uint32_t unread_ = 0;  // copies in a row nothing read
    bool copied_ = false;  // a copy nothing has read so far
    bool left_out_ = false, never_ = false;
};

}  // namespace dsr::hle::nvn

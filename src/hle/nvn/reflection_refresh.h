#pragma once

#include <cstdint>

namespace dsr::hle::nvn::water {

// Settings `reflections`: how often the mirrored world of the water is drawn. HalfRate draws it every second frame and
// shows the last one in between, Off leaves the water with the colour the game clears its reflection to.
enum class Reflections { Original = 0, HalfRate = 1, Off = 2 };
constexpr Reflections ReflectionsFor(int setting) {
    return setting == 1 ? Reflections::HalfRate : setting == 2 ? Reflections::Off : Reflections::Original;
}

// Decides at a reflection's first draw what happens to all of it.
class Refresh {
public:
    enum Action { Draw, Reuse, Blank };

    // `kept`: our image still holds a finished reflection. `source`: the game's own target for it.
    Action Begin(Reflections setting, uint64_t frame, uint64_t source, bool kept) {
        if (frame != frame_) {
            // Several waters in the last frame: the image holds only the last one's reflection.
            shared_ = frame_ + 1 == frame && count_ > 1;
            frame_ = frame;
            count_ = 0;
        }
        ++count_;
        if (setting == Reflections::Off) return Blank;
        if (setting == Reflections::HalfRate && kept && count_ == 1 && !shared_ && source == source_ &&
            drawn_ + 1 == frame)
            return Reuse;
        drawn_ = frame;
        source_ = source;
        return Draw;
    }

private:
    uint64_t frame_ = 0, drawn_ = 0, source_ = 0;
    unsigned count_ = 0;
    bool shared_ = false;
};

}  // namespace dsr::hle::nvn::water

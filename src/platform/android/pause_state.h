#pragma once

namespace dsr::android {

// Owned by the activity glue and UI callbacks. The caller serializes changes with
// application of the combined state so a delayed menu dismissal cannot resume a stopped game.
struct PauseState {
    enum class Reason { Background, Menu, ScreenOff };
    bool background = true;
    bool menu = false;
    bool screen_off = false;

    bool Set(Reason reason, bool held) {
        switch (reason) {
            case Reason::Background: background = held; break;
            case Reason::Menu: menu = held; break;
            case Reason::ScreenOff: screen_off = held; break;
        }
        return background || menu || screen_off;
    }
};

}  // namespace dsr::android

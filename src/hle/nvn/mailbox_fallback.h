// present_mode mailbox with a full GPU: FIFO for a while. A frame is handed over when its commands are submitted, long
// before the GPU has finished it. Once the GPU runs about two refreshes behind, the next frame replaces it while it
// still waits: every second frame was drawn and never shown (Thor in Docked mode, 2026-12-30: 595 frames drawn in 10 s,
// 301 shown, GPU 99 % busy). FIFO replaces nothing. For one frame per refresh only: above that mailbox drops by design.
#pragma once

#include <algorithm>
#include <cstdint>

namespace dsr::hle::nvn {

class MailboxFallback {
public:
    // Once per frame: the time, the frames shown and never shown so far, and the GPU's load (0 to 1) of late.
    // True: fifo() changed.
    bool Frame(int64_t now_ns, uint64_t shown, uint64_t lost, double load) {
        if (!window_) return Start(now_ns, shown, lost), false;
        if (now_ns - window_ < kSecond) return false;
        const uint64_t s = shown - shown_, l = lost - lost_;
        Start(now_ns, shown, lost);
        if (fifo_) {
            calm_ = load < kFull ? calm_ + 1 : 0;
            if (calm_ < 3 || now_ns - changed_ < hold_) return false;
            return Change(false, now_ns);
        }
        // Few frames: a pause or loading, which says nothing.
        const bool bad = s + l >= 30 && l * 4 >= s + l && load >= kFull;
        bad_ = bad ? bad_ + 1 : 0;
        if (bad_ < 3) return false;  // a hitch can reach into two of them
        // Mailbox failed again soon after the last time: longer now, so the picture does not switch back and forth.
        hold_ = changed_ && now_ns - changed_ < 30 * kSecond ? std::min(hold_ * 2, kLongest) : kShortest;
        return Change(true, now_ns);
    }
    bool fifo() const { return fifo_; }
    void Reset() { *this = {}; }

private:
    static constexpr int64_t kSecond = 1'000'000'000, kShortest = 15 * kSecond, kLongest = 120 * kSecond;
    static constexpr double kFull = 0.85;
    void Start(int64_t now_ns, uint64_t shown, uint64_t lost) {
        window_ = now_ns;
        shown_ = shown;
        lost_ = lost;
    }
    bool Change(bool fifo, int64_t now_ns) {
        fifo_ = fifo;
        changed_ = now_ns;
        window_ = 0;  // the frames on their way during the change count for neither
        bad_ = calm_ = 0;
        return true;
    }
    int64_t window_ = 0, changed_ = 0, hold_ = kShortest;
    uint64_t shown_ = 0, lost_ = 0;
    int bad_ = 0, calm_ = 0;
    bool fifo_ = false;
};

}  // namespace dsr::hle::nvn

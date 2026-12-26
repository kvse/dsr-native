// Tells when the GPU runs well below its own speed although it has more work than it can finish: a phone holding its
// clock down for heat or power (#173: an Adreno 810 at 0.36 of its speed for most of a session, while Android's thermal
// status said no more than "light" and "moderate").
//
// Apps can't read the GPU's clock on most phones. The measure is a pass whose work never changes (the game's small
// compute pass, one full-size dispatch a frame): the best time seen this session over the time now. A slow GPU alone is
// normal, clocks fall when there is little to do, so it also has to be overloaded.
#pragma once

#include <cstdint>
#include <map>
#include <string>

namespace dsr::hle::nvn {

struct GpuSpeed {
    static constexpr double kSlow = 0.6;       // of the best speed: held back, if overloaded
    static constexpr double kRecovered = 0.75;
    static constexpr int kMinSamples = 2;      // of a pass before its best time counts
    enum class Change { None, Started, Ended };

    struct Pass {
        double best_ms = 0;
        int samples = 0;
    };
    std::map<std::string, Pass> passes;  // by label (its size is in it: the render scale can change)
    double speed = 0;                    // of the last sample, 0 = not known yet
    bool limited = false;
    bool suspect = false;                // the last sample was slow: started if the next one is too (single dips are common)
    double since_s = 0, limited_s = 0;   // when it started; the total before that
    int episodes = 0;

    // `ms`: the fixed pass; `frame_ms`: the GPU time of the whole frame; `budget_ms`: the frame period aimed at.
    Change Sample(const std::string& pass, double ms, double frame_ms, double budget_ms, double now_s) {
        if (ms <= 0) return Change::None;
        Pass& p = passes[pass];
        p.samples++;
        if (!p.best_ms || ms < p.best_ms) p.best_ms = ms;
        if (p.samples < kMinSamples) return Change::None;
        speed = p.best_ms / ms;
        if (!limited && speed < kSlow && frame_ms > budget_ms) {
            if (!suspect) {
                suspect = true;
                since_s = now_s;
                return Change::None;
            }
            suspect = false;
            limited = true;
            episodes++;
            return Change::Started;
        }
        suspect = false;
        if (limited && speed >= kRecovered) {
            limited = false;
            limited_s += now_s - since_s;
            return Change::Ended;
        }
        return Change::None;
    }
    double LimitedSeconds(double now_s) const { return limited_s + (limited ? now_s - since_s : 0); }
};

}  // namespace dsr::hle::nvn

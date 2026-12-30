#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace dsr::hle::nvn {

// The render thread can wait on only one pipeline at a time. Under the compiler
// mutex, promote that exact job without disturbing the order of the rest.
// A worker may already own it, in which case it must never be queued again.
template <class Queue, class Job>
bool PromoteBlockingPipeline(Queue& queue, const Job& job) {
    auto it = std::find(queue.begin(), queue.end(), job);
    if (it == queue.end()) return false;
    (*it)->blocking = true;
    std::rotate(queue.begin(), it, it + 1);
    return true;
}

// How many pipelines safe mode preloads at once. A build can take a good part of a second in this driver, so one at
// a time while the world is drawn. In menus and loading screens every compiler thread but one, which stays free for
// what the game asks for itself.
inline size_t SafePreloadLimit(bool in_world, size_t compilers) {
    return in_world || compilers < 3 ? 1 : compilers - 1;
}

// Estimate a timestamp rate error from the enclosing GPU span, NOT the sum
// of potentially overlapping submissions. A span can be short due to idle time.
// Only correct persistent over-reporting in busy, roughly ten-second windows.
struct PvrTimestampCalibration {
    double ratio = 1.0;
    double candidate = 0;
    unsigned samples = 0, misses = 0;

    void Observe(double span_ms, double wall_ms, unsigned valid, unsigned invalid) {
        const bool usable = wall_ms >= 10000 && wall_ms <= 11000 && valid >= 100 && !invalid;
        const double r = usable ? span_ms / wall_ms : 0;
        const bool high = r >= 1.25 && r <= 3.0;
        if (ratio != 1.0) {
            if (high && std::abs(r - ratio) <= 0.06 * ratio) {
                misses = 0;
                return;
            }
            // Ignore a transient loading gap. Relearn if the clock no longer agrees.
            if (++misses < 2) return;
            *this = {};
        }
        if (!high) {
            samples = 0;
            candidate = 0;
            return;
        }
        if (std::abs(r - candidate) > 0.04 * candidate) {
            samples = 0;
            candidate = r;
        }
        candidate += (r - candidate) / double(++samples);
        if (samples >= 3) ratio = candidate;
    }
};

}  // namespace dsr::hle::nvn

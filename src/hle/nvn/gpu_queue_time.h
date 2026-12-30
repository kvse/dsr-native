// How long the GPU's queue had work, by our own clock: from handing a submission to the driver until it is done. The
// driver's timestamps can be wrong (PanVK 4.0.1 on a Mali-G68: 10 ms of GPU time a frame while the CPU waited 12 ms
// a frame for the GPU to finish). The render thread looks at the submissions now and then, so a submission's end is
// known as a range: after the last look that found it unfinished, before the first one that found it done.
// Having work is not the same as being busy: waiting for a swapchain image or a slow driver counts too.
#pragma once

#include <algorithm>
#include <cstdint>

namespace dsr::hle::nvn {

class GpuQueueTime {
public:
    // Times in ms, any one clock. In submission order.
    struct Submission {
        double before = 0;      // before vkQueueSubmit
        double after = 0;       // after it
        double unfinished = 0;  // last seen unfinished (0: never)
        double done = 0;        // first seen done
    };
    struct Result {
        double at_least = 0, at_most = 0;  // the queue had work this long
        double latency = 0;                // average from vkQueueSubmit to seen done
        uint64_t count = 0;
    };

    void Add(const Submission& s) {
        Cover(s.after, s.unfinished, &least_end_, &sum_.at_least);
        Cover(s.before, s.done, &most_end_, &sum_.at_most);
        sum_.latency += s.done - s.before;
        sum_.count++;
    }
    // The sums since the last call.
    Result Take() {
        Result r = sum_;
        if (r.count) r.latency /= double(r.count);
        sum_ = {};
        return r;
    }

private:
    // Adds the part of from..to that is not covered yet.
    static void Cover(double from, double to, double* end, double* sum) {
        from = std::max(from, *end);
        if (to <= from) return;
        *sum += to - from;
        *end = to;
    }
    double least_end_ = 0, most_end_ = 0;
    Result sum_;
};

}  // namespace dsr::hle::nvn

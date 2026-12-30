#pragma once

#include <algorithm>
#include <cstdint>

namespace dsr::platform {

// Monotonic nanoseconds. A zero target marks a skipped frame (pause/resume).
struct FrameHint {
    int64_t start = 0, work = 0, target = 0, cpu = 0;
};

enum class HintReject { None, Clock, Timestamp, Order, Stale, Excessive };

struct HintDurations {
    int64_t cpu = 0, gpu = 0, total = 0;
    HintReject reject = HintReject::None;
    int64_t excluded = 0;  // elapsed time above the estimated serial work bound
};

// Results arrive on slot reuse, sometimes out of order during a full drain.
// Accumulate the union of GPU intervals: overlapping submissions count once.
// All fields except the raw tick arguments are in nanoseconds.
struct HintTimeline {
    struct Part {
        uint64_t seq = 0, begin = 0, end = 0;
        int64_t submit = 0;
        bool present = false;
        FrameHint frame{};
    };
    static constexpr unsigned capacity = 4;  // at most one outstanding result per Vulkan slot
    Part pending[capacity]{};
    uint64_t next = 1, previous_end = 0, first_tick = 0;
    int64_t first_submit = 0;
    double active = 0;
    HintReject invalid = HintReject::None;
    bool previous_present = false;
    unsigned boundaries = 0, long_gaps = 0;  // separate from the periodic log window

    struct Gap {
        double sum = 0, peak = 0;
        unsigned count = 0;
        void Add(double ns) {
            if (ns < 0 || ns > 250e6) return;  // ignore discontinuities and long pauses
            sum += ns;
            peak = std::max(peak, ns);
            ++count;
        }
        double MeanMs() const { return count ? sum / count / 1e6 : 0; }
    };
    Gap submissions{}, gpu_gaps{};
    int64_t last_submit = 0;
    uint64_t last_end = 0;
    unsigned missing = 0;

    template<class Report>
    void Add(Part p, double ns_per_tick, Report report) {
        pending[p.seq % capacity] = p;
        while (pending[next % capacity].seq == next) {
            const Part& part = pending[next++ % capacity];
            if (last_submit && part.submit) submissions.Add(double(part.submit - last_submit));
            last_submit = part.submit;
            if (part.end > part.begin && ns_per_tick > 0) {
                // Top/bottom timestamp spans can overlap. A gap is an estimate, not a hardware idle counter.
                if (last_end) {
                    const double gap = double(part.begin > last_end ? part.begin - last_end : 0) * ns_per_tick;
                    gpu_gaps.Add(gap);
                    // Only gaps from a present to the next frame can justify starting that frame earlier.
                    if (previous_present && gap < 50e6) {
                        ++boundaries;
                        if (gap >= 1e6) ++long_gaps;
                    }
                }
                last_end = part.end;
            } else {
                ++missing;
                last_end = 0;
            }
            previous_present = part.present;
            if (!first_submit) {
                first_submit = part.submit;
                first_tick = part.begin;
            }
            if (part.end <= part.begin || part.submit <= 0 || !(ns_per_tick > 0))
                invalid = HintReject::Timestamp;
            else if (invalid == HintReject::None) {
                if (part.begin < first_tick || part.end < previous_end || part.submit < first_submit)
                    invalid = HintReject::Order;
                else
                    active += double(part.end - std::max(previous_end, part.begin)) * ns_per_tick;
            }
            previous_end = part.end;
            if (!part.present) continue;
            const auto& f = part.frame;
            if (f.target > 0) {
                HintDurations result{};
                // Do not treat the queue ahead of this frame as work. The CPU and GPU can
                // overlap, so bound the estimate between the longer component and their sum.
                // Keep a separate wall-time guard for loading, pauses and stale samples.
                constexpr int64_t stale = 250000000;
                if (invalid != HintReject::None) result.reject = invalid;
                else if (f.start <= 0 || f.cpu <= 0 || f.work <= 0) result.reject = HintReject::Clock;
                else if (first_submit < f.start) result.reject = HintReject::Order;
                else if (active < 1) result.reject = HintReject::Timestamp;
                else if (f.work > stale || part.submit - f.start > stale) result.reject = HintReject::Stale;
                else if (active > 125e6 || f.cpu > 125000000) result.reject = HintReject::Excessive;
                else {
                    const double span = double(part.end - first_tick) * ns_per_tick;
                    const double tail = double(part.end - part.begin) * ns_per_tick;
                    const double elapsed = std::max(double(first_submit - f.start) + span,
                                                    double(part.submit - f.start) + tail);
                    if (elapsed > stale) result.reject = HintReject::Stale;
                    else {
                        result.cpu = f.cpu;
                        result.gpu = int64_t(active);
                        const auto wall = std::max(f.work, int64_t(elapsed));
                        result.total = std::clamp(wall, std::max(result.cpu, result.gpu), result.cpu + result.gpu);
                        result.excluded = std::max<int64_t>(0, wall - result.total);
                    }
                }
                report(f, result);  // incomplete, stale or invalid: use the original report
            }
            first_submit = previous_end = first_tick = 0;
            active = 0;
            invalid = HintReject::None;
        }
    }
};

}  // namespace dsr::platform

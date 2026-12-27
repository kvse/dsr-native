#pragma once

#include <algorithm>
#include <cstdint>

namespace dsr::platform {

// Monotonic nanoseconds. A zero target marks a skipped frame (pause/resume).
struct FrameHint {
    int64_t start = 0, work = 0, target = 0, cpu = 0;
};

struct HintDurations {
    int64_t cpu = 0, gpu = 0, total = 0;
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
    bool valid = true;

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
                if (last_end) gpu_gaps.Add(double(part.begin > last_end ? part.begin - last_end : 0) * ns_per_tick);
                last_end = part.end;
            } else {
                ++missing;
                last_end = 0;
            }
            if (!first_submit) {
                first_submit = part.submit;
                first_tick = part.begin;
            }
            if (part.end <= part.begin || part.submit <= 0 || part.begin < first_tick ||
                part.end < previous_end || !(ns_per_tick > 0)) valid = false;
            if (valid) active += double(part.end - std::max(previous_end, part.begin)) * ns_per_tick;
            previous_end = part.end;
            if (!part.present) continue;
            const auto& f = part.frame;
            if (f.target > 0) {
                HintDurations result{};
                if (valid && f.start > 0 && f.cpu > 0 && first_submit >= f.start) {
                    // Estimate completion from the first submission and GPU span.
                    // Include CPU/GPU overlap only once, never time spent reading back a fence.
                    const double span = double(part.end - first_tick) * ns_per_tick;
                    const double elapsed = std::max(double(first_submit - f.start) + span,
                                                    double(part.submit - f.start) + double(part.end - part.begin) * ns_per_tick);
                    const int64_t limit = f.target * 4;
                    if (active >= 1 && elapsed <= limit && f.cpu <= limit && f.work <= limit) {
                        result.cpu = f.cpu;
                        result.gpu = int64_t(active);
                        result.total = std::max({f.work, f.cpu, int64_t(elapsed)});
                    }
                }
                report(f, result);  // incomplete, stale or invalid: use the original report
            }
            first_submit = previous_end = first_tick = 0;
            active = 0;
            valid = true;
        }
    }
};

}  // namespace dsr::platform

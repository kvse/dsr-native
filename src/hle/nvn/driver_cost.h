// What the recorder's calls into the Vulkan driver cost, by function, measured on one command buffer in kEvery.
// On the system driver of an Adreno 810 the recorder takes three times as long per draw as on Turnip (#173), and its
// samples there show no caller (the driver keeps no frame pointers): this names the calls that take the time.
//
// Wrap() puts a small function in front of a loaded entry point. It only reads the clock while Sample() is on, which
// the thread recording commands turns on and off around a whole command buffer.
#pragma once

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>
#include <type_traits>
#include <utility>

namespace dsr::hle::nvn {

enum class DriverCall : int {
    Pipeline, BindSets, AllocSets, WriteSets, Vertex, Index, Push, Viewport, Scissor, Blend, StencilRef, StencilWrite,
    StencilCompare, Bias, Draw, DrawIndexed, BeginPass, EndPass, BeginPassObject, EndPassObject, Barrier, Timestamp,
    Reset, Begin, End, Count
};
inline constexpr const char* kDriverCallNames[int(DriverCall::Count)] = {
    "pipeline", "bind sets", "allocate sets", "write sets", "vertex buffers", "index buffer", "push constants",
    "viewport", "scissor", "blend constants", "stencil reference", "stencil write mask", "stencil compare mask",
    "depth bias", "draw", "draw indexed", "begin pass", "end pass", "begin pass object", "end pass object",
    "barrier", "timestamp", "reset commands",
    "begin commands", "end commands"};

struct DriverCost {
    static constexpr uint32_t kEvery = 17;            // no common factor with the slots or the submissions of a frame
    // Counted again on their own. Qualcomm's driver spends about 0.5 ms in most resets and some ends (Thor, 2026-12-26):
    // real work, not the thread losing its core.
    static constexpr int64_t kLongNs = 200'000;
    struct Entry {
        uint64_t calls = 0, ns = 0, long_calls = 0, long_ns = 0;
    };
    Entry entries[int(DriverCall::Count)]{};
    bool on = false;
    uint32_t buffers = 0, sampled = 0;

    static int64_t Now() {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(
                   std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    void BeginBuffer() {
        on = buffers++ % kEvery == 0;
        sampled += on;
    }
    void EndBuffer() { on = false; }
    void Add(DriverCall c, int64_t ns) {
        Entry& e = entries[int(c)];
        e.calls++;
        e.ns += uint64_t(ns > 0 ? ns : 0);
        if (ns > kLongNs) {
            e.long_calls++;
            e.long_ns += uint64_t(ns);
        }
    }
    // One line, the most expensive first; starts over. `clock_ns`: what reading the clock adds to each call.
    std::string Take(double clock_ns) {
        struct Row { int i; double ms; } rows[int(DriverCall::Count)];
        int n = 0;
        double total = 0;
        for (int i = 0; i < int(DriverCall::Count); i++) {
            const Entry& e = entries[i];
            if (!e.calls) continue;
            const double ns = double(e.ns) - clock_ns * double(e.calls);
            rows[n++] = {i, ns > 0 ? ns / 1e6 : 0.0};
            total += rows[n - 1].ms;
        }
        for (int a = 1; a < n; a++)
            for (int b = a; b > 0 && rows[b].ms > rows[b - 1].ms; b--) std::swap(rows[b], rows[b - 1]);
        char s[192];
        snprintf(s, sizeof(s), "%u of %u command buffers timed, %.1f ms in the driver:", sampled, buffers, total);
        std::string out = s;
        for (int k = 0; k < n; k++) {
            const Entry& e = entries[rows[k].i];
            snprintf(s, sizeof(s), " %s %.1f ms (%llu calls, %.2f us each", kDriverCallNames[rows[k].i], rows[k].ms,
                     (unsigned long long)e.calls, rows[k].ms * 1000.0 / double(e.calls));
            out += s;
            if (e.long_calls) {
                snprintf(s, sizeof(s), "; %llu over 0.2 ms: %.1f ms", (unsigned long long)e.long_calls,
                         double(e.long_ns) / 1e6);
                out += s;
            }
            out += ");";
        }
        for (Entry& e : entries) e = {};
        buffers = sampled = 0;
        return out;
    }
};
inline DriverCost g_driver_cost;

template <DriverCall C, typename F>
struct TimedDriverCall;
template <DriverCall C, typename R, typename... A>
struct TimedDriverCall<C, R (*)(A...)> {
    static inline R (*real)(A...) = nullptr;
    static R Call(A... a) {
        DriverCost& cost = g_driver_cost;
        if (!cost.on) return real(a...);
        const int64_t t0 = DriverCost::Now();
        if constexpr (std::is_void_v<R>) {
            real(a...);
            cost.Add(C, DriverCost::Now() - t0);
        } else {
            const R r = real(a...);
            cost.Add(C, DriverCost::Now() - t0);
            return r;
        }
    }
};
// Puts the timer in front of `fn` (safe to repeat: the renderer loads its functions again after a restart).
template <DriverCall C, typename F>
void WrapDriverCall(F& fn) {
    using T = TimedDriverCall<C, F>;
    if (!fn || fn == &T::Call) return;
    T::real = fn;
    fn = &T::Call;
}

}  // namespace dsr::hle::nvn

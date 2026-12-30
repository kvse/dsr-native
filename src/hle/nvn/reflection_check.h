#pragma once

#include <cstddef>
#include <cstdint>
#include <unordered_map>

#include "hle/nvn/water.h"

namespace dsr::hle::nvn::water {

// The two reflection experiments, each with its own switch: turning real culling on must never bring the depth
// discard back with it (settings.txt reflection_optimizations asks for them, bit 1 depth, bit 2 culling).
enum class DepthMode { Simulate, Drop };
enum class CullMode { Verify, Skip };
struct Controls {
    bool depth_watch, depth_drop;  // R2: follow the reflection's depth stores; really leave them out
    bool cull_check, cull_skip;    // R3: check draws against the view; really skip them
};
constexpr Controls ControlsFor(int bits, DepthMode depth, CullMode cull) {
    const bool r2 = (bits & 1) != 0, r3 = (bits & 2) != 0;
    return {r2, r2 && depth == DepthMode::Drop, r3, r3 && cull == CullMode::Skip};
}
constexpr bool DropsDepth(const Controls& c, bool predicted_unused) { return c.depth_drop && predicted_unused; }

// The three static vertex programs of the reflection: their place in the per-shader counters, or -1.
constexpr int kPrograms = 3;
constexpr uint64_t kProgramHash[kPrograms] = {0xa083e92aa5b4c639ull, 0xb4279ed4401fd029ull, 0x3d9395ce1628a935ull};
constexpr int ProgramIndex(uint64_t hash) {
    for (int i = 0; i < kPrograms; ++i)
        if (kProgramHash[i] == hash) return i;
    return -1;
}

// Why a GPU check was made. Proof: the one that may allow a skip later. Outside: a sample of the draws predicted
// outside, for the counters only. Control: a draw predicted visible. An empty result can also mean "hidden behind
// something", so the control draws show how often this test sees anything at all.
enum class CheckKind { Proof, Outside, Control };
constexpr bool Contradicts(CheckKind kind, bool visible) { return visible && kind != CheckKind::Control; }

// What changed since a mesh was last drawn. A mesh drawn several times a frame with other transforms counts as moved.
class Motion {
public:
    enum Change { NewMesh, Gap, Moved, Same };
    static constexpr size_t kMax = 1024;
    Change See(uint64_t mesh, uint64_t projection, uint64_t frame) {
        auto it = seen_.find(mesh);
        if (it == seen_.end()) {
            if (seen_.size() >= kMax) seen_.clear();
            seen_[mesh] = {projection, frame};
            return NewMesh;
        }
        const Last old = it->second;
        it->second = {projection, frame};
        if (frame > old.frame + 1) return Gap;
        return old.projection != projection ? Moved : Same;
    }
    size_t Size() const { return seen_.size(); }

private:
    struct Last { uint64_t projection, frame; };
    std::unordered_map<uint64_t, Last> seen_;
};

// Which mesh + projection pairs were checked. The same view is not checked again for two seconds at 60 fps, so a
// still camera cannot pass repeats off as coverage.
class Coverage {
public:
    static constexpr size_t kMax = 4096;
    static constexpr uint64_t kRepeat = 120;
    bool Due(uint64_t key, uint64_t frame) const {
        auto it = checked_.find(key);
        return it == checked_.end() || frame - it->second >= kRepeat;
    }
    // True for a pair never checked before. A full table remembers no more, and claims nothing new either.
    bool Mark(uint64_t key, uint64_t frame) {
        auto it = checked_.find(key);
        if (it != checked_.end()) {
            it->second = frame;
            return false;
        }
        if (checked_.size() >= kMax) return false;
        checked_.emplace(key, frame);
        return true;
    }
    size_t Size() const { return checked_.size(); }

private:
    std::unordered_map<uint64_t, uint64_t> checked_;
};

// Checks per frame. The control draw is another one each frame (the first 8 take turns).
class CheckBudget {
public:
    static constexpr unsigned kOutside = 3;
    bool Outside(uint64_t frame) {
        Start(frame);
        if (outside_ >= kOutside) return false;
        ++outside_;
        return true;
    }
    bool Control(uint64_t frame) {
        Start(frame);
        return candidate_++ == frame % 8;
    }

private:
    void Start(uint64_t frame) {
        if (frame == frame_) return;
        frame_ = frame;
        outside_ = candidate_ = 0;
    }
    uint64_t frame_ = UINT64_MAX;
    unsigned outside_ = 0, candidate_ = 0;
};

// CPU time from a sample of the calls: the clock is read for one call in `every` (0 = never).
struct CostSample {
    uint64_t calls = 0, samples = 0;
    double ns = 0;
    bool Next(unsigned every) { return calls++, every && (calls - 1) % every == 0; }
    void Add(double t) {
        ns += t;
        ++samples;
    }
    double TotalNs() const { return samples ? ns / double(samples) * double(calls) : 0; }
};

}  // namespace dsr::hle::nvn::water

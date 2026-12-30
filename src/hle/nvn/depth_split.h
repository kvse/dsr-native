// Why a render pass was split to copy its depth for a shader, and whether that could have been avoided. The reason
// also decides whether the pass is remembered for a copy before its start (early_depth.h). A split pass is stored and, when it goes on, loaded again, which is dear
// on tile-based GPUs (all phones).
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace dsr::hle::nvn {

enum class SplitKind : int {
    CopyStillGood,  // this image was not written since its last copy (only another depth image was)
    Resting,        // a copy at the pass start would have done, but those are paused after repeated misses
    OtherPass,      // the same, but the one place remembered for this image is another pass of the frame
    NotRemembered,  // the same, but nothing was remembered (the first time, or not needed lately)
    OtherReason,    // the same, and the right place was remembered
    WrittenInPass,  // depth was written in this pass before the read: the copy is needed here
    Cleared,        // the pass began by clearing depth: there was nothing to copy at its start
    Count
};
inline constexpr const char* kSplitKindNames[int(SplitKind::Count)] = {
    "copy was still good", "early copies resting", "another pass remembered", "nothing remembered", "other reason",
    "depth written in the pass", "pass began with a clear"};
constexpr bool Avoidable(SplitKind k) { return k != SplitKind::WrittenInPass && k != SplitKind::Cleared; }

struct SplitFacts {
    bool copied = false;       // a copy of this very image exists
    uint64_t copy_writes = 0;  // writes to this image: when it was copied, when the pass started, now
    uint64_t pass_writes = 0;
    uint64_t writes = 0;
    bool cleared = false;  // the pass started from a clear
    bool remembered = false, resting = false, other_pass = false;  // the early copy's state for this image
};
inline SplitKind ClassifySplit(const SplitFacts& f) {
    if (f.copied && f.copy_writes == f.writes) return SplitKind::CopyStillGood;
    if (f.writes != f.pass_writes) return SplitKind::WrittenInPass;
    if (f.cleared) return SplitKind::Cleared;
    if (!f.remembered) return SplitKind::NotRemembered;
    if (f.resting) return SplitKind::Resting;
    return f.other_pass ? SplitKind::OtherPass : SplitKind::OtherReason;
}

class SplitStats {
public:
    static constexpr size_t kMaxPlaces = 256;

    // `pass`: which pass of the frame on this depth image, from 1.
    void Split(SplitKind k, int w, int h, uint64_t fs, uint32_t pass) {
        kinds_[int(k)].splits++;
        frame_splits_++;
        last_ = int(k);
        const Place p{w, h, pass, fs, int(k)};
        auto it = places_.find(p);
        if (it != places_.end()) it->second++;
        else if (places_.size() < kMaxPlaces) places_[p] = 1;
    }
    // The next pass started; `resumed`: on the targets of the one before.
    void PassStarted(bool resumed) {
        if (last_ >= 0 && resumed) kinds_[last_].reopened++;
        last_ = -1;
    }
    void EndFrame(bool water) {
        frames_[water]++;
        splits_[water] += frame_splits_;
        frame_splits_ = 0;
        last_ = -1;
    }
    bool Empty() const {
        for (const Kind& k : kinds_)
            if (k.splits) return false;
        return true;
    }
    size_t places() const { return places_.size(); }

    std::string Report() const {
        uint64_t all = 0, avoidable = 0;
        for (int k = 0; k < int(SplitKind::Count); k++) {
            all += kinds_[k].splits;
            if (Avoidable(SplitKind(k))) avoidable += kinds_[k].splits;
        }
        char s[200];
        snprintf(s, sizeof(s), "%llu splits, %llu avoidable:", (unsigned long long)all, (unsigned long long)avoidable);
        std::string out = s;
        for (int k = 0; k < int(SplitKind::Count); k++) {
            if (!kinds_[k].splits) continue;
            snprintf(s, sizeof(s), " %s %llu (%llu reopened);", kSplitKindNames[k], (unsigned long long)kinds_[k].splits,
                     (unsigned long long)kinds_[k].reopened);
            out += s;
        }
        const auto per = [&](int i) { return frames_[i] ? double(splits_[i]) / double(frames_[i]) : 0.0; };
        snprintf(s, sizeof(s), " with water %.2f splits a frame (%llu frames), without %.2f (%llu frames)", per(1),
                 (unsigned long long)frames_[1], per(0), (unsigned long long)frames_[0]);
        return out + s;
    }
    // The places split most often: the draw whose shader asked for the depth.
    std::string Places(size_t most = 8) const {
        std::vector<std::pair<uint64_t, Place>> v;
        for (const auto& [p, n] : places_) v.push_back({n, p});
        std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        std::string out;
        for (size_t i = 0; i < v.size() && i < most; i++) {
            const auto& [w, h, pass, fs, kind] = v[i].second;
            char s[160];
            snprintf(s, sizeof(s), "%s%dx%d pass %u fs %016llx: %llu, %s", i ? "; " : "", w, h, pass,
                     (unsigned long long)fs, (unsigned long long)v[i].first, kSplitKindNames[kind]);
            out += s;
        }
        return out;
    }
    void Reset() { *this = SplitStats{}; }

private:
    using Place = std::tuple<int, int, uint32_t, uint64_t, int>;  // size, pass, fragment shader, kind
    struct Kind {
        uint64_t splits = 0, reopened = 0;
    } kinds_[int(SplitKind::Count)];
    std::map<Place, uint64_t> places_;
    uint64_t frames_[2] = {}, splits_[2] = {}, frame_splits_ = 0;
    int last_ = -1;  // the kind of a split whose pass may still go on
};

}  // namespace dsr::hle::nvn

#pragma once

#include <cstddef>
#include <cstdint>
#include <unordered_map>

namespace dsr::hle::nvn {

// Diagnostics for the vertex / index step of a draw (#173: about 3 us a draw on an Adreno 810 phone, 1 on a Thor).

// The geometry cache's counters around one lookup tell how it was answered.
struct GeoCounters {
    uint64_t reused = 0, watched = 0, hashed_ahead = 0, hashed_here = 0, copied = 0, rewritten = 0, streamed = 0;
};
enum class GeoOutcome { SameList, Watched, HashedAhead, HashedHere, Copied, StreamedCopy, StreamedReuse, Other, Count };
constexpr const char* kGeoOutcomeNames[size_t(GeoOutcome::Count)] = {
    "seen this list", "watched, unwritten", "hashed ahead", "hashed here",
    "copied to the cache", "often rewritten, streamed", "often rewritten, streamed before", "other"};

inline GeoOutcome GeoOutcomeOf(const GeoCounters& before, const GeoCounters& after) {
    if (after.rewritten != before.rewritten)
        return after.streamed != before.streamed ? GeoOutcome::StreamedCopy : GeoOutcome::StreamedReuse;
    if (after.copied != before.copied) return GeoOutcome::Copied;
    if (after.watched != before.watched) return GeoOutcome::Watched;
    if (after.hashed_ahead != before.hashed_ahead) return GeoOutcome::HashedAhead;
    if (after.hashed_here != before.hashed_here) return GeoOutcome::HashedHere;
    return after.reused != before.reused ? GeoOutcome::SameList : GeoOutcome::Other;
}

// Geometry that changed twice is streamed in every list from then on. How much of it still changes? Looked at for a
// few ranges, once a list each.
class RewriteWatch {
public:
    static constexpr unsigned kSettled = 8;  // the same this many times in a row: no longer changing
    static constexpr size_t kMaxRanges = 4096;
    uint64_t same_bytes = 0, changed_bytes = 0, settled_bytes = 0;

    void Look(uint64_t range, uint64_t hash, size_t size) {
        if (seen_.size() >= kMaxRanges && !seen_.count(range)) seen_.clear();
        const auto [it, fresh] = seen_.try_emplace(range, Seen{hash, 0});
        if (fresh) return;
        Seen& s = it->second;
        if (s.hash != hash) {
            s = {hash, 0};
            changed_bytes += size;
            return;
        }
        same_bytes += size;
        if (++s.run >= kSettled) settled_bytes += size;
    }
    void ResetStats() { same_bytes = changed_bytes = settled_bytes = 0; }
    size_t ranges() const { return seen_.size(); }

private:
    struct Seen {
        uint64_t hash;
        unsigned run;
    };
    std::unordered_map<uint64_t, Seen> seen_;
};

}  // namespace dsr::hle::nvn

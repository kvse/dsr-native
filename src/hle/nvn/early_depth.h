// The passes of a frame in which a depth image is copied for shaders before the pass starts, so that reading depth
// inside it does not split it (stored, copied, loaded again). Learned from the splits. One per depth image. Only says
// when to copy: whether a copy may be read is decided by the caller, from the depth writes since (depth_gen_).
#pragma once

#include <algorithm>
#include <cstdint>

namespace dsr::hle::nvn {

class EarlyDepthPlaces {
public:
    static constexpr uint32_t kPlaces = 4;
    // Frames without need after which a place is left alone. Each one costs a copy nobody reads, learning the place
    // again costs one split: 240-407 unread copies per 10 s with 120 frames and several places (Thor, #798).
    static constexpr uint32_t kKeepOne = 120, kKeepSeveral = 10;
    static constexpr uint32_t kMissesToRest = 120;  // copies in a row that depth writes made useless
    static constexpr uint32_t kRestFrames = 1800;   // then none for ~30-60 s

    struct Place {
        uint32_t ord = 0;  // which of the image's passes in the frame, from 0
        uint64_t snap = 0, snap_serial = 0;  // the copy's image
        uint64_t frame = 0, off_until = 0;   // last needed; resting until
        uint32_t miss_run = 0, keep = kKeepOne;
        bool armed = false;  // copied before the pass, not read yet
        bool used = false;
    };
    struct State {  // for the split log, about one pass
        bool remembered = false, resting = false, other_pass = false;
    };

    // The place to copy for before pass `ord`, if any.
    Place* Due(uint32_t ord, uint64_t now) {
        Place* p = Find(ord);
        return p && now >= p->off_until && now <= p->frame + p->keep ? p : nullptr;
    }
    void Arm(Place& p) {
        for (Place& o : places_) o.armed = false;
        p.armed = true;
    }
    // A shader reads this depth; `current`: nothing wrote depth since the last copy. True when a copy made before a
    // pass served it.
    bool Read(bool current, uint64_t now) {
        for (Place& p : places_) {
            if (!p.armed) continue;
            p.armed = false;
            if (current) {
                p.miss_run = 0;
                p.frame = now;
                return true;
            }
            if (++p.miss_run >= kMissesToRest) {
                p.off_until = now + kRestFrames;
                p.miss_run = 0;
            }
        }
        return false;
    }
    // Pass `ord` is split for a copy. `several` off: one place for the image, which every split takes over (two passes
    // that both need a copy then keep splitting each other). On: a place for each such pass, except where depth was
    // written before the read (`avoidable` false), as a copy from before the pass is of no use there.
    void Learn(uint32_t ord, uint64_t snap, uint64_t snap_serial, uint64_t now, bool avoidable, bool several) {
        Place* p = &places_[0];
        if (several) {
            if (!avoidable) return;
            p = Find(ord);
            if (!p) {
                p = std::min_element(places_, places_ + kPlaces, [](const Place& a, const Place& b) {
                    return a.frame < b.frame;  // an unused one has 0
                });
                *p = Place{};
            }
        }
        p->used = true;
        p->keep = several ? kKeepSeveral : kKeepOne;
        p->ord = ord;
        p->snap = snap;
        p->snap_serial = snap_serial;
        p->frame = now;
    }
    State Describe(uint32_t ord, uint64_t now) const {
        State s;
        for (const Place& p : places_) {
            if (!p.used || now > p.frame + p.keep) continue;
            s.remembered = true;
            if (p.ord == ord) return {true, now < p.off_until, false};
            s.other_pass = true;
        }
        return s;
    }

private:
    Place* Find(uint32_t ord) {
        for (Place& p : places_)
            if (p.used && p.ord == ord) return &p;
        return nullptr;
    }
    Place places_[kPlaces];
};

}  // namespace dsr::hle::nvn

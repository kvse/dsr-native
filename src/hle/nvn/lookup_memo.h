#pragma once

#include <cstddef>
#include <cstdint>

namespace dsr::hle::nvn {

// What a key was resolved to, until Forget(). One place per key and no probing: another key may take the place (the
// first is then resolved again), and forgetting everything costs nothing.
template <typename V, size_t N>
class LookupMemo {
    static_assert(N >= 2 && (N & (N - 1)) == 0);

public:
    // The pointer is valid until the next Insert.
    const V* Find(uint64_t key) const {
        const Entry& e = entries_[Place(key)];
        return e.stamp == stamp_ && e.key == key ? &e.value : nullptr;
    }
    void Insert(uint64_t key, const V& value) { entries_[Place(key)] = {key, stamp_, value}; }
    void Forget() { ++stamp_; }

private:
    struct Entry {
        uint64_t key = 0, stamp = 0;  // stamp 0: never used
        V value{};
    };
    static size_t Place(uint64_t key) { return size_t((key * 0x9E3779B97F4A7C15ull) >> 32) & (N - 1); }
    Entry entries_[N];
    uint64_t stamp_ = 1;
};

}  // namespace dsr::hle::nvn

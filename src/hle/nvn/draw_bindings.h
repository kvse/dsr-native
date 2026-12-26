#pragma once

#include <cstdint>

namespace dsr::hle::nvn {

// State belongs to one command buffer. Keep vertex handles and byte offsets in
// parallel arrays so every contiguous run can go straight to vkCmdBindVertexBuffers.
template <typename Buffer, typename Offset, typename IndexType>
struct DrawBindings {
    Buffer buffers[16]{};
    Offset offsets[16]{};
    Buffer index{};
    Offset base{};
    IndexType type{};
    uint32_t first{};

    // Draw packets contain at most 16 unique stream bindings in ascending order.
    // Gaps and already-bound streams end a run. Return the number of calls saved.
    template <typename Binding, typename Bind>
    uint32_t Vertices(const Binding* vb, uint32_t count, Bind bind) {
        uint32_t saved = 0;
        for (uint32_t i = 0; i < count;) {
            const uint32_t start = vb[i].binding;
            if (buffers[start] == vb[i].buf && offsets[start] == vb[i].off) {
                ++i;
                continue;
            }
            uint32_t n = 0;
            do {
                buffers[start + n] = vb[i].buf;
                offsets[start + n] = vb[i].off;
                ++n;
                ++i;
            } while (i < count && vb[i].binding == start + n &&
                     (buffers[start + n] != vb[i].buf || offsets[start + n] != vb[i].off));
            bind(start, n, buffers + start, offsets + start);
            saved += n - 1;
        }
        return saved;
    }

    // Keep a common buffer base for suballocated geometry. Move the byte offset
    // into firstIndex only when the entire draw fits in the 32-bit element range.
    // Otherwise use the original binding and firstIndex = 0.
    template <typename Bind>
    bool Indices(Buffer buffer, Offset offset, IndexType format, uint32_t stride, uint32_t count, Bind bind) {
        const Offset element = offset >> (stride == 2 ? 1 : 2);
        const bool relative = (stride == 2 || stride == 4) && !(offset & (stride - 1)) &&
                              element <= UINT32_MAX - count;
        const Offset new_base = relative ? 0 : offset;
        const uint32_t new_first = relative ? uint32_t(element) : 0;
        const bool changed = index != buffer || type != format || base != new_base;
        if (changed) {
            bind(buffer, new_base, format);
            index = buffer;
            type = format;
            base = new_base;
        }
        const bool saved = !changed && first != new_first;
        first = new_first;
        return saved;
    }
};

// The two descriptor sets of a draw (vertex stage, pixel stage) and their dynamic offsets. Nearly every draw has new
// uniform offsets, often for one stage only: with `lean`, the set whose binding did not change is left bound instead of
// being handed to the driver again. Never more calls than binding both.
template <typename Layout, typename Set>
struct SetBindings {
    static constexpr uint32_t kMaxOffsets = 36;
    Layout layout{};
    Set sets[2]{};
    uint32_t offsets[2][kMaxOffsets]{};
    uint32_t count[2]{};
    bool valid = false;

    // `off` holds n0 offsets of set 0, then n1 of set 1. bind(first set, sets, set count, offset count, offsets).
    // Returns how many sets were left out of a call that was made.
    template <typename Bind>
    uint32_t Update(Layout l, const Set* s, const uint32_t* off, uint32_t n0, uint32_t n1, bool lean, Bind bind) {
        const uint32_t n[2] = {n0, n1};
        const uint32_t* o[2] = {off, off + n0};
        const bool all = !valid || l != layout;  // another layout may disturb both
        bool changed[2];
        for (int i = 0; i < 2; i++) {
            changed[i] = all || sets[i] != s[i] || count[i] != n[i];
            for (uint32_t k = 0; !changed[i] && k < n[i]; k++) changed[i] = offsets[i][k] != o[i][k];
        }
        if (!changed[0] && !changed[1]) return 0;
        uint32_t left_out = 0;
        if (!lean || (changed[0] && changed[1])) {
            bind(0u, s, 2u, n0 + n1, off);
        } else {
            const uint32_t i = changed[1] ? 1 : 0;
            bind(i, s + i, 1u, n[i], o[i]);
            left_out = 1;
        }
        layout = l;
        valid = true;
        for (int i = 0; i < 2; i++) {
            sets[i] = s[i];
            count[i] = n[i];
            for (uint32_t k = 0; k < n[i]; k++) offsets[i][k] = o[i][k];
        }
        return left_out;
    }
};

}  // namespace dsr::hle::nvn

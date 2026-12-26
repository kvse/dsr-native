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

}  // namespace dsr::hle::nvn

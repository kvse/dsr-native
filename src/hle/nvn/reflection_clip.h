#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "hle/nvn/water.h"
#define SPV_ENABLE_UTILITY_CODE
#include "hle/nvn/shader/spirv_builder.h"
#undef SPV_ENABLE_UTILITY_CODE

namespace dsr::hle::nvn::water {

inline bool ReflectionProgram(uint64_t hash) {
    return hash == 0xa083e92aa5b4c639ULL || hash == 0x3d9395ce1628a935ULL ||
           hash == 0xb4279ed4401fd029ULL;
}

// Read only the straight-line subset produced by our vertex translator. Follow
// scalar register stores and bitcasts back from gl_Position.x/y/w. Unrelated
// varying calculations need not be understood. No reliance on debug names.
class ClipProgram {
    enum Kind { Unknown, Literal, Input, Uniform, Neg, Add, Sub, Mul, Fma };
    struct Node {
        Kind kind = Unknown;
        uint32_t a = 0, b = 0, c = 0;
    };
    static constexpr unsigned Limit = 128;
    std::vector<Node> ops_;
    std::array<unsigned, 3> roots_{};
    struct Range { double lo, hi; };

public:
    struct Buffer { const uint8_t* data; size_t size; };
    struct Inputs { Buffer c1{}, c3{}; };
    enum Result { Unsupported, Keep, Outside };
    size_t Size() const { return ops_.empty() ? 0 : ops_.size() - 1; }
    std::string UniformOffsets() const {
        std::string offsets;
        for (const auto& op : ops_)
            if (op.kind == Uniform)
                offsets += " c" + std::to_string(op.a) + "+" + std::to_string(op.b);
        return offsets;
    }

    // The first hard failure, or the first unresolved dependency per clip component.
    // Word offsets refer to the exact exported module, including its five-word header.
    bool Compile(const std::vector<uint32_t>& words, std::string* report = nullptr) {
        if (report) report->clear();
        unsigned at = 0, recognized = 0;
        auto fail = [&](const char* reason) {
            if (report) {
                auto& out = *report;
                out += std::string(reason) + " nodes=" + std::to_string(recognized);
                if (at && at < words.size()) {
                    out += " word=" + std::to_string(at) + " opcode=" + std::to_string(words[at] & 65535) +
                           "/" + SpvOpToString(SpvOp(words[at] & 65535)) + " args=";
                    for (unsigned k = 1; k < std::min(9u, words[at] >> 16) && at+k < words.size(); ++k)
                        out += std::to_string(words[at+k]) + ",";
                }
            }
            return false;
        };
        ops_.clear();
        if (words.size() < 5 || words[0] != SpvMagicNumber || words[3] < 2 || words[3] > 65536) return fail("header");
        const unsigned bound = words[3];
        struct Id {
            uint32_t value = 0, location = ~0u, binding = ~0u, storage = ~0u;
            int component = -1;
        };
        std::vector<Id> ids(bound);
        std::vector<Node> nodes(1);
        // Preserve the defining instruction of unknown leaves through register stores,
        // loads and bitcasts. Only use actual result IDs, never decoration operands.
        std::vector<unsigned> definition(report ? bound : 0);
        auto unknown = [&](unsigned id) {
            if (!report || id >= bound || !definition[id]) return 0u;
            nodes.push_back({Unknown, definition[id], id});
            return unsigned(nodes.size() - 1);
        };
        uint32_t position = 0, glsl = 0, output[4]{};
        unsigned labels = 0;
        for (size_t pc = 5; pc < words.size();) {
            at = unsigned(pc);
            const auto* w = words.data() + pc;
            const auto op = SpvOp(w[0] & 65535);
            const unsigned n = w[0] >> 16;
            if (!n || n > words.size() - pc) return fail("instruction length");
            pc += n;
            auto val = [&](unsigned i) -> unsigned {
                if (i >= n || w[i] >= bound) return 0;
                auto& id = ids[w[i]];
                if (report && !id.value) id.value = unknown(w[i]);
                return id.value;
            };
            auto literal = [&](unsigned i) -> unsigned {
                auto x = nodes[val(i)];
                return x.kind == Literal ? x.a : ~0u;
            };
            if (op == SpvOpLabel && ++labels != 1) return fail("extra label");
            if (op == SpvOpBranch || op == SpvOpBranchConditional || op == SpvOpSwitch ||
                op == SpvOpFunctionCall || op == SpvOpCopyMemory || op == SpvOpCopyMemorySized) return fail("control flow or memory copy");
            if (op == SpvOpExtInstImport && n == 6 && !std::memcmp(w+2, "GLSL.std.450", 13)) glsl = w[1];
            if (op == SpvOpDecorate && n == 4 && w[1] < bound) {
                if (w[2] == SpvDecorationBuiltIn && w[3] == SpvBuiltInPosition) position = w[1];
                if (w[2] == SpvDecorationLocation) ids[w[1]].location = w[3];
                if (w[2] == SpvDecorationBinding) ids[w[1]].binding = w[3];
            }
            if (op == SpvOpStore && n >= 3 && w[1] < bound) {
                auto& ptr = ids[w[1]];
                if (ptr.component >= 0) output[ptr.component] = val(2);
                else if (w[1] == position) return fail("whole position store");
                else if (ptr.storage == SpvStorageClassFunction) ptr.value = val(2);
                continue;
            }
            if (n < 3 || w[2] >= bound) continue;
            auto& dst = ids[w[2]];
            if (report) {
                bool result, typed;
                SpvHasResultAndType(op, &result, &typed);
                if (result && typed) definition[w[2]] = at;
            }
            Node node;
            switch (op) {
            case SpvOpConstant:
                if (n == 4) node = {Literal, w[3]};
                break;
            case SpvOpVariable:
                if (n >= 4) dst.storage = w[3];
                if (dst.storage == SpvStorageClassFunction) dst.value = val(4);
                break;
            case SpvOpAccessChain:
                if (n < 5 || w[3] >= bound) return fail("access chain");
                if (w[3] == position) {
                    if (n != 5 || literal(4) >= 4) return fail("position index");
                    dst.component = int(literal(4));
                } else if (ids[w[3]].storage == SpvStorageClassInput && ids[w[3]].location == 0 &&
                           n == 5 && literal(4) < 4) {
                    node = {Input, literal(4)};
                } else if (ids[w[3]].storage == SpvStorageClassUniform && n == 7 &&
                           literal(4) == 0 && literal(5) < 4096 && literal(6) < 4) {
                    const auto binding = ids[w[3]].binding;
                    if (binding == 1 || binding == 3)
                        node = {Uniform, binding, literal(5)*16 + literal(6)*4};
                }
                break;
            case SpvOpBitcast: case SpvOpLoad: case SpvOpCopyObject: dst.value = val(3); break;
            case SpvOpFNegate: node = {Neg, val(3)}; break;
            case SpvOpFAdd: node = {Add, val(3), val(4)}; break;
            case SpvOpFSub: node = {Sub, val(3), val(4)}; break;
            case SpvOpFMul: node = {Mul, val(3), val(4)}; break;
            case SpvOpExtInst:
                if (n == 8 && glsl && w[3] == glsl && w[4] == spv::Builder::kFma)
                    node = {Fma, val(5), val(6), val(7)};
                break;
            default: break;
            }
            if (node.kind != Unknown) {
                dst.value = unsigned(nodes.size());
                nodes.push_back(node);
                ++recognized;
            }
        }
        at = 0;
        if (report) *report = "position=" + std::to_string(position) + " labels=" + std::to_string(labels) + " ";
        if (!position || labels != 1) return fail(!position ? "missing position" : "missing label");
        // Compact only the live operations. Index zero denotes an unknown input.
        std::vector<uint32_t> index(nodes.size());
        std::vector<Node> live(1);
        const char* reason = nullptr;
        auto emit = [&](auto& self, unsigned i, unsigned depth) -> unsigned {
            if (!i || depth >= Limit) {
                reason = !i ? "missing value" : "expression depth limit";
                return 0;
            }
            if (index[i]) return index[i];
            Node x = nodes[i];
            if (x.kind == Unknown) {
                at = x.a;
                reason = "unresolved dependency";
                if (report && (words[at] & 65535) == SpvOpAccessChain) {
                    const auto& base = ids[words[at+3]];
                    *report += "storage=" + std::to_string(base.storage) + " binding=" + std::to_string(base.binding)
                             + " location=" + std::to_string(base.location) + " ";
                }
                return 0;
            }
            if (x.kind >= Neg && !(x.a = self(self, x.a, depth+1))) return 0;
            if (x.kind >= Add && !(x.b = self(self, x.b, depth+1))) return 0;
            if (x.kind == Fma && !(x.c = self(self, x.c, depth+1))) return 0;
            if (live.size() >= Limit) { reason = "live node limit"; return 0; }
            live.push_back(x);
            return index[i] = unsigned(live.size() - 1);
        };
        for (unsigned j = 0; j < 3; ++j) {
            roots_[j] = emit(emit, output[j == 2 ? 3 : j], 0);
            if (!roots_[j]) {
                if (!report) return false;
                *report += std::string(" ") + "XYW"[j] + ":";
                fail(reason);
                at = 0;
            }
        }
        if (!roots_[0] || !roots_[1] || !roots_[2]) return false;
        ops_.swap(live);
        return true;
    }

    // Interval evaluation over the entire vertex range. Correlated components
    // can make the interval wider, which only retains more draws. Inflate every
    // arithmetic result for float rounding and possible denormal flushing.
    Result Test(const Bounds& box, const Inputs& buffers, uint64_t& fingerprint) const {
        if (ops_.empty() || !box.valid) return Unsupported;
        Range values[Limit];
        fingerprint = 1469598103934665603ull;
        for (size_t i = 1; i < ops_.size(); ++i) {
            const auto& x = ops_[i];
            Range r;
            if (x.kind == Input) {
                r = x.a == 3 ? Range{1,1} : Range{box.lo[x.a], box.hi[x.a]};
            } else if (x.kind == Literal || x.kind == Uniform) {
                uint32_t bits = x.a;
                if (x.kind == Uniform) {
                    const Buffer& buf = x.a == 1 ? buffers.c1 : buffers.c3;
                    if (!buf.data || buf.size < x.b + 4) return Unsupported;
                    std::memcpy(&bits, buf.data + x.b, 4);
                    fingerprint = (fingerprint ^ bits) * 1099511628211ull;
                }
                float f;
                std::memcpy(&f, &bits, 4);
                r = {f, f};
            } else {
                const auto a = values[x.a];
                if (x.kind == Neg) r = {-a.hi, -a.lo};
                else {
                    const auto b = values[x.b];
                    if (x.kind == Add) r = {a.lo+b.lo, a.hi+b.hi};
                    else if (x.kind == Sub) r = {a.lo-b.hi, a.hi-b.lo};
                    else {
                        const auto p = std::minmax({a.lo*b.lo, a.lo*b.hi, a.hi*b.lo, a.hi*b.hi});
                        r = {p.first, p.second};
                        if (x.kind == Fma) {
                            r.lo += values[x.c].lo;
                            r.hi += values[x.c].hi;
                        }
                    }
                }
            }
            const double magnitude = std::max(std::abs(r.lo), std::abs(r.hi));
            if (!std::isfinite(r.lo) || !std::isfinite(r.hi) || magnitude > 1e15) return Unsupported;
            const double pad = magnitude * 1e-6 + 1e-36;
            values[i] = {r.lo-pad, r.hi+pad};
        }
        const double limit = 1.1 * std::max(0.0, values[roots_[2]].hi) + 0.1;
        for (unsigned j : {0u, 1u}) {
            const auto a = values[roots_[j]];
            if (a.lo > limit || a.hi < -limit) return Outside;
        }
        return Keep;
    }
};

}  // namespace dsr::hle::nvn::water

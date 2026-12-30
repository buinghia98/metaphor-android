// SPDX-License-Identifier: GPL-2.0-or-later
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include "shader_recompiler/frontend/decode.h"
#include "video_core/renderer_vulkan/vk_vs_position.h"

namespace BbVsPosition {
namespace {

using Shader::Gcn::GcnInst;
using Shader::Gcn::InstCategory;
using Shader::Gcn::InstOperand;
using Shader::Gcn::Opcode;
using Shader::Gcn::OperandField;
using u32 = uint32_t;

constexpr u32 MaxWords = 2048; ///< no position export within this: given up

/// A vector register: k . (p, 1) with p the attribute `of` (-1: a constant, k[3]); or unknown.
struct Value {
    bool known = false;
    int of = -1;
    std::array<float, 4> k{};

    static Value Constant(float c) {
        return {true, -1, {0, 0, 0, c}};
    }
    bool Plain() const {
        return known && of < 0;
    }
};

Value Add(const Value& a, const Value& b, float sign = 1.0f) {
    if (!a.known || !b.known || (a.of >= 0 && b.of >= 0 && a.of != b.of)) return {};
    Value out{true, a.of >= 0 ? a.of : b.of, {}};
    for (int i = 0; i < 4; ++i) out.k[i] = a.k[i] + sign * b.k[i];
    return out;
}
Value Multiply(const Value& a, const Value& b) {
    if (!a.known || !b.known || (a.of >= 0 && b.of >= 0)) return {}; // not affine
    const Value& form = a.of >= 0 ? a : b;
    const float scale = (a.of >= 0 ? b : a).k[3];
    Value out = form;
    for (float& k : out.k) k *= scale;
    return out;
}

struct Machine {
    /// bbport: cleared for every proof (a draw each); 96 covers every program of the game (all 6922 give
    /// the same answer as with 256), and a higher register is unknown: not proven, never wrong.
    std::array<Value, 96> v{};
    std::array<u32, 128> s{};
    std::array<bool, 128> s_known{};

    bool Scalar(u32 code, u32& out) const {
        if (code >= s.size() || !s_known[code]) return false;
        out = s[code];
        return true;
    }
    Value Source(const InstOperand& operand) const {
        Value out;
        u32 bits = 0;
        switch (operand.field) {
        case OperandField::VectorGPR:
            if (operand.code < v.size()) out = v[operand.code];
            break;
        case OperandField::ScalarGPR:
        case OperandField::VccLo:
        case OperandField::VccHi:
            if (Scalar(operand.field == OperandField::ScalarGPR ? operand.code
                                                                : u32(operand.field),
                       bits)) {
                out = Value::Constant(std::bit_cast<float>(bits));
            }
            break;
        case OperandField::ConstZero: out = Value::Constant(0.0f); break;
        case OperandField::LiteralConst:
            out = Value::Constant(std::bit_cast<float>(operand.code));
            break;
        case OperandField::ConstFloatPos_0_5: out = Value::Constant(0.5f); break;
        case OperandField::ConstFloatNeg_0_5: out = Value::Constant(-0.5f); break;
        case OperandField::ConstFloatPos_1_0: out = Value::Constant(1.0f); break;
        case OperandField::ConstFloatNeg_1_0: out = Value::Constant(-1.0f); break;
        case OperandField::ConstFloatPos_2_0: out = Value::Constant(2.0f); break;
        case OperandField::ConstFloatNeg_2_0: out = Value::Constant(-2.0f); break;
        case OperandField::ConstFloatPos_4_0: out = Value::Constant(4.0f); break;
        case OperandField::ConstFloatNeg_4_0: out = Value::Constant(-4.0f); break;
        default: break; // integer constants and the rest: not used as floats here
        }
        if (operand.input_modifier.abs && out.known) {
            if (out.of >= 0) return {};
            out.k[3] = std::fabs(out.k[3]);
        }
        if (operand.input_modifier.neg && out.known) {
            for (float& k : out.k) k = -k;
        }
        return out;
    }
    /// What an instruction not followed writes is unknown: one register, two for 64-bit results.
    void Forget(const InstOperand& dst) {
        const u32 width = dst.type == Shader::Gcn::ScalarType::Uint64 ||
                                  dst.type == Shader::Gcn::ScalarType::Sint64 ||
                                  dst.type == Shader::Gcn::ScalarType::Float64
                              ? 2
                              : 1;
        for (u32 i = 0; i < width; ++i) {
            const u32 at = dst.code + i;
            if (dst.field == OperandField::VectorGPR && at < v.size()) v[at] = {};
            if (dst.field == OperandField::ScalarGPR && at < s.size()) s_known[at] = false;
        }
    }
};

/// The signatures of the outline programs: with a per-vertex width (ac447fff, 0d9fb064) and
/// without (7d7a4c2c).
constexpr uint64_t HullScaled = 0xafd5efad0c6a475cull, HullPlain = 0x174ca2ceb14bdcdaull;

/// smoothstep's complement times its argument's largest value over every x >= 0: x grows and
/// 1 - S falls, so on [a, b] the product is at most b * (1 - S(a)).
float Widest(float start) {
    const float end = start + 300.0f;
    if (!(end > 0.0f)) return 0.0f;
    constexpr int Steps = 256;
    float most = 0.0f;
    for (int i = 0; i < Steps; ++i) {
        const float low = end * i / Steps, high = end * (i + 1) / Steps;
        const float t = std::fmin(std::fmax((low - start) / 300.0f, 0.0f), 1.0f);
        most = std::fmax(most, high * (1.0f - t * t * (3.0f - 2.0f * t)));
    }
    return most;
}

const char* Hull(bool scaled, std::span<const u32> user, std::span<const Attribute> attributes,
                 Read read, void* context, Result& out) {
    if (user.size() < 14) return "hull: user data";
    int position = -1;
    bool factor_in_unit = !scaled;
    for (u32 i = 0; i < attributes.size(); ++i) {
        const Attribute& a = attributes[i];
        if (a.vgpr == 4 && a.count >= 3) position = int(i);
        if (a.vgpr <= 16 && 16 < a.vgpr + a.count) factor_in_unit |= a.unit;
    }
    if (position < 0) return "hull: no position at v4";
    if (!factor_in_unit) return "hull: width factor not normalized";
    const auto base = [](u32 low, u32 high) { return uint64_t(high & 0xFFF) << 32 | low; };
    // s4: the transform constants; s8: the view's; the table at s12: the outline's parameters.
    std::array<u32, 32> transform{};
    std::array<u32, 16> view{};
    std::array<u32, 4> eye{}, params{};
    std::array<u32, 2> outline{};
    const uint64_t transforms = base(user[4], user[5]), views = base(user[8], user[9]),
                   table = uint64_t(user[13]) << 32 | user[12];
    if (!read(context, transforms, transform.data(), 16) ||
        !read(context, transforms + 64, transform.data() + 16, 16) ||
        !read(context, views, view.data(), 16) || !read(context, views + 48 * 4, eye.data(), 4) ||
        !read(context, table + 8 * 4, params.data(), 4) ||
        !read(context, base(params[0], params[1]), outline.data(), 2)) {
        return "hull: constants not readable";
    }
    const auto value = [](u32 bits) { return std::bit_cast<float>(bits); };
    const float fov = value(eye[3]), width = value(outline[0]), start = value(outline[1]);
    if (!(fov >= 0.0f) || !std::isfinite(width) || !std::isfinite(start)) {
        return "hull: parameters";
    }
    float w[3][4];
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 4; ++c) w[r][c] = value(transform[4 * r + c]);
    }
    Matrix a{};
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            a[r][c] = value(transform[16 + 4 * r + c]);
            // The two branches must be the same transform but for the push along the normal.
            float b = 0.0f, terms = 0.0f;
            for (int k = 0; k < 4; ++k) {
                const float right = k < 3 ? w[k][c] : c == 3 ? 1.0f : 0.0f;
                const float term = value(view[4 * r + k]) * right;
                b += term;
                terms += std::fabs(term);
            }
            if (!(std::fabs(a[r][c] - b) <= 1e-4f * terms + 1e-5f)) {
                return "hull: the two branches differ";
            }
        }
    }
    // World push d along a unit vector is q = W^-1 n d in the attribute's space.
    const double det = double(w[0][0]) * (double(w[1][1]) * w[2][2] - double(w[1][2]) * w[2][1]) -
                       double(w[0][1]) * (double(w[1][0]) * w[2][2] - double(w[1][2]) * w[2][0]) +
                       double(w[0][2]) * (double(w[1][0]) * w[2][1] - double(w[1][1]) * w[2][0]);
    if (!(std::fabs(det) > 1e-12)) return "hull: flat world matrix";
    // (2 units on top: what the two branches' rounding may differ by.)
    const float push = std::fabs(width) * Widest(start) * 1.001f + 2.0f;
    for (int j = 0; j < 3; ++j) {
        double sum = 0.0;
        for (int i = 0; i < 3; ++i) {
            const int r1 = (i + 1) % 3, r2 = (i + 2) % 3, c1 = (j + 1) % 3, c2 = (j + 2) % 3;
            // (inverse)[j][i] = cofactor of (i, j) over det
            const double cofactor =
                double(w[r1][c1]) * w[r2][c2] - double(w[r1][c2]) * w[r2][c1];
            sum += (cofactor / det) * (cofactor / det);
        }
        out.grow[j] = float(std::sqrt(sum) * push);
        if (!std::isfinite(out.grow[j])) return "hull: flat world matrix";
    }
    out.matrix = a;
    out.attribute = u32(position);
    return nullptr;
}

} // namespace

uint64_t Signature(std::span<const GcnInst> program) {
    uint64_t hash = 0xcbf29ce484222325ull;
    const auto add = [&](uint64_t v) { hash = (hash ^ v) * 0x100000001b3ull; };
    for (const GcnInst& inst : program) {
        add(u64(inst.opcode));
        const bool smrd = inst.category == InstCategory::ScalarMemory;
        if (smrd) add(u64(inst.control.smrd.imm) << 32 | inst.control.smrd.offset);
        for (u32 i = 0; i < inst.dst_count && i < inst.dst.size(); ++i) {
            add(u64(inst.dst[i].field) << 32 | inst.dst[i].code);
            add(u64(inst.dst[i].output_modifier.clamp) << 32 |
                std::bit_cast<u32>(inst.dst[i].output_modifier.multiplier));
        }
        for (u32 i = 0; i < inst.src_count && i < inst.src.size(); ++i) {
            const auto& src = inst.src[i];
            add(u64(src.field) << 32 | src.code);
            add(u64(src.input_modifier.neg) << 1 | u64(src.input_modifier.abs));
        }
        if (inst.category == InstCategory::Export) add(inst.control.exp.target);
    }
    return hash;
}

std::vector<GcnInst> Decode(const u32* code) {
    std::vector<GcnInst> out;
    Shader::Gcn::GcnCodeSlice slice(code, code + MaxWords);
    Shader::Gcn::GcnDecodeContext decoder;
    GcnInst inst;
    for (u32 words = 0; words + 4 < MaxWords;) {
        if (!decoder.tryDecodeInstruction(slice, inst)) break;
        words += inst.length / 4;
        out.push_back(inst);
        constexpr u32 Position0 = 12;
        if (inst.category == InstCategory::Export && inst.control.exp.target == Position0) {
            return out;
        }
        if (inst.opcode == Opcode::S_ENDPGM) break;
    }
    return {};
}

const char* PositionMatrix(std::span<const GcnInst> program, std::span<const u32> user,
                           std::span<const Attribute> attributes, Read read, void* context,
                           Result& out) {
    static const bool hulls = [] {
        const char* env = std::getenv("BB_VS_HULL"); // bbport: 0 turns the hand proofs off
        return !(env && env[0] == '0');
    }();
    if (hulls && program.size() > 60 && program.size() < 120) {
        const uint64_t signature = Signature(program);
        if (signature == HullScaled || signature == HullPlain) {
            return Hull(signature == HullScaled, user, attributes, read, context, out);
        }
    }
    out.grow = {};
    Machine m;
    for (size_t i = 0; i < user.size() && i < 16; ++i) {
        m.s[i] = user[i];
        m.s_known[i] = true;
    }
    bool fetched = false;
    if (program.empty()) return "not decoded";
    for (const GcnInst& inst : program) {
        const Opcode op = inst.opcode;
        if (op == Opcode::S_SWAPPC_B64) {
            if (fetched) return "a second call";
            fetched = true; // the fetch shader: the attributes arrive
            for (u32 i = 0; i < attributes.size(); ++i) {
                for (u32 c = 0; c < 4 && attributes[i].vgpr + c < m.v.size(); ++c) {
                    Value value;
                    if (c < attributes[i].count && c < 3) {
                        value = {true, int(i), {}};
                        value.k[c] = 1.0f;
                    }
                    if (c < attributes[i].count) m.v[attributes[i].vgpr + c] = value;
                }
            }
            continue;
        }
        if (inst.category == InstCategory::Export) {
            constexpr u32 Position0 = 12;
            if (inst.control.exp.target != Position0) continue;
            if (inst.control.exp.en != 0xF || inst.control.exp.compr) return "partial position";
            int of = -1;
            for (u32 c = 0; c < 4; ++c) {
                const Value value = m.Source(inst.src[c]);
                if (!value.known) return "position not affine";
                if (value.of >= 0) {
                    if (of >= 0 && value.of != of) return "two attributes";
                    of = value.of;
                }
                for (const float k : value.k) {
                    if (!std::isfinite(k)) return "constants not finite";
                }
                out.matrix[c] = value.k;
            }
            if (of < 0) return "position from constants";
            out.attribute = u32(of);
            return nullptr;
        }
        switch (op) {
        case Opcode::S_WAITCNT:
        case Opcode::S_NOP:
            continue;
        case Opcode::S_ENDPGM:
            return "no position export";
        case Opcode::S_MOV_B32: {
            u32 value = 0;
            const auto& src = inst.src[0];
            const bool known = src.field == OperandField::LiteralConst
                                   ? (value = src.code, true)
                                   : src.field == OperandField::ScalarGPR && m.Scalar(src.code, value);
            const auto& dst = inst.dst[0];
            if (dst.field == OperandField::ExecLo || dst.field == OperandField::ExecHi) {
                return "execution mask";
            }
            if (dst.field == OperandField::ScalarGPR && dst.code < m.s.size()) {
                m.s[dst.code] = value;
                m.s_known[dst.code] = known;
            }
            continue;
        }
        case Opcode::S_LOAD_DWORD:
        case Opcode::S_LOAD_DWORDX2:
        case Opcode::S_LOAD_DWORDX4:
        case Opcode::S_LOAD_DWORDX8:
        case Opcode::S_LOAD_DWORDX16:
        case Opcode::S_BUFFER_LOAD_DWORD:
        case Opcode::S_BUFFER_LOAD_DWORDX2:
        case Opcode::S_BUFFER_LOAD_DWORDX4:
        case Opcode::S_BUFFER_LOAD_DWORDX8:
        case Opcode::S_BUFFER_LOAD_DWORDX16: {
            const bool buffer = op >= Opcode::S_BUFFER_LOAD_DWORD &&
                                op <= Opcode::S_BUFFER_LOAD_DWORDX16;
            const u32 width = op == Opcode::S_LOAD_DWORD || op == Opcode::S_BUFFER_LOAD_DWORD ? 1
                              : op == Opcode::S_LOAD_DWORDX2 || op == Opcode::S_BUFFER_LOAD_DWORDX2 ? 2
                              : op == Opcode::S_LOAD_DWORDX4 || op == Opcode::S_BUFFER_LOAD_DWORDX4 ? 4
                              : op == Opcode::S_LOAD_DWORDX8 || op == Opcode::S_BUFFER_LOAD_DWORDX8 ? 8
                                                                                                    : 16;
            const u32 base = inst.src[0].code * 2;
            u32 low = 0, high = 0, offset = 0, bytes = 0;
            bool known = m.Scalar(base, low) && m.Scalar(base + 1, high);
            const auto& smrd = inst.control.smrd;
            if (smrd.imm) {
                offset = smrd.offset;
            } else if (smrd.offset == 255) { // a literal
                offset = inst.src[1].code;
            } else {
                known &= m.Scalar(smrd.offset, bytes);
                offset = bytes / 4;
            }
            const u64 address = (u64(high & 0xFFF) << 32 | low) + u64(offset) * 4;
            // (A V#'s word 1 holds the stride above the address.)
            const u64 full = buffer ? address : (u64(high) << 32 | low) + u64(offset) * 4;
            std::array<u32, 16> data{};
            known = known && read(context, full, data.data(), width);
            const auto& dst = inst.dst[0];
            for (u32 i = 0; i < width && dst.code + i < m.s.size(); ++i) {
                m.s[dst.code + i] = data[i];
                m.s_known[dst.code + i] = known;
            }
            continue;
        }
        default:
            break;
        }
        if (inst.category == InstCategory::VectorALU) {
            if (inst.IsCmpx()) return "execution mask";
            if (op == Opcode::V_MOVRELD_B32 || op == Opcode::V_MOVRELS_B32 ||
                op == Opcode::V_MOVRELSD_B32) {
                return "indirect move";
            }
            const auto& dst = inst.dst[0];
            Value result;
            switch (op) {
            case Opcode::V_MOV_B32: result = m.Source(inst.src[0]); break;
            case Opcode::V_RCP_F32: {
                const Value of = m.Source(inst.src[0]);
                if (of.Plain() && of.k[3] != 0.0f) result = Value::Constant(1.0f / of.k[3]);
                break;
            }
            case Opcode::V_MUL_F32:
                result = Multiply(m.Source(inst.src[0]), m.Source(inst.src[1]));
                break;
            case Opcode::V_ADD_F32:
                result = Add(m.Source(inst.src[0]), m.Source(inst.src[1]));
                break;
            case Opcode::V_SUB_F32:
                result = Add(m.Source(inst.src[0]), m.Source(inst.src[1]), -1.0f);
                break;
            case Opcode::V_SUBREV_F32:
                result = Add(m.Source(inst.src[1]), m.Source(inst.src[0]), -1.0f);
                break;
            case Opcode::V_MAC_F32:
                if (dst.field == OperandField::VectorGPR && dst.code < m.v.size()) {
                    result = Add(Multiply(m.Source(inst.src[0]), m.Source(inst.src[1])),
                                 m.v[dst.code]);
                }
                break;
            case Opcode::V_MAD_F32:
                result = Add(Multiply(m.Source(inst.src[0]), m.Source(inst.src[1])),
                             m.Source(inst.src[2]));
                break;
            default: break;
            }
            if (result.known && dst.output_modifier.multiplier != 0.0f) {
                for (float& k : result.k) k *= dst.output_modifier.multiplier;
            }
            if (dst.output_modifier.clamp && result.known) result = {};
            m.Forget(dst);
            if (result.known && dst.field == OperandField::VectorGPR && dst.code < m.v.size()) {
                m.v[dst.code] = result;
            }
            if (inst.dst_count > 1) m.Forget(inst.dst[1]);
            continue;
        }
        if (op >= Opcode::S_AND_SAVEEXEC_B64 && op <= Opcode::S_XNOR_SAVEEXEC_B64) {
            return "execution mask";
        }
        if (inst.category == InstCategory::ScalarALU) {
            for (u32 i = 0; i < inst.dst_count && i < inst.dst.size(); ++i) {
                const auto& dst = inst.dst[i];
                if (dst.field == OperandField::ExecLo || dst.field == OperandField::ExecHi) {
                    return "execution mask";
                }
                m.Forget(dst);
            }
            continue;
        }
        return inst.category == InstCategory::VectorMemory ? "vector memory" : "control flow";
    }
    return "no position export";
}

} // namespace BbVsPosition

// The proof of a vertex program's position matrix (vk_vs_position.h) on hand-made programs.
// Build and run: tests/run_vs_position.sh
#include <chrono>
#include <cmath>
#include <bit>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <cstring>
#include <string>
#include <vector>

#include "shader_recompiler/frontend/instruction.h"
#include "video_core/renderer_vulkan/vk_vs_position.h"

void HostLog(const char*, int, const std::string&) {}

static int failed = 0;
#define CHECK(x) ((x) ? 0 : (++failed, std::printf("line %d: %s\n", __LINE__, #x)))

/// Constant k of the buffer is k + 1.
static bool Read(void*, uint64_t address, uint32_t* out, unsigned count) {
    for (unsigned i = 0; i < count; ++i) {
        const float value = float((address - 0x1000) / 4 + i + 1);
        std::memcpy(out + i, &value, 4);
    }
    return true;
}

static const char* Prove(std::vector<uint32_t> words, BbVsPosition::Result& out) {
    words.push_back(0xBF810000); // s_endpgm
    words.resize(2100, 0xBF810000);
    uint32_t user[16]{};
    user[4] = 0x1000; // the V# of the constants
    const BbVsPosition::Attribute attributes[] = {{4, 3}, {8, 2}};
    const auto program = BbVsPosition::Decode(words.data());
    return BbVsPosition::PositionMatrix(program, user, attributes, Read, nullptr, out);
}

// The hand proofs and the reciprocal against the game's own programs, where the preset shader
// file is there (BB_PRESET_GSC; its code is read, never kept): the program's words are run on
// random vertices and constants, and every position has to be where the proof said.
namespace real {
using namespace Shader::Gcn;

struct Memory {
    std::vector<uint32_t> words = std::vector<uint32_t>(4096);
    float& at(size_t i) {
        return reinterpret_cast<float*>(words.data())[i];
    }
};
constexpr uint64_t Base = 0x10000; // the memory's address
static bool ReadMemory(void* context, uint64_t address, uint32_t* out, unsigned count) {
    const auto& memory = *static_cast<Memory*>(context);
    const size_t first = (address - Base) / 4;
    if (address < Base || first + count > memory.words.size()) return false;
    std::memcpy(out, memory.words.data() + first, count * 4);
    return true;
}

/// One vertex through the program up to its position export.
static bool Run(const std::vector<GcnInst>& program, const uint32_t* user, const Memory& memory,
                const std::vector<std::pair<int, float>>& fetched, float position[4]) {
    float v[256]{};
    uint32_t s[128]{};
    std::memcpy(s, user, 16 * 4);
    bool exec = true, vcc = false, saved = true;
    const auto get = [&](const InstOperand& o) {
        float x = 0;
        switch (o.field) {
        case OperandField::VectorGPR: x = v[o.code]; break;
        case OperandField::ScalarGPR: x = std::bit_cast<float>(s[o.code]); break;
        case OperandField::VccLo: x = std::bit_cast<float>(s[106]); break;
        case OperandField::LiteralConst: x = std::bit_cast<float>(o.code); break;
        case OperandField::ConstFloatNeg_2_0: x = -2.0f; break;
        case OperandField::ConstFloatPos_1_0: x = 1.0f; break;
        case OperandField::ConstZero: x = 0.0f; break;
        default: std::printf("operand %d?\n", int(o.field)); ++failed;
        }
        if (o.input_modifier.abs) x = std::fabs(x);
        return o.input_modifier.neg ? -x : x;
    };
    for (const GcnInst& i : program) {
        const auto set = [&](float x) {
            if (i.dst[0].output_modifier.clamp) x = std::fmin(std::fmax(x, 0.0f), 1.0f);
            if (exec) v[i.dst[0].code] = x;
        };
        if (i.category == InstCategory::Export) {
            for (int c = 0; c < 4; ++c) position[c] = get(i.src[c]);
            return true;
        }
        switch (i.opcode) {
        case Opcode::S_WAITCNT:
        case Opcode::V_LOG_F32: // colours, not followed
        case Opcode::S_CBRANCH_EXECZ: break;
        case Opcode::S_SWAPPC_B64:
            for (const auto& [reg, value] : fetched) v[reg] = value;
            break;
        case Opcode::S_MOV_B32:
            s[i.dst[0].field == OperandField::VccLo   ? 106
              : i.dst[0].field == OperandField::VccHi ? 107
                                                      : i.dst[0].code] = i.src[0].code;
            break;
        case Opcode::S_LOAD_DWORDX4:
        case Opcode::S_BUFFER_LOAD_DWORDX2:
        case Opcode::S_BUFFER_LOAD_DWORDX4:
        case Opcode::S_BUFFER_LOAD_DWORDX8:
        case Opcode::S_BUFFER_LOAD_DWORDX16: {
            const unsigned count = i.opcode == Opcode::S_BUFFER_LOAD_DWORDX2    ? 2
                                   : i.opcode == Opcode::S_BUFFER_LOAD_DWORDX8  ? 8
                                   : i.opcode == Opcode::S_BUFFER_LOAD_DWORDX16 ? 16
                                                                                : 4;
            const uint32_t at = i.src[0].code * 2;
            const uint64_t address =
                (uint64_t(s[at + 1] & 0xFFF) << 32 | s[at]) + i.control.smrd.offset * 4ull;
            uint32_t data[16];
            if (!ReadMemory(const_cast<Memory*>(&memory), address, data, count)) return false;
            std::memcpy(s + i.dst[0].code, data, count * 4);
            break;
        }
        case Opcode::V_MOV_B32: set(get(i.src[0])); break;
        case Opcode::V_MUL_F32: set(get(i.src[0]) * get(i.src[1])); break;
        case Opcode::V_MAC_F32: set(get(i.src[0]) * get(i.src[1]) + v[i.dst[0].code]); break;
        case Opcode::V_MAD_F32: set(get(i.src[0]) * get(i.src[1]) + get(i.src[2])); break;
        case Opcode::V_MADAK_F32: set(get(i.src[0]) * get(i.src[1]) + get(i.src[2])); break;
        case Opcode::V_SUBREV_F32: set(get(i.src[1]) - get(i.src[0])); break;
        case Opcode::V_SQRT_F32: set(std::sqrt(get(i.src[0]))); break;
        case Opcode::V_RSQ_F32: set(1.0f / std::sqrt(get(i.src[0]))); break;
        case Opcode::V_RCP_F32: set(1.0f / get(i.src[0])); break;
        case Opcode::V_CMP_LT_F32: vcc = exec && get(i.src[0]) < get(i.src[1]); break;
        case Opcode::S_AND_SAVEEXEC_B64:
            saved = exec;
            exec = exec && vcc;
            vcc = saved; // (the program keeps the old mask in vcc)
            break;
        case Opcode::S_ANDN2_B64: exec = vcc && !exec; break;
        case Opcode::S_MOV_B64: exec = vcc; break;
        default:
            std::printf("opcode %d not run\n", int(i.opcode));
            ++failed;
            return false;
        }
    }
    return false;
}

static void Outlines(const char* path) {
    FILE* file = std::fopen(path, "rb");
    if (!file) {
        std::printf("real programs: %s not readable\n", path);
        ++failed;
        return;
    }
    const auto load = [&](long at) {
        std::vector<uint32_t> words(2100, 0xBF810000);
        std::fseek(file, at, SEEK_SET);
        CHECK(std::fread(words.data(), 4, 200, file) == 200);
        return BbVsPosition::Decode(words.data());
    };
    std::mt19937 random{5};
    std::uniform_real_distribution<float> unit{-1, 1}, positive{0, 1};
    // ac447fff and 7d7a4c2c, where the preset file has them.
    for (const auto [at, scaled] : {std::pair{0x2b3e0L, true}, {0x91a8L, false}}) {
        const auto program = load(at);
        int proven = 0, pushed = 0;
        double closest = 0;
        for (int trial = 0; trial < 400; ++trial) {
            Memory m;
            // Where things lie: transform constants, view constants, table, outline.
            uint32_t user[16]{};
            const size_t transform = 0, view = 256, table = 512, outline = 600;
            const auto pointer = [&](int reg, size_t word) {
                user[reg] = uint32_t(Base + word * 4);
                user[reg + 1] = 0;
            };
            pointer(4, transform);
            pointer(8, view);
            pointer(12, table);
            m.words[table + 8] = uint32_t(Base + outline * 4);
            m.words[table + 9] = 0;
            float w[3][4], vp[4][4];
            for (auto& row : w) {
                for (int c = 0; c < 4; ++c) row[c] = c < 3 ? unit(random) * 3 : unit(random) * 2000;
            }
            for (auto& row : vp) {
                for (int c = 0; c < 4; ++c) row[c] = unit(random) * (c < 3 ? 1.0f : 100.0f);
            }
            for (int r = 0; r < 3; ++r) {
                for (int c = 0; c < 4; ++c) m.at(transform + 4 * r + c) = w[r][c];
            }
            for (int r = 0; r < 4; ++r) {
                for (int c = 0; c < 4; ++c) {
                    m.at(view + 4 * r + c) = vp[r][c];
                    float sum = c == 3 ? vp[r][3] : 0.0f;
                    for (int k = 0; k < 3; ++k) sum += vp[r][k] * w[k][c];
                    m.at(transform + 16 + 4 * r + c) = sum;
                }
            }
            for (int c = 0; c < 3; ++c) m.at(view + 48 + c) = unit(random) * 2000; // the eye
            m.at(view + 51) = positive(random) * 2;                                // field of view
            const float width = positive(random) * (trial % 3 ? 0.01f : 0.5f);
            m.at(outline) = width;
            m.at(outline + 1) = unit(random) * 4000;
            const BbVsPosition::Attribute attributes[] = {{4, 3}, {12, 3}, {16, 4, true}};
            BbVsPosition::Result result;
            const char* why = BbVsPosition::PositionMatrix(program, user, attributes, ReadMemory,
                                                           &m, result);
            if (why) {
                CHECK(std::string{why} == "hull: flat world matrix");
                continue;
            }
            ++proven;
            for (int vertex = 0; vertex < 200; ++vertex) {
                std::vector<std::pair<int, float>> fetched;
                float p[3];
                for (int c = 0; c < 3; ++c) fetched.push_back({4 + c, p[c] = unit(random) * 500});
                for (int c = 0; c < 3; ++c) fetched.push_back({12 + c, unit(random)});
                fetched.push_back({16, vertex & 1 ? 1.0f : positive(random)});
                float clip[4];
                CHECK(Run(program, user, m, fetched, clip));
                // The object-space push that makes clip = matrix * (p + q): from x, y, w.
                double l[3][3], rhs[3];
                const int rows[3] = {0, 1, 3};
                for (int i = 0; i < 3; ++i) {
                    const auto& row = result.matrix[rows[i]];
                    rhs[i] = clip[rows[i]] - row[3];
                    for (int c = 0; c < 3; ++c) {
                        l[i][c] = row[c];
                        rhs[i] -= double(row[c]) * p[c];
                    }
                }
                for (int i = 0; i < 3; ++i) { // Gauss
                    int best = i;
                    for (int k = i + 1; k < 3; ++k) {
                        if (std::fabs(l[k][i]) > std::fabs(l[best][i])) best = k;
                    }
                    std::swap(l[i], l[best]);
                    std::swap(rhs[i], rhs[best]);
                    for (int k = i + 1; k < 3; ++k) {
                        const double by = l[k][i] / l[i][i];
                        for (int c = i; c < 3; ++c) l[k][c] -= by * l[i][c];
                        rhs[k] -= by * rhs[i];
                    }
                }
                double q[3];
                for (int i = 2; i >= 0; --i) {
                    q[i] = rhs[i];
                    for (int c = i + 1; c < 3; ++c) q[i] -= l[i][c] * q[c];
                    q[i] /= l[i][i];
                }
                for (int c = 0; c < 3; ++c) {
                    // (Single precision: the programs' own rounding of clip coordinates.)
                    CHECK(std::fabs(q[c]) <= result.grow[c] * 1.02 + 0.5);
                    closest = std::max(closest, std::fabs(q[c]) / result.grow[c]);
                    pushed += std::fabs(q[c]) > 1.0;
                }
            }
        }
        std::printf("real outline program at %#lx: proven %d of 400 sets of constants, %d pushed "
                    "components, largest %.0f%% of the bound\n",
                    at, proven, pushed, 100 * closest);
        CHECK(proven > 300 && pushed > 1000);
        // Without the normalized factor, or with branches that differ, no proof.
        uint32_t user[16]{};
        Memory empty;
        const BbVsPosition::Attribute plain[] = {{4, 3}, {16, 4}};
        BbVsPosition::Result result;
        CHECK(BbVsPosition::PositionMatrix(program, user, plain, ReadMemory, &empty, result) !=
              nullptr);
        (void)scaled;
    }
    // 6d18d3e3: positions in pixels, divided by the screen's size.
    const auto screen = load(0x9d1f64L);
    Memory m;
    uint32_t user[16]{};
    user[4] = uint32_t(Base);
    m.at(4) = 1, m.at(5) = 0, m.at(6) = 1920, m.at(7) = 1080; // s0..s3
    const BbVsPosition::Attribute attributes[] = {{4, 3}, {8, 1}, {9, 3}};
    BbVsPosition::Result result;
    const char* why =
        BbVsPosition::PositionMatrix(screen, user, attributes, ReadMemory, &m, result);
    CHECK(why == nullptr);
    if (why) std::printf("6d18d3e3: %s\n", why);
    if (!why) {
        for (int vertex = 0; vertex < 200; ++vertex) {
            std::vector<std::pair<int, float>> fetched;
            float p[3];
            for (int c = 0; c < 3; ++c) fetched.push_back({4 + c, p[c] = unit(random) * 2000});
            float clip[4];
            CHECK(Run(screen, user, m, fetched, clip));
            for (int r = 0; r < 4; ++r) {
                const auto& row = result.matrix[r];
                const float said = row[0] * p[0] + row[1] * p[1] + row[2] * p[2] + row[3];
                CHECK(std::fabs(said - clip[r]) <= 1e-4f * (1 + std::fabs(clip[r])));
            }
        }
    }
    std::fclose(file);
}
} // namespace real

int main() {
    const uint32_t fetch = 0xBE802100, load = 0xC3060500; // s_swappc; s_buffer_load x16 s12
    const uint32_t exp0 = 0xF80008CF, sources = 0x03020100; // exp pos0 v0 v1 v2 v3 done
    std::vector<uint32_t> good{fetch, load};
    for (uint32_t row = 0; row < 3; ++row) {
        const uint32_t s = 12 + 4 * row, v = row << 17;
        good.push_back(0x7E000200u | v | (s + 3));          // v_mov_b32 vR, s[s+3]
        for (uint32_t c = 0; c < 3; ++c) {
            good.push_back(0x3E000000u | v | (4 + c) << 9 | (s + c)); // v_mac vR, s[s+c], v[4+c]
        }
    }
    good.push_back(0x7E0602F2); // v_mov_b32 v3, 1.0
    good.push_back(exp0);
    good.push_back(sources);
    BbVsPosition::Result result;
    const char* why = Prove(good, result);
    CHECK(why == nullptr);
    if (!why) {
        CHECK(result.attribute == 0);
        for (int row = 0; row < 3; ++row) {
            for (int c = 0; c < 4; ++c) CHECK(result.matrix[row][c] == float(4 * row + c + 1));
        }
        CHECK(result.matrix[3][0] == 0 && result.matrix[3][3] == 1);
    }
    auto square = good;
    square.insert(square.end() - 2, 0x10000904); // v_mul_f32 v0, v4, v4
    CHECK(Prove(square, result) != nullptr);
    auto masked = good;
    masked.insert(masked.begin() + 2, 0xBEEA246A); // s_and_saveexec_b64
    CHECK(Prove(masked, result) && std::string{Prove(masked, result)} == "execution mask");
    auto mixed = good;
    mixed.insert(mixed.end() - 2, 0x06001100); // v_add_f32 v0, v0, v8 (another attribute)
    CHECK(Prove(mixed, result) != nullptr);
    // What the proof costs for a draw (the program decoded once).
    {
        auto words = good;
        words.push_back(0xBF810000);
        words.resize(2100, 0xBF810000);
        uint32_t user[16]{};
        user[4] = 0x1000;
        const BbVsPosition::Attribute attributes[] = {{4, 3}};
        const auto program = BbVsPosition::Decode(words.data());
        const auto start = std::chrono::steady_clock::now();
        float sum = 0;
        for (int i = 0; i < 100000; ++i) {
            user[0] = uint32_t(i);
            if (!BbVsPosition::PositionMatrix(program, user, attributes, Read, nullptr, result)) {
                sum += result.matrix[0][0];
            }
        }
        const double us = std::chrono::duration<double, std::micro>(
                              std::chrono::steady_clock::now() - start)
                              .count() /
                          100000;
        std::printf("proof: %.2f us a draw (%zu instructions, sum %g)\n", us, program.size(), sum);
    }
    if (const char* path = std::getenv("BB_PRESET_GSC")) {
        real::Outlines(path);
    } else {
        std::printf("real programs: skipped (BB_PRESET_GSC not set)\n");
    }
    std::printf("vs position: %s\n", failed ? "FAILED" : "ok");
    return failed != 0;
}

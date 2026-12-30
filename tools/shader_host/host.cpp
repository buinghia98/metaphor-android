// SPDX-License-Identifier: GPL-2.0-or-later
// Runs every GCN program found in the given files through gpu/shadps4/shader_recompiler (decoder,
// IR passes, SPIR-V output) and SPIRV-Tools' validator, on the build machine.
//   shader-host [options] <file>...
//     --jobs N      worker processes (3)
//     --sample N    every N-th program only
//     --only I      one program by its number, in this process (for a debugger)
//     --out DIR     report (results.tsv) and SPIR-V of failures and, with --spv, of all
//     --subgroup N  the profile's subgroup size (64)
//     --list        only list the programs
// A program is found by its OrbShdr trailer (the start is the s_mov_b32 vcc_hi that points at it)
// and described by the Gnmx "Shdr" header before it: stage registers, input usage slots and
// semantics. What a draw would give (descriptors, the fetch shader, render target formats) is made
// up here from the program's own use of its registers; those parts are guesses, marked below.
#include <algorithm>
#include <array>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>
#include <fcntl.h>
#include <poll.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <spirv-tools/libspirv.h>

#include "shader_recompiler/backend/spirv/emit_spirv.h"
#include "shader_recompiler/frontend/decode.h"
#include "shader_recompiler/info.h"
#include "shader_recompiler/profile.h"
#include "shader_recompiler/recompiler.h"
#include "shader_recompiler/runtime_info.h"
#include "video_core/amdgpu/regs_depth.h"
#include "video_core/amdgpu/regs_primitive.h"
#include "video_core/amdgpu/regs_shader.h"
#include "video_core/amdgpu/resource.h"

namespace {

int report_fd = 2;
std::string first_error;

struct Program {
    int file;
    size_t code, info; // offsets of the first instruction and of OrbShdr
    size_t header;     // offset of "Shdr", 0 if none
    u32 type;          // OrbShdr: 0 pixel, 1 vertex, 4 compute
    u32 length;
    u64 hash;
};

std::vector<std::vector<u8>> files;

u32 Word(const std::vector<u8>& d, size_t at) {
    u32 v = 0;
    if (at + 4 <= d.size()) {
        std::memcpy(&v, d.data() + at, 4);
    }
    return v;
}

void FindPrograms(int file, std::vector<Program>& out) {
    const auto& d = files[file];
    const u8 sig[7] = {'O', 'r', 'b', 'S', 'h', 'd', 'r'};
    for (auto it = d.begin();;) {
        it = std::search(it, d.end(), sig, sig + 7);
        if (it == d.end()) {
            return;
        }
        const size_t at = it - d.begin();
        it += 7;
        AmdGpu::BinaryInfo bi;
        if (at + sizeof(bi) > d.size()) {
            continue;
        }
        std::memcpy(&bi, d.data() + at, sizeof(bi));
        const size_t low = at > 0x40000 ? at - 0x40000 : 0;
        for (size_t j = at >= 8 ? at - 8 : 0; j > low; --j) {
            if (Word(d, j) == 0xBEEB03FF && j + (u64(Word(d, j + 4)) + 1) * 8 == at) {
                size_t header = 0;
                for (size_t h = j - 4; h > 0 && h + 0x800 > j; --h) {
                    if (!std::memcmp(&d[h], "Shdr", 4) && d[h + 4] == 7 && d[h + 5] == 0) {
                        header = h;
                        break;
                    }
                }
                out.push_back({file, j, at, header, bi.type, bi.length, bi.shader_hash});
                break;
            }
        }
    }
}

std::string_view OpName(Shader::Gcn::Opcode op) {
    static const std::map<Shader::Gcn::Opcode, std::string_view> names = {
#include "gcn_names.inc"
    };
    const auto it = names.find(op);
    return it == names.end() ? std::string_view{"?"} : it->second;
}

// --- What the program reads through its registers ------------------------------------------------

enum class Kind { None, Buffer, ConstBuffer, Image, Image4, Storage, Depth, Sampler };

struct Use {
    Kind kind = Kind::None;
    bool array = false;
    bool atomic = false;
};

struct Memory {
    /// Table 0 is the 16 user data registers. A child is the table a pointer points to.
    struct Table {
        int parent = -1;
        u32 at = 0; ///< dword of the pointer in the parent
        std::map<u32, Use> uses;
        u32 reach = 0;
    };
    std::vector<Table> tables{Table{}};
    std::map<std::pair<int, u32>, int> children;

    int Child(int parent, u32 at) {
        const auto [it, added] = children.try_emplace({parent, at}, int(tables.size()));
        if (added) {
            tables.push_back({parent, at, {}, 0});
        }
        return it->second;
    }
};

struct Scan {
    Memory mem;
    bool fetch = false;
    u32 fetch_sgpr = 0;
};

Scan ScanProgram(const std::span<const u32> code) {
    using namespace Shader::Gcn;
    Scan scan;
    struct Origin {
        int table = -1;
        u32 at = 0;
    };
    std::array<Origin, 256> reg{};
    for (u32 i = 0; i < 16; ++i) {
        reg[i] = {0, i};
    }
    GcnCodeSlice slice(code.data(), code.data() + code.size());
    GcnDecodeContext decoder;
    const auto mark = [&](u32 first, u32 count, Use use) {
        if (first < reg.size() && reg[first].table >= 0) {
            auto& table = scan.mem.tables[reg[first].table];
            auto& u = table.uses[reg[first].at];
            if (u.kind == Kind::None || use.kind == Kind::Storage || use.kind == Kind::Depth) {
                u = use;
            }
            table.reach = std::max(table.reach, reg[first].at + count);
        }
    };
    GcnInst inst;
    while (!slice.atEnd()) {
        if (!decoder.tryDecodeInstruction(slice, inst)) {
            break;
        }
        const auto name = OpName(inst.opcode);
        const bool load = name.starts_with("S_LOAD_DWORD");
        const bool cload = name.starts_with("S_BUFFER_LOAD");
        if (load || cload) {
            const u32 base = inst.src[0].code * 2;
            const auto& smrd = inst.control.smrd;
            const u32 offset = smrd.imm ? smrd.offset : smrd.offset == 0xFF ? inst.src[1].code : 0;
            const u32 dst = inst.dst[0].code;
            const u32 count = inst.control.smrd.count ? inst.control.smrd.count : 1;
            u32 n = 1;
            if (name.ends_with("X2")) n = 2;
            if (name.ends_with("X4")) n = 4;
            if (name.ends_with("X8")) n = 8;
            if (name.ends_with("X16")) n = 16;
            (void)count;
            if (cload) {
                mark(base, 4, {Kind::ConstBuffer});
                for (u32 i = 0; i < n && dst + i < reg.size(); ++i) {
                    reg[dst + i] = {};
                }
                continue;
            }
            if (base + 1 < reg.size() && reg[base].table >= 0 && offset < 0x10000) {
                const int table = scan.mem.Child(reg[base].table, reg[base].at);
                scan.mem.tables[reg[base].table].reach =
                    std::max(scan.mem.tables[reg[base].table].reach, reg[base].at + 2);
                scan.mem.tables[table].reach = std::max(scan.mem.tables[table].reach, offset + n);
                for (u32 i = 0; i < n && dst + i < reg.size(); ++i) {
                    reg[dst + i] = {table, offset + i};
                }
            }
            continue;
        }
        if (inst.opcode == Opcode::S_MOV_B32 || inst.opcode == Opcode::S_MOV_B64) {
            const u32 n = inst.opcode == Opcode::S_MOV_B64 ? 2 : 1;
            if (inst.src[0].field == OperandField::ScalarGPR) {
                for (u32 i = 0; i < n && inst.dst[0].code + i < 104; ++i) {
                    reg[inst.dst[0].code + i] = reg[inst.src[0].code + i];
                }
            }
            continue;
        }
        if (inst.opcode == Opcode::S_SWAPPC_B64) {
            scan.fetch = true;
            scan.fetch_sgpr = inst.src[0].code;
            continue;
        }
        if (name.starts_with("IMAGE_")) {
            const u32 t = inst.src[2].code * 4;
            const bool storage = name.starts_with("IMAGE_STORE") || name.starts_with("IMAGE_ATOMIC");
            const bool depth = name.starts_with("IMAGE_SAMPLE_C") ||
                               name.starts_with("IMAGE_GATHER4_C");
            const bool r128 = inst.control.mimg.r128;
            mark(t, r128 ? 4 : 8,
                 {storage ? Kind::Storage : depth ? Kind::Depth : r128 ? Kind::Image4 : Kind::Image,
                  bool(inst.control.mimg.da), name.starts_with("IMAGE_ATOMIC")});
            if (name.starts_with("IMAGE_SAMPLE") || name.starts_with("IMAGE_GATHER") ||
                name == "IMAGE_GET_LOD") {
                mark(inst.src[3].code * 4, 4, {Kind::Sampler});
            }
            continue;
        }
        if (name.starts_with("BUFFER_") || name.starts_with("TBUFFER_")) {
            mark(inst.src[2].code * 4, 4, {Kind::Buffer});
            continue;
        }
    }
    return scan;
}

// BB_HOST_VARIANT=1..3: other made-up formats, since a draw's real state picks other code:
// 1 float targets with blue and red swapped, float and sRGB pictures, buffers of bytes;
// 2 integer targets of 32 bits, integer pictures, half-float buffers;
// 3 as 0 with multisampled depth and cube pictures where the program allows.
int Variant() {
    static const int variant = [] {
        const char* env = std::getenv("BB_HOST_VARIANT");
        return env ? std::atoi(env) : 0;
    }();
    return variant;
}

// Made-up descriptors (guesses: the formats a draw would have are not in the program).
void WriteDescriptor(u32* at, const Use& use) {
    static constexpr u32 XYZW = 4 | 5 << 3 | 6 << 6 | 7 << 9;
    switch (use.kind) {
    case Kind::Buffer:
    case Kind::ConstBuffer: {
        at[0] = 0x10000000;
        at[1] = 16u << 16;
        at[2] = use.kind == Kind::Buffer ? 1024 : 4096;
        at[3] = XYZW | 7u << 12 | 14u << 15; // float 32_32_32_32
        if (Variant() == 1) at[3] = XYZW | 0u << 12 | 10u << 15; // unorm 8_8_8_8
        if (Variant() == 2) at[3] = XYZW | 7u << 12 | 12u << 15; // float 16_16_16_16
        break;
    }
    case Kind::Image:
    case Kind::Image4:
    case Kind::Storage:
    case Kind::Depth: {
        AmdGpu::Image img{};
        img.base_address = 0x100000;
        img.data_format = u64(AmdGpu::DataFormat::Format8_8_8_8);
        img.num_format = u64(AmdGpu::NumberFormat::Unorm);
        if (use.kind == Kind::Depth) {
            img.data_format = u64(AmdGpu::DataFormat::Format32);
            img.num_format = u64(AmdGpu::NumberFormat::Float);
        } else if (use.kind == Kind::Storage) {
            img.data_format = u64(use.atomic ? AmdGpu::DataFormat::Format32
                                             : AmdGpu::DataFormat::Format16_16_16_16);
            img.num_format = u64(use.atomic ? AmdGpu::NumberFormat::Uint
                                            : AmdGpu::NumberFormat::Float);
        }
        if (Variant() == 1 && use.kind == Kind::Image) {
            img.num_format = u64(AmdGpu::NumberFormat::Srgb);
        }
        if (Variant() == 2 && use.kind == Kind::Image) {
            img.num_format = u64(AmdGpu::NumberFormat::Uint);
        }
        img.width = 255;
        img.height = 255;
        img.pitch = 255;
        img.dst_sel_x = 4;
        img.dst_sel_y = 5;
        img.dst_sel_z = 6;
        img.dst_sel_w = 7;
        img.tiling_index = 8;
        img.type = u64(use.array ? AmdGpu::ImageType::Color2DArray : AmdGpu::ImageType::Color2D);
        std::memcpy(at, &img, use.kind == Kind::Image4 ? 16 : 32);
        break;
    }
    default:
        break; // a sampler of zeros is a valid one
    }
}

constexpr u32 TableDwords = 0x4000;

struct Arena {
    std::vector<std::unique_ptr<u32[]>> tables;
    std::array<u32, 16> user_data{};

    explicit Arena(const Memory& mem) {
        std::vector<u32*> at(mem.tables.size());
        for (size_t i = 1; i < mem.tables.size(); ++i) {
            tables.push_back(std::make_unique<u32[]>(TableDwords));
            at[i] = tables.back().get();
        }
        at[0] = user_data.data();
        const auto size = [&](size_t i) { return i == 0 ? 16u : TableDwords; };
        for (size_t i = 0; i < mem.tables.size(); ++i) {
            for (const auto& [offset, use] : mem.tables[i].uses) {
                if (offset + 8 <= size(i)) {
                    WriteDescriptor(at[i] + offset, use);
                } else if (offset + 4 <= size(i) && use.kind != Kind::Image) {
                    WriteDescriptor(at[i] + offset, use);
                }
            }
        }
        for (size_t i = 1; i < mem.tables.size(); ++i) {
            const auto& t = mem.tables[i];
            if (t.parent >= 0 && t.at + 2 <= size(t.parent)) {
                const u64 p = reinterpret_cast<u64>(at[i]);
                std::memcpy(at[t.parent] + t.at, &p, 8);
            }
        }
    }
};

// --- Runtime information from the Gnmx header ------------------------------------------------------

struct Header {
    u32 num_slots = 0;
    std::array<u32, 12> regs{};
    std::vector<std::array<u8, 4>> slots;      ///< type, api slot, start register, flags
    std::vector<std::array<u8, 4>> vs_inputs;  ///< semantic, vgpr, size, 0
    std::vector<u16> ps_inputs;
};

Header ReadHeader(const Program& p) {
    const auto& d = files[p.file];
    Header h;
    if (!p.header) {
        return h;
    }
    size_t at = p.header + 16;
    h.num_slots = Word(d, at) >> 24;
    at += 8;
    const u32 nregs = p.type == 0 ? 12 : 7;
    for (u32 i = 0; i < nregs; ++i) {
        h.regs[i] = Word(d, at + i * 4);
    }
    at += nregs * 4;
    u32 num_in = 0;
    if (p.type == 0 || p.type == 1) {
        num_in = d[at];
        at += 4;
    }
    for (u32 i = 0; i < h.num_slots; ++i, at += 4) {
        h.slots.push_back({d[at], d[at + 1], d[at + 2], d[at + 3]});
    }
    if (p.type == 1) {
        for (u32 i = 0; i < num_in && i < 32; ++i, at += 4) {
            h.vs_inputs.push_back({d[at], d[at + 1], d[at + 2], d[at + 3]});
        }
    } else if (p.type == 0) {
        for (u32 i = 0; i < num_in && i < 32; ++i, at += 2) {
            h.ps_inputs.push_back(u16(d[at] | d[at + 1] << 8));
        }
    }
    return h;
}

// As PipelineCache's MapOutputs (vk_pipeline_cache.cpp, shadPS4).
u32 MapOutputs(std::span<Shader::OutputMap, 3> outputs, const AmdGpu::VsOutputControl& ctl) {
    using Shader::Output;
    u32 num = 0;
    if (ctl.vs_out_misc_enable) {
        auto& m = outputs[num++];
        m[0] = ctl.use_vtx_point_size ? Output::PointSize : Output::None;
        m[1] = ctl.use_vtx_edge_flag     ? Output::EdgeFlag
               : ctl.use_vtx_gs_cut_flag ? Output::GsCutFlag
                                         : Output::None;
        m[2] = ctl.use_vtx_kill_flag           ? Output::KillFlag
               : ctl.use_vtx_render_target_idx ? Output::RenderTargetIndex
                                               : Output::None;
        m[3] = ctl.use_vtx_viewport_idx ? Output::ViewportIndex : Output::None;
    }
    for (u32 half = 0; half < 2; ++half) {
        if (!(half ? ctl.vs_out_ccdist1_enable : ctl.vs_out_ccdist0_enable)) {
            continue;
        }
        auto& cc = outputs[num++];
        for (u32 i = 0; i < 4; ++i) {
            const u32 n = half * 4 + i;
            cc[i] = ctl.IsClipDistEnabled(n)   ? Output(u32(Output::ClipDist0) + n)
                    : ctl.IsCullDistEnabled(n) ? Output(u32(Output::CullDist0) + n)
                                               : Output::None;
        }
    }
    return num;
}

// A fetch shader as the game's library builds one from the input semantics.
std::vector<u32> FetchShader(const Header& h, u32 table_reg) {
    std::vector<u32> code;
    u32 sreg = 32;
    for (u32 i = 0; i < h.vs_inputs.size() && sreg + 4 <= 104; ++i, sreg += 4) {
        const u32 vgpr = h.vs_inputs[i][1];
        const u32 n = std::clamp<u32>(h.vs_inputs[i][2], 1, 4);
        code.push_back(0xC0000000u | 2u << 22 | sreg << 15 | (table_reg >> 1) << 9 | 1u << 8 |
                       i * 4);
        code.push_back(0xBF8C0000u);
        code.push_back(0xE0000000u | (n - 1) << 18 | 1u << 13);
        code.push_back(0x80u << 24 | (sreg >> 2) << 16 | vgpr << 8);
    }
    code.push_back(0xBE802000u);
    return code;
}

Shader::Profile AdrenoProfile(u32 subgroup) {
    // Adreno 740 with Mesa's Turnip driver, as the app's pipeline cache fills it (a run's log
    // names what the driver lacks: barycentrics, image load/store LOD, the AMD extensions,
    // atomic float: those stay false here).
    Shader::Profile p{};
    p.max_viewport_width = 16384;
    p.max_viewport_height = 16384;
    p.max_shared_memory_size = 32768;
    p.supported_spirv = 0x00010600;
    p.subgroup_size = subgroup;
    p.support_int8 = true;
    p.support_int16 = true;
    p.support_int64 = true;
    p.support_float16 = true;
    p.support_float64 = false;
    p.support_fp16_round_to_zero = true;
    p.support_fp32_round_to_zero = true;
    p.support_fp32_denorm_flush = true;
    p.support_fp16_denorm_preserve = true;
    p.support_fp16_signed_zero_inf_nan_preserve = true;
    p.support_fp32_signed_zero_inf_nan_preserve = true;
    p.supports_workgroup_explicit_memory_layout = true;
    p.supports_shader_stencil_export = true;
    p.needs_buffer_offsets = true;
    p.fragment_contraction = true;
    const char* nan = std::getenv("BB_SHADER_NAN"); // as the game's pipeline cache
    p.gcn_nan_rules = !(nan && nan[0] == '0');
    return p;
}

void Say(const std::string& line) {
    std::string out = line + "\n";
    (void)!write(report_fd, out.data(), out.size());
}

struct Options {
    int jobs = 3;
    int sample = 1;
    long only = -1;
    bool all_spv = false;
    std::string out;
    u32 subgroup = 64;
};

struct Result {
    bool ok = false;
    std::string reason;
    std::string features;
};

Result Run(const Program& p, const Options& opt, size_t number) {
    using namespace Shader;
    const auto& d = files[p.file];
    if (p.type != 0 && p.type != 1 && p.type != 4) {
        return {false, "stage " + std::to_string(p.type) + " not handled by the host"};
    }
    std::vector<u32> code(p.length / 4);
    std::memcpy(code.data(), d.data() + p.code, std::min<size_t>(code.size() * 4, d.size() - p.code));
    const Header h = ReadHeader(p);
    if (!p.header) {
        return {false, "no Shdr header"};
    }
    Scan scan = ScanProgram(code);
    Arena arena(scan.mem);

    const HwStage hw = p.type == 0 ? HwStage::Fragment
                       : p.type == 1 ? HwStage::Vertex
                                     : HwStage::Compute;
    const SwStage sw = p.type == 0 ? SwStage::Fragment
                       : p.type == 1 ? SwStage::Vertex
                                     : SwStage::Compute;
    alignas(RuntimeInfo) static u8 storage[sizeof(RuntimeInfo)]; // Initialize() clears it
    auto& rt = *reinterpret_cast<RuntimeInfo*>(storage);
    rt.Initialize(hw, sw);
    AmdGpu::ShaderProgram prog{};
    {
        const u64 rsrc = u64(h.regs[2]) | u64(h.regs[3]) << 32;
        std::memcpy(&prog.settings, &rsrc, 8);
    }
    rt.props.num_user_data = std::min<u32>(prog.settings.num_user_regs, 16);
    rt.props.num_input_vgprs = prog.settings.vgpr_comp_cnt;
    rt.props.num_allocated_vgprs = (prog.settings.num_vgprs + 1) * 4;
    rt.props.fp_denorm_mode32 = prog.settings.fp_denorm_mode32;
    rt.props.fp_denorm_mode16_64 = prog.settings.fp_denorm_mode64;
    rt.props.fp_round_mode32 = prog.settings.fp_round_mode32;
    rt.props.fp_round_mode16_64 = prog.settings.fp_round_mode64;

    std::vector<u32> fetch;
    if (p.type == 1) {
        rt.hw.vs.num_outputs = MapOutputs(
            rt.hw.vs.outputs, *reinterpret_cast<const AmdGpu::VsOutputControl*>(&h.regs[6]));
        if (scan.fetch) {
            u32 table_reg = 0;
            for (const auto& s : h.slots) {
                if (s[0] == 0x17) {
                    table_reg = s[2];
                }
            }
            fetch = FetchShader(h, table_reg);
            const u64 f = reinterpret_cast<u64>(fetch.data());
            if (scan.fetch_sgpr + 1 < 16) {
                std::memcpy(&arena.user_data[scan.fetch_sgpr], &f, 8);
            }
            // The vertex buffer table: one V# for each input.
            if (table_reg + 1 < 16) {
                u64 at = 0;
                std::memcpy(&at, &arena.user_data[table_reg], 8);
                if (!at) {
                    arena.tables.push_back(std::make_unique<u32[]>(TableDwords));
                    at = reinterpret_cast<u64>(arena.tables.back().get());
                    std::memcpy(&arena.user_data[table_reg], &at, 8);
                }
                for (u32 i = 0; i < h.vs_inputs.size(); ++i) {
                    WriteDescriptor(reinterpret_cast<u32*>(at) + i * 4, {Kind::Buffer});
                }
            }
        }
    } else if (p.type == 0) {
        auto& fs = rt.hw.fs;
        std::memcpy(&fs.en_flags, &h.regs[6], 4);
        std::memcpy(&fs.addr_flags, &h.regs[7], 4);
        fs.num_inputs = h.regs[8] & 0x3F;
        fs.front_face_all_bits = (h.regs[9] >> 24) & 1;
        std::memcpy(&fs.z_export_format, &h.regs[4], 1);
        const u32 db = h.regs[10];
        AmdGpu::DepthShaderControl dbc;
        std::memcpy(&dbc, &db, 4);
        fs.mrtz_mask = u8(dbc.z_export_enable |
                          (dbc.stencil_op_val_export_enable |
                           dbc.stencil_test_val_export_enable)
                              << 1 |
                          dbc.mask_export_enable << 2 | dbc.coverage_to_mask_enable << 3);
        for (u32 i = 0; i < fs.num_inputs && i < h.ps_inputs.size(); ++i) {
            // Guess: parameter i of the vertex shader, as the game's linker would normally give.
            fs.inputs[i] = {.param_index = u8(i),
                            .is_default = false,
                            .is_flat = bool((h.ps_inputs[i] >> 10) & 1),
                            .default_value = u8((h.ps_inputs[i] >> 8) & 3)};
        }
        for (u32 i = 0; i < MaxColorBuffers; ++i) {
            const auto format = AmdGpu::ShaderExportFormat((h.regs[5] >> (4 * i)) & 0xF);
            auto& cb = fs.color_buffers[i];
            cb.export_format = format;
            // Guess: an 8 bit target, of integers where the export is.
            cb.data_format = AmdGpu::DataFormat::Format8_8_8_8;
            cb.num_format = u32(format) == 7   ? AmdGpu::NumberFormat::Uint
                            : u32(format) == 8 ? AmdGpu::NumberFormat::Sint
                                               : AmdGpu::NumberFormat::Unorm;
            cb.swizzle = AmdGpu::IdentityMapping;
            if (Variant() == 1 && cb.num_format == AmdGpu::NumberFormat::Unorm) {
                cb.data_format = AmdGpu::DataFormat::Format16_16_16_16;
                cb.num_format = AmdGpu::NumberFormat::Float;
                cb.swizzle = {AmdGpu::CompSwizzle::Blue, AmdGpu::CompSwizzle::Green,
                              AmdGpu::CompSwizzle::Red, AmdGpu::CompSwizzle::Alpha};
            }
            if (Variant() == 2) {
                cb.data_format = AmdGpu::DataFormat::Format32_32_32_32;
                if (cb.num_format == AmdGpu::NumberFormat::Unorm) {
                    cb.num_format = AmdGpu::NumberFormat::Float;
                }
            }
        }
    } else {
        rt.hw.cs.workgroup_size = {h.regs[4] & 0xFFFF, h.regs[5] & 0xFFFF, h.regs[6] & 0xFFFF};
        rt.hw.cs.tgid_enable = {bool(h.regs[3] >> 7 & 1), bool(h.regs[3] >> 8 & 1),
                                bool(h.regs[3] >> 9 & 1)};
        rt.hw.cs.shared_memory_size = ((h.regs[3] >> 15) & 0x1FF) * 128 * 4;
    }

    const ShaderParams params{
        .user_data = std::span<const u32, 16>{arena.user_data},
        .code = code,
        .hash = p.hash,
    };
    Shader::Info info(hw, sw, params);
    static Pools pools;
    const Profile profile = AdrenoProfile(opt.subgroup);
    const auto started = std::chrono::steady_clock::now();
    auto program = TranslateProgram(code, pools, info, rt, profile);
    info.RefreshFlatBuf();
    Backend::Bindings binding{};
    const auto spv = Backend::SPIRV::EmitSPIRV(profile, rt, program, binding);
    const double took = std::chrono::duration<double, std::milli>(
                            std::chrono::steady_clock::now() - started)
                            .count();

    Result res;
    // Capabilities and extensions the module asks of the driver.
    std::string features;
    for (size_t i = 5; i < spv.size();) {
        const u32 op = spv[i] & 0xFFFF, n = spv[i] >> 16;
        if (!n) {
            break;
        }
        if (op == 17) {
            features += "cap" + std::to_string(spv[i + 1]) + ",";
        } else if (op == 10) {
            features += std::string(reinterpret_cast<const char*>(&spv[i + 1])) + ",";
        }
        i += n;
    }
    // How much of what the program binds got a made-up descriptor (the rest read as null).
    u32 nbuf = 0, nimg = 0, ngbuf = 0, ngimg = 0;
    for (const auto& b : info.buffers) {
        if (!b.IsSpecial()) {
            ++nbuf;
            ngbuf += b.GetSharp(info).base_address == 0x10000000;
        }
    }
    for (const auto& i : info.images) {
        ++nimg;
        ngimg += i.GetSharp(info).base_address == 0x100000;
    }
    res.features = features + "\tms " + std::to_string(int(took)) + " spv " +
                   std::to_string(spv.size() * 4) + "\tbuf " + std::to_string(ngbuf) + "/" + std::to_string(nbuf) +
                   " img " + std::to_string(ngimg) + "/" + std::to_string(nimg) + " smp " +
                   std::to_string(info.samplers.size());

    const spv_context context = spvContextCreate(SPV_ENV_VULKAN_1_3);
    const spv_validator_options options = spvValidatorOptionsCreate();
    spvValidatorOptionsSetScalarBlockLayout(options, true);
    spvValidatorOptionsSetWorkgroupScalarBlockLayout(options, true);
    spv_const_binary_t binary{spv.data(), spv.size()};
    spv_diagnostic diagnostic = nullptr;
    res.ok = spvValidateWithOptions(context, options, &binary, &diagnostic) == SPV_SUCCESS;
    if (!res.ok) {
        res.reason = "spirv-val: " + std::string(diagnostic ? diagnostic->error : "?");
    }
    spvDiagnosticDestroy(diagnostic);
    spvValidatorOptionsDestroy(options);
    spvContextDestroy(context);
    if (!opt.out.empty() && (!res.ok || opt.all_spv)) {
        const std::string path = opt.out + "/" + std::to_string(number) + ".spv";
        if (FILE* f = std::fopen(path.c_str(), "wb")) {
            std::fwrite(spv.data(), 4, spv.size(), f);
            std::fclose(f);
        }
    }
    return res;
}

// Offsets, raw words and opcode names, up to the first instruction the decoder cannot take.
void Disassemble(const Program& p) {
    using namespace Shader::Gcn;
    std::vector<u32> code(p.length / 4);
    std::memcpy(code.data(), files[p.file].data() + p.code, code.size() * 4);
    GcnCodeSlice slice(code.data(), code.data() + code.size());
    GcnDecodeContext decoder;
    GcnInst inst;
    size_t pc = 0;
    while (!slice.atEnd() && pc < code.size()) {
        std::printf("%5zx %08x %08x ", pc * 4, code[pc], pc + 1 < code.size() ? code[pc + 1] : 0);
        std::fflush(stdout);
        inst = decoder.decodeInstruction(slice); // may assert: the line is out already
        const auto name = OpName(inst.opcode);
        std::printf("%.*s #%u", int(name.size()), name.data(), u32(inst.opcode));
        for (u32 i = 0; i < inst.dst_count && i < 2; ++i) {
            std::printf(" d%u:%u", u32(inst.dst[i].field), inst.dst[i].code);
        }
        for (u32 i = 0; i < inst.src_count && i < 4; ++i) {
            std::printf(" s%u:%u", u32(inst.src[i].field), inst.src[i].code);
        }
        std::printf("\n");
        pc += inst.length / 4;
    }
}

// --opcodes: how many programs hold each instruction (a decoder abort ends a child, not the scan).
void CountOpcodes(const std::vector<Program>& programs) {
    using namespace Shader::Gcn;
    std::map<std::string, std::pair<size_t, size_t>> seen; // name -> programs, instructions
    for (const auto& p : programs) {
        std::vector<u32> code(p.length / 4);
        std::memcpy(code.data(), files[p.file].data() + p.code, code.size() * 4);
        GcnCodeSlice slice(code.data(), code.data() + code.size());
        GcnDecodeContext decoder;
        std::set<std::string> here;
        for (size_t pc = 0; !slice.atEnd() && pc < code.size();) {
            const GcnInst inst = decoder.decodeInstruction(slice);
            const std::string name{OpName(inst.opcode)};
            ++seen[name].second;
            here.insert(name);
            pc += inst.length / 4;
        }
        for (const auto& name : here) {
            ++seen[name].first;
        }
    }
    for (const auto& [name, count] : seen) {
        std::printf("%s\t%zu\t%zu\n", name.c_str(), count.first, count.second);
    }
}

std::string OneLine(std::string s) {
    for (auto& c : s) {
        if (c == '\n' || c == '\t' || c == '\r') {
            c = ' ';
        }
    }
    return s.substr(0, 400);
}

void Aborted(int sig) {
    Say(std::string("X ") + (sig == SIGALRM ? "timeout" : sig == SIGSEGV || sig == SIGBUS
                                                              ? "segmentation fault"
                                                              : "abort"));
    _exit(3);
}

/// One worker: the programs numbers[from..], reporting on fd.
void Work(const std::vector<Program>& programs, const std::vector<size_t>& numbers, size_t from,
          const Options& opt, int fd) {
    report_fd = fd;
    for (int s : {SIGABRT, SIGSEGV, SIGBUS, SIGILL, SIGTRAP, SIGFPE, SIGALRM}) {
        std::signal(s, Aborted);
    }
    for (size_t i = from; i < numbers.size(); ++i) {
        first_error.clear();
        Say("S " + std::to_string(i));
        alarm(20);
        Result r;
        try {
            r = Run(programs[numbers[i]], opt, numbers[i]);
        } catch (const std::exception& e) {
            r = {false, std::string("exception: ") + e.what(), ""};
        }
        alarm(0);
        Say(std::string("R ") + (r.ok ? "ok" : "fail") + "\t" + OneLine(r.reason) + "\t" +
            r.features);
    }
    _exit(0);
}

} // namespace

void HostLog(const char* file, int line, const std::string& message) {
    const char* slash = std::strrchr(file, '/');
    Say("M " + OneLine(message) + " [" + (slash ? slash + 1 : file) + ":" + std::to_string(line) +
        "]");
}

int main(int argc, char** argv) {
    Options opt;
    bool list = false, opcodes = false;
    long disasm = -1;
    std::vector<std::string> names;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--jobs") opt.jobs = std::atoi(argv[++i]);
        else if (a == "--sample") opt.sample = std::atoi(argv[++i]);
        else if (a == "--only") opt.only = std::atol(argv[++i]);
        else if (a == "--out") opt.out = argv[++i];
        else if (a == "--spv") opt.all_spv = true;
        else if (a == "--subgroup") opt.subgroup = std::atoi(argv[++i]);
        else if (a == "--list") list = true;
        else if (a == "--opcodes") opcodes = true;
        else if (a == "--disasm") disasm = std::atol(argv[++i]);
        else names.push_back(a);
    }
    std::vector<Program> programs;
    for (const auto& name : names) {
        FILE* f = std::fopen(name.c_str(), "rb");
        if (!f) {
            std::fprintf(stderr, "cannot open %s\n", name.c_str());
            return 2;
        }
        std::fseek(f, 0, SEEK_END);
        files.emplace_back(std::ftell(f));
        std::fseek(f, 0, SEEK_SET);
        if (std::fread(files.back().data(), 1, files.back().size(), f) != files.back().size()) {
            return 2;
        }
        std::fclose(f);
        const size_t before = programs.size();
        FindPrograms(int(files.size() - 1), programs);
        std::fprintf(stderr, "file %zu: %zu programs\n", files.size() - 1,
                     programs.size() - before);
    }
    static const char* stages[] = {"ps", "vs", "?2", "?3", "cs"};
    if (list) {
        for (size_t i = 0; i < programs.size(); ++i) {
            const auto& p = programs[i];
            const Header h = ReadHeader(p);
            std::printf("%zu\t%s\tfile %d\tcode 0x%zx\t%u bytes\thash %016llx\tslots", i,
                        p.type < 5 ? stages[p.type] : "?", p.file, p.code, p.length,
                        (unsigned long long)p.hash);
            for (const auto& s : h.slots) {
                std::printf(" %02x/%u@s%u", s[0], s[1], s[2]);
            }
            std::printf("\tinputs %zu\tregs", h.vs_inputs.size() + h.ps_inputs.size());
            for (u32 r = 0; r < (p.type == 0 ? 12u : 7u); ++r) {
                std::printf(" %x", h.regs[r]);
            }
            std::printf("\n");
        }
        return 0;
    }
    if (opcodes) {
        CountOpcodes(programs);
        return 0;
    }
    if (disasm >= 0) {
        Disassemble(programs.at(disasm));
        return 0;
    }
    if (opt.only >= 0) {
        const Result r = Run(programs.at(opt.only), opt, opt.only);
        std::printf("%s %s\n%s\n", r.ok ? "ok" : "fail", r.reason.c_str(), r.features.c_str());
        return r.ok ? 0 : 1;
    }

    struct Worker {
        std::vector<size_t> numbers;
        size_t next = 0;
        pid_t pid = -1;
        int fd = -1;
        std::string buffer, error, signal;
        bool open = false;
    };
    std::vector<Worker> workers(std::max(opt.jobs, 1));
    size_t taken = 0;
    for (size_t i = 0; i < programs.size(); i += std::max(opt.sample, 1)) {
        workers[taken++ % workers.size()].numbers.push_back(i);
    }
    std::vector<std::string> lines(programs.size());
    std::vector<bool> done(programs.size());
    const auto start = [&](Worker& w) {
        int p[2];
        if (pipe(p)) {
            std::exit(2);
        }
        w.pid = fork();
        if (w.pid == 0) {
            close(p[0]);
            const int null = open("/dev/null", O_WRONLY);
            dup2(null, 1);
            dup2(null, 2);
            Work(programs, w.numbers, w.next, opt, p[1]);
        }
        close(p[1]);
        w.fd = p[0];
        w.open = true;
        w.buffer.clear();
    };
    for (auto& w : workers) {
        if (!w.numbers.empty()) {
            start(w);
        }
    }
    size_t finished = 0;
    for (;;) {
        std::vector<pollfd> fds;
        std::vector<Worker*> who;
        for (auto& w : workers) {
            if (w.open) {
                fds.push_back({w.fd, POLLIN, 0});
                who.push_back(&w);
            }
        }
        if (fds.empty()) {
            break;
        }
        poll(fds.data(), fds.size(), -1);
        for (size_t f = 0; f < fds.size(); ++f) {
            if (!(fds[f].revents & (POLLIN | POLLHUP))) {
                continue;
            }
            Worker& w = *who[f];
            char chunk[4096];
            const ssize_t n = read(w.fd, chunk, sizeof(chunk));
            if (n > 0) {
                w.buffer.append(chunk, n);
                size_t nl;
                while ((nl = w.buffer.find('\n')) != std::string::npos) {
                    const std::string line = w.buffer.substr(0, nl);
                    w.buffer.erase(0, nl + 1);
                    if (line.starts_with("S ")) {
                        w.next = std::stoul(line.substr(2));
                        w.error.clear();
                        w.signal.clear();
                    } else if (line.starts_with("M ")) {
                        if (w.error.empty()) {
                            w.error = line.substr(2);
                        }
                    } else if (line.starts_with("X ")) {
                        w.signal = line.substr(2);
                    } else if (line.starts_with("R ")) {
                        std::string rest = line.substr(2);
                        if (!w.error.empty() && rest.starts_with("ok\t")) {
                            rest = "ok\tlogged: " + w.error + rest.substr(3);
                        } else if (!w.error.empty()) {
                            const size_t tab = rest.find('\t');
                            rest.insert(tab + 1, "logged: " + w.error + " | ");
                        }
                        lines[w.numbers[w.next]] = rest;
                        done[w.numbers[w.next]] = true;
                        ++w.next;
                        if (++finished % 1000 == 0) {
                            std::fprintf(stderr, "%zu of %zu\n", finished, taken);
                        }
                    }
                }
            } else {
                close(w.fd);
                w.open = false;
                int status = 0;
                waitpid(w.pid, &status, 0);
                if (w.next < w.numbers.size() && !done[w.numbers[w.next]]) {
                    lines[w.numbers[w.next]] =
                        "fail\t" + (w.signal.empty() ? "worker died" : w.signal) + ": " + w.error +
                        "\t";
                    done[w.numbers[w.next]] = true;
                    ++finished;
                    ++w.next;
                    if (w.next < w.numbers.size()) {
                        start(w);
                    }
                }
            }
        }
    }
    FILE* report = opt.out.empty() ? stdout : std::fopen((opt.out + "/results.tsv").c_str(), "w");
    std::array<size_t, 5> ok{}, fail{};
    for (size_t i = 0; i < programs.size(); ++i) {
        if (!done[i]) {
            continue;
        }
        const u32 t = std::min<u32>(programs[i].type, 4);
        (lines[i].starts_with("ok") ? ok : fail)[t]++;
        std::fprintf(report, "%zu\t%s\t%d\t%016llx\t%s\n", i, stages[t], programs[i].file,
                     (unsigned long long)programs[i].hash, lines[i].c_str());
    }
    if (report != stdout) {
        std::fclose(report);
    }
    for (u32 t = 0; t < 5; ++t) {
        if (ok[t] + fail[t]) {
            std::fprintf(stderr, "%s: %zu translate, %zu fail\n", stages[t], ok[t], fail[t]);
        }
    }
    return 0;
}

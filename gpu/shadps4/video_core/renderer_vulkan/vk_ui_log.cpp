// SPDX-License-Identifier: GPL-2.0-or-later
// PORT-PAD3 diagnostics, off unless BB_UI_LOG=<folder>: how each draw of a frame meets its targets.
//  - <folder>/ui_log.go ("label [frames]"): the next whole frames, every draw and dispatch in order, one file each
//    (<folder>/ui_<n>_<label>.txt): blend, write masks, depth and stencil, sampled pictures and which draw of the frame
//    wrote them, constants, and where the draw lies on the screen.
//  - <folder>/ui_states.txt: every state of a blended or 2D draw, once, when first met.
// It only reads registers and guest memory.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <fmt/format.h>
#include <xxhash.h>

#include "core/memory.h"
#include "video_core/renderer_vulkan/vk_frame_capture.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_rasterizer.h"
#include "video_core/renderer_vulkan/vk_scene_resolution.h"

namespace Vulkan {

namespace {

const char* Folder() {
    static const char* const folder = [] {
        const char* env = std::getenv("BB_UI_LOG");
        return env && *env ? env : nullptr;
    }();
    return folder;
}

struct Written {
    u32 draw = 0;
    u64 vs = 0, ps = 0;
};

// Draw recording thread only.
std::unordered_map<VAddr, Written> written; ///< this frame: a target's address, its last writer
std::unordered_set<u64> states;
std::string label;
u32 frames_left = 0, files = 0, at = 0, frame_count = 0;
bool was_display = false;
FILE* out = nullptr;
FILE* list = nullptr;

void NewFrame() {
    if (out) {
        std::fclose(out);
        out = nullptr;
        std::printf("Ui log: file %u written, %u draws and dispatches\n", files, at);
        std::fflush(stdout);
    }
    written.clear();
    at = 0;
    ++frame_count;
    if (frames_left == 0) {
        const std::string go = std::string(Folder()) + "/ui_log.go";
        if (FILE* f = std::fopen(go.c_str(), "r")) {
            char text[64] = {};
            unsigned count = 1;
            if (std::fscanf(f, "%63s %u", text, &count) < 1) std::strcpy(text, "frame");
            std::fclose(f);
            std::remove(go.c_str());
            label = text;
            frames_left = count;
        }
    }
    if (frames_left) {
        --frames_left;
        out = std::fopen(fmt::format("{}/ui_{:03}_{}.txt", Folder(), ++files, label).c_str(), "w");
    }
}

std::string Factor(AmdGpu::BlendControl::BlendFactor factor) {
    static constexpr const char* names[] = {"0", "1", "srcC", "1-srcC", "srcA", "1-srcA", "dstA", "1-dstA", "dstC",
                                            "1-dstC", "satA", "?", "?", "constC", "1-constC", "src1C", "1-src1C",
                                            "src1A", "1-src1A", "constA", "1-constA"};
    const u32 n = u32(factor);
    return n < std::size(names) ? names[n] : "?";
}

std::string Blend(const AmdGpu::BlendControl& b, bool bypass) {
    if (!b.enable || bypass) return bypass ? "off(bypass)" : "off";
    static constexpr const char* funcs[] = {"add", "sub", "min", "max", "rsub", "?", "?", "?"};
    std::string text = fmt::format("C {} {} {}", Factor(b.color_src_factor), funcs[u32(b.color_func)],
                                   Factor(b.color_dst_factor));
    if (b.separate_alpha_blend) {
        text += fmt::format(" A {} {} {}", Factor(b.alpha_src_factor), funcs[u32(b.alpha_func)],
                            Factor(b.alpha_dst_factor));
    } else {
        text += " A=C";
    }
    return text;
}

} // namespace

void Rasterizer::UiLog(const GraphicsPipeline* pipeline, bool is_indexed, u32 index_offset, u32 width, u32 height) {
    if (!Folder()) [[likely]] return;
    const auto& regs = Regs();
    const bool display =
        regs.color_buffers[0] && FrameCapture::IsDisplayBuffer(regs.color_buffers[0].Address());
    if (!display && was_display) NewFrame();
    was_display = display;
    ++at;

    const auto& key = pipeline->GetGraphicsKey();
    const auto& vs = pipeline->GetStage(Shader::SwStage::Vertex);
    const auto* ps = pipeline->GetStages()[u32(Shader::SwStage::Fragment)];
    const bool flat = Draws2D(pipeline);
    const bool done = title_upscaler && title_upscaler->SceneDone();
    const auto readable = [&](VAddr address, u64 size) {
        return address && size && memory->IsValidGpuMapping(address, 0) &&
               memory->ClampRangeSize(address, size) == size;
    };

    u32 targets = 0;
    bool blends = false;
    for (u32 i = 0; i < AmdGpu::NUM_COLOR_BUFFERS; ++i) {
        const auto& cb = regs.color_buffers[i];
        if (!cb || !regs.color_target_mask.GetMask(i) || !(key.mrt_mask & (1u << i))) continue;
        ++targets;
        blends |= regs.blend_control[i].enable && !cb.info.blend_bypass;
    }
    const auto& dc = regs.depth_control;
    const auto& db = regs.depth_buffer;

    std::string samples;
    bool own = false, frame_picture = false;
    if ((out || blends || flat) && ps) {
        for (const auto& image : ps->images) {
            const auto sharp = image.GetSharp(*ps);
            const VAddr address = sharp.Address();
            samples += fmt::format("\n    tex {:#x} {}x{} fmt {}.{} levels {}-{}", address, u32(sharp.width) + 1,
                                   u32(sharp.height) + 1, u32(sharp.GetDataFmt()), u32(sharp.GetNumberFmt()),
                                   u32(sharp.base_level), u32(sharp.last_level));
            const auto it = written.find(address);
            if (it != written.end()) {
                frame_picture = true;
                samples += fmt::format(" WRITTEN by #{} vs {:08x} ps {:08x}", it->second.draw, it->second.vs,
                                       it->second.ps);
            }
            if (regs.color_buffers[0] && address == regs.color_buffers[0].Address()) {
                own = true;
                samples += " OWN-TARGET";
            }
            if (db.DepthValid() && address == db.DepthAddress()) samples += " BOUND-DEPTH";
            if (out && it == written.end() && readable(address, 4096) &&
                !buffer_cache.IsRegionGpuModified(address, 4096)) {
                samples += fmt::format(" hash {:016x}", XXH3_64bits(reinterpret_cast<const void*>(address), 4096));
            }
        }
    }

    const auto state = [&] {
        std::string text = fmt::format(
            "vs {:08x} ps {:08x}{}{} mode {} rop {:x} shader-mask {:x} mrt {:x}", vs.pgm_hash, ps ? ps->pgm_hash : 0,
            flat ? " 2D" : "", done ? " after-scene" : "", u32(regs.color_control.mode), u32(regs.color_control.rop3),
            u32(regs.color_shader_mask.raw), u32(key.mrt_mask));
        for (u32 i = 0; i < AmdGpu::NUM_COLOR_BUFFERS; ++i) {
            const auto& cb = regs.color_buffers[i];
            if (!cb) continue;
            const u32 mask = regs.color_target_mask.GetMask(i);
            if (!mask && i) continue;
            text += fmt::format("\n    [{}] fmt {}.{} write {:x} (host {:x}) blend {}", i, u32(cb.GetDataFmt()),
                                u32(cb.GetNumberFmt()), mask, u32(VkColorComponentFlags(key.write_masks[i])),
                                Blend(regs.blend_control[i], cb.info.blend_bypass));
        }
        text += fmt::format("\n    depth {}: test {} func {} write {} bounds {} readonly {}",
                            db.DepthValid() ? "bound" : "none", u32(dc.depth_enable), u32(dc.depth_func),
                            u32(dc.depth_write_enable), u32(dc.depth_bounds_enable),
                            u32(regs.depth_view.z_read_only));
        const auto& sc = regs.stencil_control;
        const auto& f = regs.stencil_ref_front;
        const auto& b = regs.stencil_ref_back;
        text += fmt::format("; stencil {} {}", db.StencilValid() ? "bound" : "none", u32(dc.stencil_enable));
        if (dc.stencil_enable) {
            text += fmt::format(" front func {} fail {} pass {} zfail {} ref {} read {:x} write {:x} op {}",
                                u32(dc.stencil_ref_func), u32(sc.stencil_fail_front), u32(sc.stencil_zpass_front),
                                u32(sc.stencil_zfail_front), f.stencil_test_val, f.stencil_mask,
                                f.stencil_write_mask, f.stencil_op_val);
            if (dc.backface_enable) {
                text += fmt::format(" back func {} fail {} pass {} zfail {} ref {} read {:x} write {:x} op {}",
                                    u32(dc.stencil_bf_func), u32(sc.stencil_fail_back), u32(sc.stencil_zpass_back),
                                    u32(sc.stencil_zfail_back), b.stencil_test_val, b.stencil_mask,
                                    b.stencil_write_mask, b.stencil_op_val);
            }
        }
        const auto& rc = regs.depth_render_control;
        if (rc.depth_clear_enable || rc.stencil_clear_enable) {
            text += fmt::format(" CLEAR depth {} stencil {}", u32(rc.depth_clear_enable), u32(rc.stencil_clear_enable));
        }
        return text;
    };

    if (blends || flat) {
        const std::string text = state() + (own ? "\n    SAMPLES ITS OWN TARGET" : "") +
                                 (frame_picture ? "\n    samples a picture drawn in this frame" : "");
        if (states.insert(XXH3_64bits(text.data(), text.size())).second) {
            if (!list) {
                list = std::fopen((std::string(Folder()) + "/ui_states.txt").c_str(), "w");
                if (list) {
                    const auto device = instance.GetPhysicalDevice();
                    const auto features = device.getFeatures();
                    std::fprintf(list, "device: independentBlend %u dualSrcBlend %u attachments %u; blendable:",
                                 features.independentBlend, features.dualSrcBlend,
                                 device.getProperties().limits.maxColorAttachments);
                    for (const auto format :
                         {vk::Format::eR16G16B16A16Sfloat, vk::Format::eR16G16Sfloat, vk::Format::eR16Sfloat,
                          vk::Format::eR8G8B8A8Unorm, vk::Format::eR8Unorm, vk::Format::eB10G11R11UfloatPack32,
                          vk::Format::eR32G32B32A32Sfloat}) {
                        const bool can = bool(device.getFormatProperties(format).optimalTilingFeatures &
                                              vk::FormatFeatureFlagBits::eColorAttachmentBlend);
                        std::fprintf(list, " %s %d", vk::to_string(format).c_str(), int(can));
                    }
                    std::fprintf(list, "\n");
                }
            }
            if (list) {
                std::fprintf(list, "frame %u #%u %ux%u n %u %s\n", frame_count, at, width, height, regs.num_indices,
                             text.c_str());
                std::fflush(list);
            }
        }
    }

    if (out) {
        std::string text = fmt::format("#{} {}x{} n {} inst {} {}", at, width, height, regs.num_indices,
                                       regs.num_instances.NumInstances(), state());
        for (u32 i = 0; i < AmdGpu::NUM_COLOR_BUFFERS; ++i) {
            if (regs.color_buffers[i] && regs.color_target_mask.GetMask(i)) {
                text += fmt::format("{}{:#x}", i ? " " : "\n    targets ", regs.color_buffers[i].Address());
            }
        }
        if (db.DepthValid()) text += fmt::format(" depth {:#x}", db.DepthAddress());
        const auto& bc = regs.blend_constants;
        const auto& vp = regs.viewports[0];
        text += fmt::format("\n    viewport {:.1f}+{:.1f} {:.1f}+{:.1f} z {:.4f}+{:.4f} clip-off {} blend-const {} {} "
                            "{} {} scissor {},{} {},{}",
                            vp.xscale, vp.xoffset, vp.yscale, vp.yoffset, vp.zscale, vp.zoffset,
                            int(regs.IsClipDisabled()), bc[0], bc[1], bc[2], bc[3],
                            int(regs.screen_scissor.top_left_x), int(regs.screen_scissor.top_left_y),
                            int(regs.screen_scissor.bottom_right_x), int(regs.screen_scissor.bottom_right_y));
        text += samples;
        // Constants, and the screen box: a 2D draw's from its canvas, a mesh's from the matrix at dword 16.
        const bool single = targets <= 1 || blends;
        float mvp[16] = {};
        bool matrix = false;
        const auto constants = [&](const Shader::Info& stage, const char* name) {
            u32 slot = 0;
            for (const auto& resource : stage.buffers) {
                if (resource.IsSpecial()) continue;
                const auto sharp = resource.GetSharp(stage);
                const u32 size = u32(std::min<u64>(sharp.GetSize(), 128)) & ~3u;
                if (readable(sharp.base_address, size)) {
                    float f[32] = {};
                    std::memcpy(f, reinterpret_cast<const void*>(sharp.base_address), size);
                    text += fmt::format("\n    {} buffer {} size {}{}:", name, slot, u32(sharp.GetSize()),
                                        buffer_cache.IsRegionGpuModified(sharp.base_address, size) ? " (gpu)" : "");
                    for (u32 i = 0; i < std::min(size / 4, 16u); ++i) text += fmt::format(" {:.5g}", f[i]);
                    if (&stage == &vs && slot == 0 && size >= 128) {
                        std::memcpy(mvp, f + 16, sizeof(mvp));
                        matrix = true;
                    }
                }
                ++slot;
            }
        };
        if (single) {
            constants(vs, "vs");
            if (ps) constants(*ps, "ps");
        }
        BbUi2D::Box box;
        if (flat && index_offset != ~0u && UiBounds(pipeline, is_indexed, index_offset, box)) {
            text += fmt::format("\n    box {:.0f} {:.0f} {:.0f} {:.0f}", box.left, box.top, box.right, box.bottom);
        }
        const auto& fetch = pipeline->GetFetchShader();
        if (!flat && single && matrix && fetch && !fetch->attributes.empty() && index_offset != ~0u) {
            const auto buffer = fetch->attributes[0].GetSharp(vs);
            const u32 index_size = regs.index_buffer_type.index_type == AmdGpu::IndexType::Index16 ? 2u : 4u;
            const VAddr indices =
                is_indexed ? regs.index_base_address.Address<VAddr>() + u64(index_offset) * index_size : 0;
            const u32 count = std::min<u32>(regs.num_indices, 6000);
            u32 first = regs.index_offset;
            if (first == 0 && fetch->vertex_offset_sgpr != -1) first = vs.UserData()[fetch->vertex_offset_sgpr];
            float low[3] = {1e9f, 1e9f, 1e9f}, high[3] = {-1e9f, -1e9f, -1e9f};
            u32 used = 0, behind = 0;
            if (buffer.GetStride() >= 12 && (!is_indexed || readable(indices, u64(count) * index_size))) {
                for (u32 i = 0; i < count; ++i) {
                    u64 v = i;
                    if (is_indexed) {
                        v = index_size == 2 ? reinterpret_cast<const u16*>(indices)[i]
                                            : reinterpret_cast<const u32*>(indices)[i];
                        if (v == (index_size == 2 ? 0xFFFFu : 0xFFFFFFFFu)) continue;
                    }
                    const VAddr address = buffer.base_address + (v + first) * buffer.GetStride();
                    if (v + first >= buffer.num_records || !readable(address, 12)) continue;
                    float p[3];
                    std::memcpy(p, reinterpret_cast<const void*>(address), sizeof(p));
                    const auto row = [&](u32 r) {
                        return mvp[r * 4] * p[0] + mvp[r * 4 + 1] * p[1] + mvp[r * 4 + 2] * p[2] + mvp[r * 4 + 3];
                    };
                    const float w = row(3);
                    if (w <= 0.0f) {
                        ++behind;
                        continue;
                    }
                    const float s[3] = {row(0) / w * vp.xscale + vp.xoffset, row(1) / w * vp.yscale + vp.yoffset, w};
                    for (u32 k = 0; k < 3; ++k) {
                        low[k] = std::min(low[k], s[k]);
                        high[k] = std::max(high[k], s[k]);
                    }
                    ++used;
                }
            }
            if (used) {
                text += fmt::format("\n    mesh box {:.0f} {:.0f} {:.0f} {:.0f} distance {:.0f} to {:.0f} ({} points, "
                                    "{} behind)",
                                    low[0], low[1], high[0], high[1], low[2], high[2], used, behind);
            }
            if (is_indexed && readable(indices, std::min<u64>(u64(count) * index_size, 4096))) {
                text += fmt::format("\n    index hash {:016x} vertex stride {}",
                                    XXH3_64bits(reinterpret_cast<const void*>(indices),
                                                std::min<u64>(u64(count) * index_size, 4096)),
                                    u32(buffer.GetStride()));
            }
        }
        std::fprintf(out, "%s\n", text.c_str());
    }

    for (u32 i = 0; i < AmdGpu::NUM_COLOR_BUFFERS; ++i) {
        if (regs.color_buffers[i] && regs.color_target_mask.GetMask(i) && (key.mrt_mask & (1u << i))) {
            written[regs.color_buffers[i].Address()] = {at, vs.pgm_hash, ps ? ps->pgm_hash : 0};
        }
    }
    if (db.DepthValid() && dc.depth_write_enable) {
        written[db.DepthAddress()] = {at, vs.pgm_hash, ps ? ps->pgm_hash : 0};
    }
}

void Rasterizer::UiLogDispatch(const Shader::Info& cs, u32 x, u32 y, u32 z) {
    if (!Folder()) [[likely]] return;
    ++at;
    std::string text = fmt::format("#{} COMPUTE cs {:08x} groups {} {} {}", at, cs.pgm_hash, x, y, z);
    for (const auto& image : cs.images) {
        const auto sharp = image.GetSharp(cs);
        const auto it = written.find(sharp.Address());
        if (out) {
            text += fmt::format("\n    {} {:#x} {}x{} fmt {}.{}", image.is_written ? "STORE" : "tex", sharp.Address(),
                                u32(sharp.width) + 1, u32(sharp.height) + 1, u32(sharp.GetDataFmt()),
                                u32(sharp.GetNumberFmt()));
            if (it != written.end()) {
                text += fmt::format(" WRITTEN by #{} vs {:08x} ps {:08x}", it->second.draw, it->second.vs,
                                    it->second.ps);
            }
        }
    }
    if (out) std::fprintf(out, "%s\n", text.c_str());
    for (const auto& image : cs.images) {
        if (image.is_written) written[image.GetSharp(cs).Address()] = {at, cs.pgm_hash, 0};
    }
}

} // namespace Vulkan

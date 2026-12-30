// SPDX-License-Identifier: GPL-2.0-or-later
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <xxhash.h>

#include "bbport_toggles.h"
#include "core/memory.h"
#include "shader_recompiler/info.h"
#include "video_core/amdgpu/regs.h"
#include "video_core/buffer_cache/buffer_cache.h"
#include "video_core/renderer_vulkan/vk_geom_bounds.h"
#include "video_core/renderer_vulkan/vk_geom_stats.h"
#include "video_core/renderer_vulkan/vk_graphics_pipeline.h"

namespace Vulkan {

namespace {
constexpr u64 ShadowVs = 0x25ce1b58, ShadowVsTextured = 0x61cb15a3, SkinCs = 0xe7005998;
}

bool GeomStats::On() {
    static const bool on = [] {
        const char* env = std::getenv("BB_GEOM_STATS");
        return env && env[0] == '1';
    }();
    return on;
}

GeomStats& GeomStats::Get() {
    static GeomStats stats;
    return stats;
}

void GeomStats::NewFrame() {
    const u32 now = BbStats::frame_number.load(std::memory_order_relaxed);
    if (now == frame_number) {
        return;
    }
    frame_number = now;
    const u64 second = std::chrono::duration_cast<std::chrono::seconds>(
                           std::chrono::steady_clock::now().time_since_epoch())
                           .count();
    if (second != told_second && frame.shadow.draws) {
        told_second = second;
        u64 unused = 0;
        for (const VAddr address : skinned) {
            unused += !vertex_buffers.contains(address);
        }
        const auto say = [](const char* name, const Totals& t) {
            std::printf(" %s %llu/%.2fM", name, (unsigned long long)t.draws, t.indices / 1e6);
        };
        std::printf("GeomStats shadow (draws/indices):");
        say("all", frame.shadow);
        say("outside-xy", frame.outside);
        say("beyond-depth", frame.depth_outside);
        say("unchanged", frame.unchanged);
        say("gpu-written", frame.gpu_written);
        say("not-read", frame.unread);
        say("instanced", frame.instanced);
        say("index16", frame.index16);
        say("index32", frame.index32);
        std::printf(" cull none/front/back/both %llu/%llu/%llu/%llu\n",
                    (unsigned long long)frame.cull_none, (unsigned long long)frame.cull_front,
                    (unsigned long long)frame.cull_back, (unsigned long long)frame.cull_both);
        std::printf("GeomStats light: from one frame to the next, at most %.4f texels moved and "
                    "%.6f texels per unit turned or scaled\n",
                    moved_texels, turned);
        moved_texels = turned = 0;
        std::printf("GeomStats skinning: %llu dispatches, %llu groups, %zu outputs, %llu written "
                    "twice, %llu read by no draw of the frame\n",
                    (unsigned long long)frame.dispatches, (unsigned long long)frame.groups,
                    skinned.size(), (unsigned long long)frame.outputs_twice,
                    (unsigned long long)unused);
    }
    if (light_seen && light_before_seen) {
        // clip_c = m[4c] + the world's x, y, z times the rest of the row (vk_geom_bounds.h).
        for (u32 c = 0; c < 2; ++c) {
            moved_texels = std::max(moved_texels,
                                    std::fabs(light[4 * c] - light_before[4 * c]) * 1024.0f);
            for (u32 k = 1; k < 4; ++k) {
                turned = std::max(turned, std::fabs(light[4 * c + k] - light_before[4 * c + k]) *
                                              1024.0f);
            }
        }
    }
    light_before = light;
    light_before_seen = light_seen;
    light_seen = false;
    frame = {};
    shadow_before.swap(shadow_now);
    shadow_now.clear();
    skinned.clear();
    vertex_buffers.clear();
}

void GeomStats::Dispatch(const Shader::Info& cs, u32 groups) {
    NewFrame();
    if (cs.pgm_hash != SkinCs) {
        return;
    }
    ++frame.dispatches;
    frame.groups += groups;
    for (const auto& resource : cs.buffers) {
        if (resource.IsSpecial() || !resource.is_written) {
            continue;
        }
        const auto buffer = resource.GetSharp(cs);
        if (buffer.base_address && !skinned.insert(buffer.base_address).second) {
            ++frame.outputs_twice;
        }
    }
}

void GeomStats::Draw(const AmdGpu::Regs& regs, const GraphicsPipeline& pipeline, bool is_indexed,
                     u32 index_offset, u32 first_vertex, Core::MemoryManager& memory,
                     VideoCore::BufferCache& buffer_cache) {
    NewFrame();
    const auto& vs = pipeline.GetStage(Shader::SwStage::Vertex);
    const auto* ps = pipeline.GetStages()[u32(Shader::SwStage::Fragment)];
    if (const auto& fetch = pipeline.GetFetchShader()) {
        for (const auto& attribute : fetch->attributes) {
            vertex_buffers.insert(attribute.GetSharp(vs).base_address);
        }
    }
    // Once for each pair of programs: what decides whether the GPU may reject hidden pixels early.
    const u64 pair = vs.pgm_hash * 31 + (ps ? ps->pgm_hash : 0);
    if (states_told.size() < 600 && states_told.insert(pair).second) {
        const auto& d = regs.depth_control;
        std::printf("GeomStats state: vs %016llx ps %016llx targets %u depth test %u write %u "
                    "func %u stencil %u may-discard %u cull f%u b%u prim %u index%u\n",
                    (unsigned long long)vs.pgm_hash,
                    (unsigned long long)(ps ? ps->pgm_hash : 0),
                    u32(pipeline.GetGraphicsKey().num_color_attachments), u32(d.depth_enable),
                    u32(d.depth_write_enable), u32(d.depth_func), u32(d.stencil_enable),
                    u32(ps && !ps->covers_pixels), u32(regs.polygon_control.cull_front),
                    u32(regs.polygon_control.cull_back), u32(regs.primitive_type),
                    !is_indexed ? 0u
                    : regs.index_buffer_type.index_type == AmdGpu::IndexType::Index16 ? 16u
                                                                                      : 32u);
    }
    if (vs.pgm_hash == ShadowVs || vs.pgm_hash == ShadowVsTextured) {
        Shadow(regs, pipeline, is_indexed, index_offset, first_vertex, memory, buffer_cache);
    }
}

void GeomStats::Shadow(const AmdGpu::Regs& regs, const GraphicsPipeline& pipeline, bool is_indexed,
                       u32 index_offset, u32 first_vertex, Core::MemoryManager& memory,
                       VideoCore::BufferCache& buffer_cache) {
    const u32 count = regs.num_indices;
    const u64 instances = regs.num_instances.NumInstances();
    const u64 total = count * instances;
    frame.shadow.Add(total);
    if (instances > 1) {
        frame.instanced.Add(total);
    }
    const bool front = regs.polygon_control.cull_front, back = regs.polygon_control.cull_back;
    ++(front && back ? frame.cull_both
       : front       ? frame.cull_front
       : back        ? frame.cull_back
                     : frame.cull_none);
    const bool short_indices = regs.index_buffer_type.index_type == AmdGpu::IndexType::Index16;
    if (is_indexed) {
        (short_indices ? frame.index16 : frame.index32).Add(total);
    }
    const auto& vs = pipeline.GetStage(Shader::SwStage::Vertex);
    const auto& fetch = pipeline.GetFetchShader();
    const auto readable = [&](VAddr address, u64 size) {
        return address && memory.IsValidGpuMapping(address, 0) &&
               memory.ClampRangeSize(address, size) == size;
    };
    const Shader::Gcn::VertexAttribute* position = nullptr;
    if (fetch) {
        for (const auto& attribute : fetch->attributes) {
            if (attribute.dest_vgpr == 4) {
                position = &attribute;
            }
        }
    }
    const auto user = vs.UserData();
    if (!position || user.size() < 12 || !is_indexed || count == 0) {
        frame.unread.Add(total);
        return;
    }
    std::array<BbGeom::Constants, 2> constants{};
    u64 hash = 0;
    for (u32 i = 0; i < 2; ++i) {
        AmdGpu::Buffer sharp;
        std::memcpy(&sharp, user.data() + 4 + 4 * i, sizeof(sharp));
        if (sharp.GetSize() < 64 || !readable(sharp.base_address, 64)) {
            frame.unread.Add(total);
            return;
        }
        std::memcpy(constants[i].data(), reinterpret_cast<const void*>(sharp.base_address), 64);
        hash = XXH3_64bits_withSeed(constants[i].data(), 64, hash);
    }
    if (!light_seen) {
        light = constants[1];
        light_seen = true;
    }
    const AmdGpu::Buffer vertices = position->GetSharp(vs);
    const u32 stride = vertices.GetStride();
    const u32 index_size = short_indices ? 2 : 4;
    const VAddr indices =
        regs.index_base_address.Address<VAddr>() + u64(index_offset) * index_size;
    const auto format = vertices.GetDataFmt();
    if ((format != AmdGpu::DataFormat::Format32_32_32 &&
         format != AmdGpu::DataFormat::Format32_32_32_32) ||
        vertices.GetNumberFmt() != AmdGpu::NumberFormat::Float || stride < 12 ||
        !readable(indices, u64(count) * index_size)) {
        frame.unread.Add(total);
        return;
    }
    u32 low = ~0u, high = 0;
    for (u32 i = 0; i < count; ++i) {
        const u32 index = short_indices ? reinterpret_cast<const u16*>(indices)[i]
                                        : reinterpret_cast<const u32*>(indices)[i];
        if (short_indices ? index == 0xFFFF : index == ~0u) {
            continue; // restart
        }
        low = std::min(low, index);
        high = std::max(high, index);
    }
    const VAddr from = vertices.base_address + u64(low + first_vertex) * stride;
    const u64 bytes = low <= high ? u64(high - low) * stride + 12 : 0;
    if (!bytes || bytes > (64u << 20) || !readable(from, bytes)) {
        frame.unread.Add(total);
        return;
    }
    if (buffer_cache.IsRegionGpuModified(from, bytes)) {
        frame.gpu_written.Add(total); // skinned on the GPU: the CPU does not see it
        return;
    }
    BbGeom::Box box{{INFINITY, INFINITY, INFINITY}, {-INFINITY, -INFINITY, -INFINITY}};
    for (u32 i = 0; i <= high - low; ++i) {
        float p[3];
        std::memcpy(p, reinterpret_cast<const void*>(from + u64(i) * stride), 12);
        for (u32 c = 0; c < 3; ++c) {
            box.low[c] = std::min(box.low[c], p[c]);
            box.high[c] = std::max(box.high[c], p[c]);
        }
    }
    const unsigned outside = BbGeom::OutsidePlanes(
        BbGeom::ShadowMatrix(constants[0], constants[1]), box,
        regs.clipper_control.clip_space == AmdGpu::ClipSpace::MinusWToW);
    if (outside & (BbGeom::Left | BbGeom::Right | BbGeom::Bottom | BbGeom::Top)) {
        frame.outside.Add(total);
    } else if (outside) {
        frame.depth_outside.Add(total);
    }
    hash = XXH3_64bits_withSeed(reinterpret_cast<const void*>(from), bytes, hash);
    hash = XXH3_64bits_withSeed(reinterpret_cast<const void*>(indices), u64(count) * index_size,
                                hash ^ from);
    if (shadow_before.contains(hash)) {
        frame.unchanged.Add(total);
    }
    shadow_now.insert(hash);
}

} // namespace Vulkan

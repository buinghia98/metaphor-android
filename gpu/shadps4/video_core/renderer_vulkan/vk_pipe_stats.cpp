// SPDX-License-Identifier: GPL-2.0-or-later
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <unordered_set>

#include "bbport_toggles.h"
#include "video_core/renderer_vulkan/vk_graphics_pipeline.h"
#include "video_core/renderer_vulkan/vk_pipe_stats.h"

namespace Vulkan::PipeStats {
namespace {

/// What can differ between two pipelines. The first two lines are of the programs, the rest is
/// state baked into the pipeline.
enum Why : u32 {
    VsCode, ///< the SPIR-V of the vertex stage differs
    FsCode,
    VsVariant, ///< another program or permutation whose SPIR-V is the same
    FsVariant,
    VertexFormats,
    Blend,
    WriteMask,
    Targets, ///< color formats, attachment count, outputs
    Topology,
    Raster, ///< polygon mode, depth clamp and clip, clip space, provoking vertex
    Samples,
    DepthFormat,
    Other, ///< nothing of the above (logic op, shader mask, patch size)
    Count,
};
constexpr const char* Names[Count] = {"vs-code", "fs-code", "vs-same-code", "fs-same-code",
                                      "vertex-formats", "blend", "write-mask", "targets",
                                      "topology", "raster", "samples", "depth-format", "other"};

struct Group {
    u64 draws = 0, same = 0, changes = 0, only_state = 0, only_variant = 0, back = 0;
    std::array<u64, Count> why{};
    std::unordered_set<const void*> frame_pipelines;
    u64 pipelines = 0;
};
std::array<Group, 2> groups; ///< 0: passes with three color targets or more, 1: the others
const GraphicsPipeline* previous = nullptr;
u64 previous_pass = ~0ULL;
u32 frame = ~0u;
u64 frames = 0;
std::chrono::steady_clock::time_point told{};

void Report() {
    for (u32 g = 0; g < 2; ++g) {
        Group& group = groups[g];
        if (!group.draws || !frames) continue;
        const double n = double(frames);
        std::printf("PipeStats %s, a frame: %.0f draws, %.0f with the pipeline of the draw before, "
                    "%.0f changes (%.0f state only, %.0f with the same code, %.0f back to one the "
                    "frame had), %.0f pipelines; differs:",
                    g ? "other passes" : "G-buffer passes", group.draws / n, group.same / n,
                    group.changes / n, group.only_state / n, group.only_variant / n,
                    group.back / n, group.pipelines / n);
        for (u32 i = 0; i < Count; ++i) {
            if (group.why[i]) std::printf(" %s %.0f", Names[i], group.why[i] / n);
        }
        std::printf("\n");
        group = {};
    }
    frames = 0;
}

} // namespace

bool On() {
    static const bool on = [] {
        const char* env = std::getenv("BB_PIPE_STATS");
        return env && env[0] == '1';
    }();
    return on;
}

void Draw(const GraphicsPipeline& pipeline, u64 pass) {
    if (const u32 now = BbStats::frame_number.load(std::memory_order_relaxed); now != frame) {
        frame = now;
        ++frames;
        for (Group& group : groups) {
            group.pipelines += group.frame_pipelines.size();
            group.frame_pipelines.clear();
        }
        if (std::chrono::steady_clock::now() - told >= std::chrono::seconds(5)) {
            told = std::chrono::steady_clock::now();
            Report();
        }
    }
    const auto& b = pipeline.GetGraphicsKey();
    Group& group = groups[b.num_color_attachments >= 3 ? 0 : 1];
    ++group.draws;
    const bool seen = !group.frame_pipelines.insert(&pipeline).second;
    const GraphicsPipeline* before = pass == previous_pass ? previous : nullptr;
    previous = &pipeline;
    previous_pass = pass;
    if (!before) return;
    if (before == &pipeline) {
        ++group.same;
        return;
    }
    ++group.changes;
    group.back += seen;
    const auto& a = before->GetGraphicsKey();
    std::array<bool, Count> differs{};
    for (const auto [stage, code, variant] :
         {std::tuple{u32(Shader::SwStage::Vertex), VsCode, VsVariant},
          std::tuple{u32(Shader::SwStage::Fragment), FsCode, FsVariant}}) {
        if (before->CodeHash(stage) != pipeline.CodeHash(stage)) {
            differs[code] = true;
        } else if (a.stage_hashes[stage] != b.stage_hashes[stage]) {
            differs[variant] = true;
        }
    }
    differs[VertexFormats] = a.vertex_buffer_formats != b.vertex_buffer_formats;
    differs[Blend] = a.blend_controls != b.blend_controls;
    differs[WriteMask] = a.write_masks != b.write_masks;
    bool color_formats = false;
    for (u32 i = 0; i < AmdGpu::NUM_COLOR_BUFFERS; ++i) {
        color_formats |=
            std::memcmp(&a.color_buffers[i], &b.color_buffers[i], sizeof(a.color_buffers[i])) != 0;
    }
    differs[Targets] = color_formats || a.num_color_attachments != b.num_color_attachments ||
                       a.mrt_mask != b.mrt_mask;
    differs[Topology] = a.prim_type != b.prim_type;
    differs[Raster] = a.polygon_mode != b.polygon_mode ||
                      a.depth_clamp_enable != b.depth_clamp_enable ||
                      a.depth_clip_enable != b.depth_clip_enable || a.clip_space != b.clip_space ||
                      a.provoking_vtx_last != b.provoking_vtx_last;
    differs[Samples] = a.num_samples != b.num_samples || a.depth_samples != b.depth_samples ||
                       a.color_samples != b.color_samples;
    differs[DepthFormat] = a.z_format != b.z_format || a.stencil_format != b.stencil_format;
    bool any = false, state = false;
    for (u32 i = 0; i < Other; ++i) {
        any |= differs[i];
        state |= differs[i] && i >= VertexFormats;
    }
    differs[Other] = !any;
    const bool code = differs[VsCode] || differs[FsCode];
    group.only_state += !code && state;
    group.only_variant += !code && !state && (differs[VsVariant] || differs[FsVariant]);
    for (u32 i = 0; i < Count; ++i) group.why[i] += differs[i];
}

} // namespace Vulkan::PipeStats

// SPDX-License-Identifier: GPL-2.0-or-later

#include "video_core/renderer_vulkan/vk_soft_census.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>

#include <fmt/format.h>

#include "bbport_toggles.h"
#include "shader_recompiler/info.h"
#include "video_core/amdgpu/liverpool.h"
#include "video_core/renderer_vulkan/vk_graphics_pipeline.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/texture_cache/texture_cache.h"

namespace Vulkan {

std::unique_ptr<SoftCensus> SoftCensus::Create(const Instance& instance, Scheduler& scheduler,
                                               VideoCore::TextureCache& texture_cache) {
    const char* trigger = std::getenv("BB_SOFT_CENSUS");
    if (!trigger || !*trigger) {
        return nullptr;
    }
    std::printf("SoftCensus: on, waiting for %s\n", trigger);
    return std::make_unique<SoftCensus>(instance, scheduler, texture_cache, trigger);
}

SoftCensus::SoftCensus(const Instance& instance_, Scheduler& scheduler_,
                       VideoCore::TextureCache& texture_cache_, std::string trigger_)
    : instance{instance_}, scheduler{scheduler_}, texture_cache{texture_cache_},
      trigger{std::move(trigger_)} {
    precise = instance.GetPhysicalDevice().getFeatures().occlusionQueryPrecise;
    const vk::QueryPoolCreateInfo info = {
        .queryType = vk::QueryType::eOcclusion,
        .queryCount = MaxDraws,
    };
    pool = Check<"create occlusion query pool">(instance.GetDevice().createQueryPoolUnique(info));
    instance.GetDevice().resetQueryPool(*pool, 0, MaxDraws);
}

void SoftCensus::NewFrame() {
    if (state == State::Recording) {
        state = State::Waiting;
        waited = 0;
    } else if (state == State::Waiting) {
        Write();
    } else if (frame % 16 == 0) {
        std::error_code ec;
        if (std::filesystem::remove(trigger, ec)) {
            lines.clear();
            draw_number = used = 0;
            instance.GetDevice().resetQueryPool(*pool, 0, MaxDraws);
            state = State::Recording;
        }
    }
}

void SoftCensus::Before(const GraphicsPipeline& pipeline, const AmdGpu::Regs& regs,
                        VideoCore::ImageId color, VideoCore::ImageId depth, u32 elements, u32 instances,
                        bool queries) {
    query_open = false;
    if (const u32 now = BbStats::frame_number.load(std::memory_order_relaxed); now != frame) {
        frame = now;
        NewFrame();
    }
    if (state != State::Recording) {
        return;
    }
    const u32 number = draw_number++; // every draw counts: a hole in the list is a draw elsewhere
    // One colour target: the scene colour after the G-buffer (whose first target has the same format).
    if (!color || pipeline.GetGraphicsKey().mrt_mask != 1) {
        return;
    }
    const auto& target = texture_cache.GetImage(color).info;
    if (target.pixel_format != vk::Format::eR16G16B16A16Sfloat || target.size.width < 1280) {
        return;
    }
    const VAddr color_address = target.guest_address;
    const VAddr depth_address = depth ? texture_cache.GetImage(depth).info.guest_address : 0;
    const auto& blend = regs.blend_control[0];
    const auto& dc = regs.depth_control;
    const auto* ps = pipeline.GetStages()[u32(Shader::SwStage::Fragment)];
    const auto& vs = pipeline.GetStage(Shader::SwStage::Vertex);
    bool reads_color = false, reads_depth = false, writes_memory = false;
    std::string textures;
    for (const auto* stage : pipeline.GetStages()) {
        if (!stage) {
            continue;
        }
        for (const auto& buffer : stage->buffers) {
            writes_memory |= !buffer.IsSpecial() && buffer.is_written;
        }
        for (const auto& image : stage->images) {
            const auto sharp = image.GetSharp(*stage);
            const VAddr address = sharp.Address();
            reads_color |= address == color_address;
            reads_depth |= depth_address && address == depth_address;
            writes_memory |= image.is_written;
            textures += fmt::format("{}x{}:{}{}{},", u32(sharp.width) + 1, u32(sharp.height) + 1,
                                    u32(sharp.GetDataFmt()), image.is_depth ? "d" : "",
                                    image.needs_native ? "n" : "");
        }
    }
    const int query = queries && used < MaxDraws ? int(used++) : -1;
    lines.push_back(
        {fmt::format(
             "{} prim {} elements {} instances {} vs {:016x} ps {:016x} blend {} {} {} {} {} {} {} sep {} "
             "mask {:x} depth {} {} {} stencil {} attach {} fragcoord {} zexport {} discard {} "
             "writes {} readscolor {} readsdepth {} tex {}",
             number, u32(regs.primitive_type), elements, instances, vs.pgm_hash, ps ? ps->pgm_hash : 0,
             u32(blend.enable), u32(blend.color_src_factor), u32(blend.color_dst_factor),
             u32(blend.color_func), u32(blend.alpha_src_factor), u32(blend.alpha_dst_factor),
             u32(blend.alpha_func), u32(blend.separate_alpha_blend), regs.color_target_mask.GetMask(0),
             u32(dc.depth_enable), u32(dc.depth_write_enable), u32(dc.depth_func),
             u32(dc.stencil_enable), u32(depth_address != 0),
             u32(ps && ps->loads.GetAny(Shader::IR::Attribute::FragCoord)),
             u32(ps && ps->stores.GetAny(Shader::IR::Attribute::Depth)), u32(ps && ps->has_discard),
             u32(writes_memory), u32(reads_color), u32(reads_depth),
             textures.empty() ? "-" : textures),
         query});
    if (query >= 0) {
        scheduler.Record([pool = *pool, query = u32(query),
                          precise = precise](vk::CommandBuffer cmdbuf) {
            cmdbuf.beginQuery(pool, query,
                              precise ? vk::QueryControlFlagBits::ePrecise : vk::QueryControlFlags{});
        });
        query_open = true;
    }
}

void SoftCensus::After() {
    if (query_open) {
        scheduler.Record([pool = *pool, query = used - 1](vk::CommandBuffer cmdbuf) {
            cmdbuf.endQuery(pool, query);
        });
        query_open = false;
    }
}

void SoftCensus::Write() {
    std::vector<u64> samples(used, 0);
    if (used) {
        const auto result = instance.GetDevice().getQueryPoolResults(
            *pool, 0, used, used * sizeof(u64), samples.data(), sizeof(u64),
            vk::QueryResultFlagBits::e64);
        if (result != vk::Result::eSuccess && ++waited < 120) {
            return; // the GPU is not there yet: asked again next frame
        }
    }
    const auto path = std::filesystem::path{trigger}.parent_path() / "soft_census.txt";
    if (FILE* f = std::fopen(path.c_str(), "w")) {
        std::fprintf(f, "# softcensus 1 precise %d draws %u\n", int(precise), draw_number);
        for (const auto& line : lines) {
            std::fprintf(f, "%s samples %lld\n", line.text.c_str(),
                         line.query >= 0 ? static_cast<long long>(samples[line.query]) : -1ll);
        }
        std::fclose(f);
        std::printf("SoftCensus: %zu draws written to %s\n", lines.size(), path.c_str());
    }
    state = State::Idle;
}

} // namespace Vulkan

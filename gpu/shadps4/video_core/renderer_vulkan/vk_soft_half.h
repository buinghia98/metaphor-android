// SPDX-License-Identifier: GPL-2.0-or-later
// bbport BB_SOFT_HALF=1 (off; 4: a quarter of the width; not for Bloodborne; docs/mt/perf.md): runs of large soft
// blended draws (smoke) after one another are drawn into a half-size target, depth tested against a half-size
// depth, and laid over the full picture by a depth-aware filter. The game's pipelines and shaders are used as
// they are: the half target's formats and the blend state give premultiplied colour and, in alpha, what the
// picture keeps (vk_soft_half_math.h).
//
// A draw is taken when its blend state, depth use and shaders allow it (Eligible), its position is proven from
// its vertex program (BbVsPosition) and its triangles cover at least BB_SOFT_HALF_TRI (4000) pixels each:
// sparks and streaks stay at full size. A run starts with a draw of BB_SOFT_HALF_START (0.5) screens and is
// taken when the same run of the frame before covered BB_SOFT_HALF_AREA (4) screens: below that the depth
// reduction and the blend-up cost more than they save. Any other draw, dispatch or command closes it.
#pragma once

#include <array>
#include <map>
#include <memory>
#include <vector>

#include <boost/container/small_vector.hpp>

#include "common/types.h"
#include "video_core/renderer_vulkan/vk_common.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/renderer_vulkan/vk_soft_half_math.h"
#include "video_core/renderer_vulkan/vk_vs_position.h"
#include "video_core/texture_cache/image.h"

namespace AmdGpu {
union Regs;
}

namespace VideoCore {
class TextureCache;
}

namespace Vulkan {

class GraphicsPipeline;
class Instance;

class SoftHalf {
public:
    static std::unique_ptr<SoftHalf> Create(const Instance& instance, Scheduler& scheduler,
                                            VideoCore::TextureCache& texture_cache);
    SoftHalf(const Instance& instance, Scheduler& scheduler, VideoCore::TextureCache& texture_cache,
             u32 factor);

    struct Draw {
        const GraphicsPipeline& pipeline;
        const AmdGpu::Regs& regs;
        VideoCore::ImageId color, depth;
        u64 index_address; ///< 0: not indexed
        u32 elements, instances, first_vertex;
        bool plain;        ///< the draw goes out as the game gave it, at the game's size
        BbVsPosition::Read read;
        void* context;
    };

    /// Recording thread, once a draw, before its render pass: whether it goes into the half target.
    bool Decide(const Draw& draw);
    /// The half pass of a run is running.
    [[nodiscard]] bool Open() const {
        return open;
    }
    /// Before the dynamic state of a taken draw: makes the half target of the run, if it has none, from the
    /// full-size pass `full`. False: the pass cannot be stood in for (the draw goes there).
    bool Prepare(const RenderState& full);
    [[nodiscard]] const RenderState& Half() const {
        return half_state;
    }
    /// After a taken draw.
    void Drawn() {
        open = true;
    }
    /// Ends the pass of the run that is running; the scheduler's pass end lays it over the full picture.
    void Close();
    /// The scheduler ended a render pass (its hook): the run's, when one is open.
    void Compose();
    void Break() {
        Close();
        gate.End();
        taken_run = false;
    }
    [[nodiscard]] float Scale() const {
        return 1.0f / float(factor);
    }

private:
    enum Reject : u32 { Blend, Depth, Shader, Position, Triangles, Pass, NumRejects };
    struct Target {
        VideoCore::UniqueImage color, depth;
        vk::UniqueImageView color_view, depth_view, depth_sample;
        u32 width = 0, height = 0;
    };

    bool Eligible(const Draw& draw, float& screens, SoftHalfMath::Box& box);
    void NewFrame();
    Target& Make(u32 width, u32 height, vk::Format depth_format);
    vk::ImageView DepthSample(VideoCore::ImageId id);
    void CreatePipelines(vk::Format depth_format);

    const Instance& instance;
    Scheduler& scheduler;
    VideoCore::TextureCache& texture_cache;
    const u32 factor;
    float least_area, start_area, least_triangle;

    vk::UniqueDescriptorSetLayout depth_layout, up_layout;
    vk::UniquePipelineLayout depth_pipeline_layout, up_pipeline_layout;
    vk::UniquePipeline depth_pipeline, up_pipeline;
    vk::Format depth_format = vk::Format::eUndefined;

    std::map<std::pair<u32, u32>, Target> targets;
    std::map<u64, vk::UniqueImageView> depth_samples; ///< by the image's uid
    std::map<u64, std::unique_ptr<std::vector<Shader::Gcn::GcnInst>>> programs;

    SoftHalfMath::RunGate gate;
    bool taken_run = false, open = false;
    Target* target = nullptr;
    RenderState half_state{};
    // The full pass of the run.
    vk::ImageView full_color_view{}, full_depth_sample{};
    vk::Image full_depth_image{};
    vk::ImageLayout full_color_layout{}, full_depth_layout{};
    u32 full_width = 0, full_height = 0;
    SoftHalfMath::Box box, pending_box; ///< of the run's draws and of the one decided on, pixels
    VideoCore::ImageId next_color{}, next_depth{};
    u32 open_color = 0, open_depth = 0;
    u64 frame = 0;

    // Counters since the last line.
    u64 frames = 0, runs = 0, draws = 0, below = 0;
    double screens_taken = 0;
    std::array<u64, NumRejects> rejected{};
};

} // namespace Vulkan

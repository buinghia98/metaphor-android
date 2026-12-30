// SPDX-License-Identifier: GPL-2.0-or-later
// bbport BB_SOFT_CENSUS=<trigger file> (diagnostics, off): what the draws over the full-size scene colour are,
// for deciding whether soft blended ones (smoke) can be drawn at half size (docs/mt/perf.md). Once the file
// appears, one frame's draws into a RGBA16F target at least 1280 wide are listed with their blending, depth
// use, textures and the samples each covered (an occlusion query), into soft_census.txt beside the trigger.
// tools/mt/soft_report.py reads it. Unset: the callers test one null pointer.
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "common/types.h"
#include "video_core/renderer_vulkan/vk_common.h"
#include "video_core/texture_cache/types.h"

namespace AmdGpu {
union Regs;
}

namespace VideoCore {
class TextureCache;
}

namespace Vulkan {

class GraphicsPipeline;
class Instance;
class Scheduler;

class SoftCensus {
public:
    /// Null unless BB_SOFT_CENSUS is set.
    static std::unique_ptr<SoftCensus> Create(const Instance& instance, Scheduler& scheduler,
                                              VideoCore::TextureCache& texture_cache);
    SoftCensus(const Instance& instance, Scheduler& scheduler, VideoCore::TextureCache& texture_cache,
               std::string trigger);

    /// Recording thread, inside the draw's render pass, just before its draw command. `queries`: false
    /// while the game's own occlusion queries are translated (they cannot be nested).
    void Before(const GraphicsPipeline& pipeline, const AmdGpu::Regs& regs, VideoCore::ImageId color,
                VideoCore::ImageId depth, u32 elements, u32 instances, bool queries);
    /// Just after the draw command.
    void After();

private:
    void NewFrame();
    void Write();

    static constexpr u32 MaxDraws = 1024;
    enum class State { Idle, Recording, Waiting };

    const Instance& instance;
    Scheduler& scheduler;
    VideoCore::TextureCache& texture_cache;
    std::string trigger;
    vk::UniqueQueryPool pool;
    bool precise = false;
    State state = State::Idle;
    u32 frame = 0, draw_number = 0, used = 0, waited = 0;
    bool query_open = false;
    struct Line {
        std::string text;
        int query;
    };
    std::vector<Line> lines;
};

} // namespace Vulkan

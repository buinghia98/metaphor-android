// SPDX-License-Identifier: GPL-2.0-or-later
// PORT-PAD3 The words floating in Metaphor's world and its speech bubbles in a layer of their own: neither the upscaler
// (SGSR 1) nor Native FG sees them. It has 1920x1080 points, without an upscaler as many as the frame is drawn with. Off unless graphics.state native_fg_world=1 or BB_NATIVE_FG_WORLD=1.
//
// The game draws them last into the finished scene, after its colour table and before its SMAA, tested against the
// scene's depth. Such a draw takes a pipeline that is blended as a layer is (PipelineCache::WorldDraw) and goes into the
// layer, against a depth of the layer's own, enlarged once from the scene's. After the upscale, before the game's tint,
// the layer is put over the picture (After).
//
// The thread that chooses pipelines opens and shuts this stretch of the frame; the pipeline says what a draw is. Should
// the stretch not end with SMAA, or a draw in it be of another kind, the layer goes into the small picture at once
// (Flush), and what follows is drawn there by the game's own pipelines: no word is missing or there twice.
//
// For the generated frame each word is drawn once more, by the same pipeline, with the matrix of the place half-way since
// the last real frame (world_between.h; native_fg_world_move). Both go into one target of twice the height, this frame's
// above, so that no pass is cut; Compose makes two pictures of it. The half-way words are tested against this frame's
// depth: where the scene hides one, the edge is the real frame's.
#pragma once

#include <array>
#include <chrono>
#include "common/types.h"
#include "video_core/renderer_vulkan/scene_resolution.h"
#include "video_core/renderer_vulkan/upscale/title_scene.h"
#include "video_core/renderer_vulkan/upscale/world_between.h"
#include "video_core/renderer_vulkan/vk_common.h"
#include "video_core/texture_cache/image.h"

namespace VideoCore {
class TextureCache;
}

namespace Vulkan {

class Instance;
class Runtime;
class Scheduler;
class SceneTargets;
class TitleUpscaler;
struct RenderState;

class WorldLayer {
public:
    static constexpr u32 Kind = 3; ///< GraphicsPipelineKey motion_vectors of a draw into the layer
    static constexpr u64 ColorTable = 0x8c80d7d3; ///< the last pass over the scene before the words

    /// The samples a pixel of the layer the next frames draw their words into (1 or 4); 0: into the scene, as the game
    /// does. Any thread.
    [[nodiscard]] static u32 Live() noexcept;

    WorldLayer(const Instance& instance, Scheduler& scheduler, VideoCore::TextureCache& texture_cache, Runtime& runtime,
               SceneTargets& scene_targets, TitleUpscaler& upscaler);
    ~WorldLayer();

    /// The upscaler's frame has begun.
    void FrameStart();
    /// A draw whose targets are resolved, before the upscaler hears of it. `samples`: its pipeline draws into the
    /// layer, with so many; 0: it does not.
    void Before(const Scene::Draw& draw, VideoCore::ImageId color, VideoCore::ImageId depth, u32 samples);
    /// The same draw, after the upscaler and Native FG. `writes`: it changes its colour target.
    void After(const Scene::Draw& draw, bool writes);
    /// The layer in place of the draw's targets.
    void Attach(RenderState& state) const;
    /// The points of one picture in that target, and how many lie there one below the other (1 or 2).
    [[nodiscard]] SceneResolution::Size Size() const noexcept {
        return size;
    }
    [[nodiscard]] u32 Rows() const noexcept {
        return rows;
    }
    /// With two: the first constant buffer of a word just drawn, for the same draw in the lower one. Its matrix is
    /// written over; left as it is where the place is not known.
    void Move(u64 vs_hash, u64 ps_hash, u32 elements, float* constants, u32 count);

    /// What Native FG has to know when it takes the picture without interface.
    struct ForGenerator {
        vk::ImageView layer;   ///< to be put over that picture; null: nothing
        vk::ImageView swapped; ///< the same with red and blue changed over
        bool apart = false;    ///< no word of this frame is in the scene
        vk::ImageView between, between_swapped; ///< the layer half-way since the last frame; null: `layer` stands for it
    };
    [[nodiscard]] ForGenerator Taken() const noexcept;

private:
    enum class Stage { Empty, Open, Waits };
    struct Target {
        VideoCore::UniqueImage image;
        vk::UniqueImageView view;
    };
    void Make(Target& target, vk::Format format, u32 samples, u32 high, vk::ImageUsageFlags usage, vk::ImageAspectFlags aspect);
    void Ensure(vk::Format depth_format, u32 samples);
    void Open(VideoCore::ImageId color, VideoCore::ImageId depth, u32 samples);
    void Flush();
    void Compose(VideoCore::ImageId id, bool for_generator);
    [[nodiscard]] vk::UniqueImageView Swapped(const Target& target) const;
    void Report();

    const Instance& instance;
    vk::Device device;
    Scheduler& scheduler;
    VideoCore::TextureCache& texture_cache;
    Runtime& runtime;
    SceneTargets& scene_targets;
    TitleUpscaler& upscaler;

    vk::UniqueDescriptorSetLayout set_layout;
    vk::UniquePipelineLayout layout;
    vk::UniquePipeline pipeline;
    vk::UniqueSampler linear;
    Target layer, layer4, depth_own, depth4; ///< the layer; with four samples; their depths
    Target between, tall; ///< the layer half-way; what both are drawn into with one sample (with four: layer4)
    vk::UniqueImageView swapped, between_swapped;
    u32 rows = 1, made_rows = 1;
    WorldBetween places;
    bool afterwards = false; ///< this frame's words come after the upscale (TitleUpscaler::WordsAfterwards)
    u32 moved[3]{}, unknown_programs = 0; ///< by WorldBetween::How; since the last line in the log
    float most_moved = 0.0f;
    u64 frame_count = 0;
    vk::Format depth_format{};
    SceneResolution::Size size{}, made{}; ///< of this frame's layer; of the pictures there are

    Stage stage = Stage::Empty;
    u32 drawn_samples = 1;
    VideoCore::ImageId scene{}, picture{}; ///< what the game draws the words into; SMAA's target
    bool on_now = false, refused = false;  ///< this frame may use the layer; it was said that there is no cache for it
    u32 faults = 0, held = 0, rest = 120, resting = 0;
    bool table = false, window = false;    ///< this frame has had the colour table; and not yet what follows the words
    u32 in_scene = 0;                      ///< draws in the window that went into the scene

    std::chrono::steady_clock::time_point told{};
    u32 frames = 0, with = 0, draws = 0, left = 0, flushed = 0, lost = 0, no_table = 0, unknown_told = 0;
};

} // namespace Vulkan

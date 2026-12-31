// SPDX-License-Identifier: GPL-2.0-or-later
// Upscaling for a title described by a Scene::TitleScene: the rasterizer's hooks, the reduced
// scene targets, jitter, the moment of the upscale and the write back into the game's scene
// color, before its tone mapping, anti-aliasing and HUD, which run at the guest's own size.
// Settings: upscaler (off, taa = TAAU here, fsr3, gsr2), preset (render scale), sharpness, all
// live. Until the title is recognised nothing is changed.
#pragma once

#include <array>
#include <atomic>
#include <memory>
#include "common/types.h"
#include "video_core/renderer_vulkan/scene_resolution.h"
#include "video_core/renderer_vulkan/upscale/title_scene.h"
#include "video_core/renderer_vulkan/upscale/vk_recorder.h"
#include "video_core/renderer_vulkan/upscale/vk_upscale_core.h"
#include "video_core/renderer_vulkan/vk_common.h"
#include "video_core/texture_cache/image.h"

namespace VideoCore {
class TextureCache;
}
namespace Shader {
struct Info;
}

namespace Vulkan {

class Instance;
class Scheduler;
class Runtime;
class SceneTargets;

class ObjectMotion;
class NativeFg;
class TitleUpscaler {
public:
    /// PORT-PAD3: takes each upscaled frame's depth and vectors (upscale/vk_native_fg.h).
    void SetNativeFg(NativeFg* generator) noexcept {
        native_fg = generator;
    }
    /// The G-buffer's own motion vectors (BB_SCENE_OBJECT_MOTION=1); off: the camera's alone.
    void SetObjectMotion(ObjectMotion* motion) noexcept {
        object_motion = motion;
    }
    void NoteObjectMotion(u64 moving, u64 drawn) noexcept {
        motion_moving = moving;
        motion_drawn = drawn;
    }
    TitleUpscaler(const Instance& instance, Scheduler& scheduler,
                  VideoCore::TextureCache& texture_cache, Runtime& runtime,
                  SceneTargets& scene_targets, std::unique_ptr<Scene::TitleScene> scene);
    ~TitleUpscaler();

    /// A draw whose targets are resolved and whose textures are not yet bound. `ps` may be null.
    void OnDraw(const Scene::Draw& draw, const Shader::Info* ps, VideoCore::ImageId color,
                VideoCore::ImageId depth);
    void OnConstants(const float* data, size_t bytes);
    /// The viewport offset of the last OnDraw's geometry, render pixels.
    [[nodiscard]] std::array<float, 2> Jitter() const noexcept {
        return draw_jitter;
    }
    /// Scene passes are drawn into the reduced targets.
    [[nodiscard]] bool RasterScaling() const noexcept;
    /// What is drawn now is drawn at the output's size, below 1080p (bbport_output.h): the whole frame without an
    /// upscaler, what follows the scene with one.
    /// No upscaler is chosen.
    [[nodiscard]] bool Off() const noexcept {
        return mode == 0; // BbSettings::UpscalerOff
    }
    [[nodiscard]] bool DrawnSmall() const noexcept {
        return whole_frame || after_small;
    }
    /// This frame's picture has been upscaled from a smaller one (never at the native size).
    [[nodiscard]] bool UpscaledFromSmaller() const noexcept;
    /// This frame's scene has begun.
    [[nodiscard]] bool SceneStarted() const noexcept {
        return scene_started;
    }
    /// Between the scene's end and the next scene's start (see Scene::SceneSpan).
    [[nodiscard]] bool AfterSceneEnd() const noexcept {
        return span.ended;
    }
    [[nodiscard]] float MipBias() const;
    /// PORT-PAD3: the camera motion pass is wanted also with SGSR 1, which needs none itself (frame generation).
    void WantMotion(bool on) noexcept {
        want_motion.store(on, std::memory_order_relaxed);
    }
    /// PORT-PAD3: the size the game's SMAA is drawn at when it is not its own; else empty.
    [[nodiscard]] SceneResolution::Size SmaaSize() const;
    /// PORT-PAD3: whether SMAA, drawn at SmaaSize(), samples what it drew at that size (bbport_live.h smaa_small).
    [[nodiscard]] bool SmaaReadsSmall() const;
    /// The display pass: a frame ends.
    void OnFrameStart();
    /// PORT-PAD3, for vk_world_layer.h. This frame's picture is to be taken after the game's SMAA: by SGSR 1, to 1920x1080, or
    /// by Native FG without an upscaler, at the size the frame is drawn at.
    [[nodiscard]] bool SmaaFirst() const;
    /// And the tone mapping has been drawn, SMAA not yet.
    [[nodiscard]] bool WaitsForSmaa() const {
        return SmaaFirst() && !done && tone_output && !blend_drawn;
    }
    /// The other way: an upscaler with a history (or TAA) that has done its work before the words are drawn, as it had last
    /// frame. They then go over its picture at the full size, and nothing of them is in what it keeps.
    [[nodiscard]] bool WordsAfterwards() const;
    /// The words of the world are not in this frame's scene, nor their vectors.
    void WordsApart(bool apart) noexcept {
        words_apart = apart;
    }
    /// A colour picture of the game's, to be written by a compute pass.
    [[nodiscard]] vk::ImageView StorageView(VideoCore::ImageId id);
    /// PORT-PAD3: the frame's scene has ended. Unlike AfterSceneEnd(), a later pass with three targets and a depth
    /// buffer (the game has one after the tone mapping) does not take it back.
    [[nodiscard]] bool SceneDone() const noexcept {
        return done;
    }

private:
    /// At the scene's end: `ps` is the tone mapping's shader and its input is upscaled; null: its output
    /// `tone_output`, drawn at the render size, is (AfterTone).
    void Run(const Shader::Info* ps, VideoCore::ImageId tone_output);
    /// Whether the upscale waits for the tone mapping: on unless graphics.state scene_after_tone=0, BB_SCENE_AFTER_TONE=0,
    /// and its target is a picture that can be drawn reduced and written back.
    bool AfterTone(VideoCore::ImageId output);
    /// The picture the scene-ending pass loads texel by texel: what the write back needs to write
    /// it at the output size (scene_write.comp). BB_SCENE_MASK=0: left as the reduced one.
    struct MaskViews {
        vk::ImageView reduced, full; ///< null: nothing to write
        vk::Image reduced_image{};   ///< for recordings
    };
    MaskViews PrepareMask(const Shader::Info& ps);
    /// PORT-PAD3 SGSR 1 (host_shaders/sgsr1.comp): the reduced picture `in.color` straight into the game's.
    void WriteSgsr1(const UpscaleCore::Inputs& in, VideoCore::ImageId scene_color, bool into_shown);
    void Record(const UpscaleCore::Inputs& in, const UpscaleCore::Output& out, vk::Image mask,
                vk::Image written);
    void Snapshot();
    bool RecordReactive(vk::Image color, vk::ImageView& mask);
    VideoCore::ImageId SceneColorOf(const Shader::Info& ps);
    vk::ImageView View(VideoCore::ImageId id, vk::Format format, vk::ImageAspectFlags aspect);
    void Ensure(u32 width, u32 height);

    const Instance& instance;
    Scheduler& scheduler;
    VideoCore::TextureCache& texture_cache;
    Runtime& runtime;
    SceneTargets& scene_targets;
    std::unique_ptr<Scene::TitleScene> scene;
    std::unique_ptr<UpscaleCore> core;

    Scene::Draw current_draw{};
    Scene::SceneSpan span;
    VideoCore::ImageId depth_id{}, color_id{};
    Scene::Camera previous_camera;
    std::array<float, 2> jitter{}, draw_jitter{};
    u32 jitter_index = 0;
    u32 jittered = 0, resets = 0, upscales = 0; ///< BB_SCENE_LOG's line
    u32 mask_pictures = 0;                      ///< mask pictures rewritten (same line)
    ObjectMotion* object_motion = nullptr;
    NativeFg* native_fg = nullptr; ///< PORT-PAD3
    u64 motion_moving = 0, motion_drawn = 0; ///< last frame's draws with a history, and all
    s64 told_ns = 0;
    int mode = 0, preset = 0, view_mode = 0;
    bool active = false, scene_started = false, done = false, reset = true, dispatched = false;
    VideoCore::ImageId tone_output{}; ///< AfterTone: the tone mapping is being drawn, the upscale follows it
    // PORT-PAD3 SGSR 1 after the game's SMAA: tone_output waits for that pass, whose picture takes its place.
    bool blend_drawn = false; ///< the SMAA blend pass is being drawn into tone_output
    bool blend_seen = false;  ///< this frame has had that pass after the scene's end
    bool blend_known = false; ///< and the last one
    bool blend_late = false;  ///< the last one's came after the upscale
    bool blend_unfit = false; ///< that pass's target cannot be drawn reduced and written back
    bool words_apart = false; ///< vk_world_layer.h
    bool took_blend = false;  ///< the picture upscaled last was that pass's
    std::atomic<bool> want_motion{false};
    vk::UniqueDescriptorSetLayout sgsr_layout;
    vk::UniquePipelineLayout sgsr_pipeline_layout;
    vk::UniquePipeline sgsr_pipeline;
    vk::UniqueSampler sgsr_sampler;
    bool upscaled_tone = false;       ///< what the history holds: after tone mapping, or before
    bool watching = false;    ///< PORT-PAD3 no upscaler, but Native FG wants the scene's end, depth and motion (Plan::watch)
    bool whole_frame = false; ///< no upscaler at work, the output below 1080p
    bool after_small = false; ///< past the upscale, the output below 1080p
    bool taa = false;          ///< temporal anti-aliasing at the drawn size, no upscaler
    u32 taa_waited = 0;        ///< frames TAA was chosen and could not work
    bool taa_told = false;
    bool taa_unfit = false; ///< the tone mapping's target is not one TAA can take
    bool from_smaller = false; ///< this frame's scene was drawn reduced
    float frame_ms = 16.6f;
    s64 last_frame_ns = 0;

    struct ViewEntry {
        u64 uid = 0;
        vk::Image image;
        vk::Format format{};
        vk::UniqueImageView view;
    };
    std::array<ViewEntry, 8> views;
    u32 next_view = 0;

    // Reactive mask (setting `reactive`): the color before the transparents, and now.
    VideoCore::UniqueImage opaque, after, mask;
    vk::UniqueImageView opaque_view, after_view, mask_view;
    u32 mask_width = 0, mask_height = 0;
    bool snapshot_taken = false;
    vk::UniqueDescriptorSetLayout reactive_layout, write_layout;
    vk::UniquePipelineLayout reactive_pipeline_layout, write_pipeline_layout;
    vk::UniquePipeline reactive_pipeline, write_pipeline;
    vk::UniqueDescriptorSetLayout sides_layout;
    vk::UniquePipelineLayout sides_pipeline_layout;
    vk::UniquePipeline sides_pipeline;
    /// Where the mask differs around a texel (render size), and a 1x1 picture for bindings unused.
    VideoCore::UniqueImage differs, unused;
    vk::UniqueImageView differs_view, unused_view;
    u32 differs_width = 0, differs_height = 0;
    /// The mask step's coverage of this frame and the last (scene_write.comp), output size.
    std::array<VideoCore::UniqueImage, 2> cover;
    std::array<vk::UniqueImageView, 2> cover_view;
    u32 cover_width = 0, cover_height = 0, cover_count = 0;
    std::unique_ptr<UpscaleRecorder> recorder; ///< made with the first upscaled frame
};

} // namespace Vulkan

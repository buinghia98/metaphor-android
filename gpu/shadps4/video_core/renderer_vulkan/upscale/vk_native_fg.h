// SPDX-License-Identifier: GPL-2.0-or-later
// PORT-PAD3 Native FG: one generated frame between two real ones, from the scene's depth and motion vectors
// (BananaNative's motion-vector frame generator, MIT, c7da780f; its shaders are in host_shaders/nfg). The host side
// is written anew. Off unless BB_NATIVE_FG=1 or graphics.state native_fg=1; never together with Bloodframe.
//
// A frame's steps, all in the draw scheduler's order on the one graphics queue, so that two sets of pictures
// (this frame's and the last one's) are enough however many frames are in flight:
//   OnScene  with the upscale (TitleUpscaler::Run): depth, vectors, depth edges, at the render size
//   OnDraw   before the first interface draw after the scene: the picture without interface
//            or, with the interface as a layer (native_fg_layer): the picture before the game's tint; from there on the
//            draws themselves fill the layer (PipelineCache::FillsLayer, AttachLayer) and the tint's pair (TintTarget)
//   Generate after the finished frame (Presenter::PrepareFrame): the interface apart, then the frame between
// Any step missing or not trusted: no generated frame, the real one is shown alone.
#pragma once

#include <memory>
#include "bbport_ui2d.h"
#include "common/types.h"
#include "video_core/renderer_vulkan/upscale/title_scene.h"
#include "video_core/renderer_vulkan/upscale/vk_world_layer.h"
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
struct RenderState;

class NativeFg {
public:
    /// What a draw after the scene is to the interface's layer.
    enum class LayerDraw {
        Other,   ///< none that a layer can hold, or not known
        Fills,   ///< its pipeline writes the layer too
        Tint,    ///< the game's tint of the whole picture
        Nothing, ///< no colour comes of it (a mask set back to nothing): `color` may be an earlier draw's
        Late,    ///< the layer could hold it, but its pipeline was chosen before there was one
    };
    /// Interface draws take the pipelines that fill the layer (the thread that chooses pipelines).
    [[nodiscard]] static bool LayersLive() noexcept;
    /// The layer as the draw's second target.
    void AttachLayer(RenderState& state);
    /// The last OnDraw's draw is a tint: it is drawn again into the two small pictures of TintTarget.
    [[nodiscard]] bool TakeTint() noexcept;
    [[nodiscard]] RenderState TintTarget(bool white) const;
    /// The last OnDraw's draw ends this frame's layer, and its state is wanted for the log.
    [[nodiscard]] bool TakeUnknown() noexcept;

    NativeFg(const Instance& instance, Scheduler& scheduler, VideoCore::TextureCache& texture_cache,
             Runtime& runtime, SceneTargets& scene_targets);
    ~NativeFg();

    /// Chosen by the player (any thread).
    [[nodiscard]] static bool Wanted() noexcept;
    /// What the presenting thread wants from the next frames (its pacer, one frame behind): `feed` the history
    /// goes on, `generate` a frame between is wanted.
    static void Publish(bool feed, bool generate) noexcept;

    /// The most of the presenter's frames out at once while frames are generated (BB_NATIVE_FG_FRAMES, 3).
    /// graphics.state native_fg_figure, BB_NATIVE_FG_FIGURE: scene_motion.comp marks what moves by itself, and the
    /// generated frame keeps it apart from what is behind it. Any thread.
    [[nodiscard]] static bool Figures() noexcept;
    [[nodiscard]] static u32 FramesCap() noexcept;
    /// graphics.state native_fg_drain, BB_NATIVE_FG_DRAIN (BbFramegen::Drain).
    [[nodiscard]] static int Drain() noexcept;
    /// The debug view that puts the generated frame in the real one's place too.
    [[nodiscard]] static bool WritesReal() noexcept;

    struct SceneInputs {
        vk::ImageView depth;  ///< depth aspect (or R32F: with the scene's words in it), render size, General
        vk::ImageView motion; ///< RG16F, previous minus current in render pixels, jitter left out; null: none
        u32 width = 0, height = 0;
        bool reversed = false; ///< the nearer surface has the larger depth
        bool cut = false;      ///< the last frame says nothing about this one
    };
    void OnScene(const SceneInputs& in);
    /// A word in the scene drawn with vectors (ObjectMotion::WordsWanted): counted for the log.
    void NoteWord() noexcept;
    /// A tint known by its number of indices alone: counted for the log.
    void NoteGrid() noexcept;
    /// A draw whose targets are resolved. `after_scene`: the scene has ended; `interface`: a 2D draw.
    /// `swapped`: red and blue are changed over in its target.
    /// `box`: what an interface draw covers of 1920x1080, when it is known.
    void OnDraw(const Scene::Draw& draw, VideoCore::ImageId color, bool after_scene, bool interface,
                const BbUi2D::Box& box, LayerDraw layer = LayerDraw::Other, bool swapped = false);
    /// A draw into a full-size half float picture, before its OnDraw: the last one is what the frame is made of.
    void NotePicture(VideoCore::ImageId id, bool swapped) noexcept;
    /// A compute pass of the game writes the picture at this guest address.
    void NoteWrite(u64 address);
    /// The world's words in a layer of their own (vk_world_layer.h), as it is before this OnDraw.
    void SetWorld(const WorldLayer::ForGenerator& world) noexcept;
    /// The generated frame is made with layers (native_fg_layer), so with that one too.
    [[nodiscard]] static bool TakesLayers() noexcept;
    /// Whether OnDraw has a use for an interface draw's box now.
    [[nodiscard]] bool WantsBox() const noexcept;
    /// `real`, the finished frame (General, sampled), into `to` (undefined content, transfer destination; left in
    /// General): the frame between the last one and it. False: nothing was recorded into `to`.
    /// Ends this frame's collection in any case. `recorded`: commands were recorded.
    bool Generate(vk::Image real, vk::ImageView real_view, vk::Format format, u32 width, u32 height,
                  vk::Image to, bool& recorded);

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

} // namespace Vulkan

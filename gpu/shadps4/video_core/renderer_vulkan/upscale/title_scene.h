// SPDX-License-Identifier: GPL-2.0-or-later
// What a title has to tell the scene upscaler (vk_title_upscaler): which targets are the scene,
// where it ends and the HUD begins, the camera, what may be jittered. Implementations recognise
// these by properties of passes and shaders, never by guest addresses, and report `Certain()`
// only when everything is found; without that the frame is left as the game draws it.
// Bloodborne does not use this: it keeps its own path (vk_temporal_upscaler).
#pragma once

#include <cstddef>
#include <cstdint>
#include "video_core/renderer_vulkan/upscale/scene_math.h"

namespace Vulkan::Scene {

/// One draw as the rasterizer sees it.
struct Draw {
    uint64_t vs_hash = 0, ps_hash = 0;
    uint32_t color_targets = 0; ///< bound color targets
    uint32_t elements = 0, instances = 1;
    uint64_t depth_id = 0;      ///< 0: no depth target
    uint64_t color_id = 0;      ///< the first color target, 0: none
    uint32_t width = 0, height = 0; ///< of the depth target, else the color target
    uint32_t color_format = 0;  ///< VkFormat of the first color target
    bool depth_write = false, blend = false;
    DepthMapping depth_mapping;
    float viewport_x_sign = 1.0f, viewport_y_sign = 1.0f;

    [[nodiscard]] bool Geometry() const { return elements > 6 || instances > 1; }
};

struct FrameInfo {
    Camera camera;          ///< this frame's; invalid without one
    DepthMapping depth_mapping;
    uint64_t depth_id = 0;  ///< scene depth
    uint64_t color_id = 0;  ///< last color target drawn with the scene depth
    float x_sign = 1.0f, y_sign = 1.0f; ///< NDC to window, signs of the viewport's scales
    float exposure = 1.0f;  ///< the scene color's pre-exposure
};

/// bbport: the stretch of a frame from the scene's end (where the upscale writes the full-size
/// scene back) to the next scene's start. Everything in it works at the native size. Kept apart
/// from the frame boundary, which is only a guess made from the draws into display buffers.
struct SceneSpan {
    bool ended = false;
    /// The scene depth was written by geometry this frame while the scene was not yet open: the
    /// colour passes would test it at another size (diagnostics).
    bool depth_before = false;

    void SceneEnd() {
        ended = true;
    }
    /// A draw into `color_targets` targets of width x height with a depth buffer: the next scene.
    void Draw(std::uint32_t color_targets, bool depth, std::uint32_t width, std::uint32_t height,
              std::uint32_t full_width, std::uint32_t full_height) {
        if (color_targets >= 3 && depth && width == full_width && height == full_height) {
            ended = false;
        }
    }
    /// A depth pre-pass opens the scene too: geometry that writes the depth the scene used last
    /// frame (`scene_depth`, 0 before one is known) with no color target, after a frame's start
    /// (`upscaled` false). Without it the pre-pass was drawn at the native size and the color passes,
    /// reduced, tested against its depth taken down: points half a pixel off, lost in dots or whole
    /// (figures went dark in a scene that has no 3-target draw before its pre-pass). A shadow map
    /// is another image and another size; after the upscale of a frame nothing is opened.
    void Prepass(const struct Draw& d, std::uint64_t scene_depth, std::uint32_t full_width,
                 std::uint32_t full_height, bool upscaled) {
        if (!upscaled && PrepassDraw(d, scene_depth, full_width, full_height)) {
            ended = false;
        }
    }
    static bool PrepassDraw(const struct Draw& d, std::uint64_t scene_depth, std::uint32_t full_width,
                            std::uint32_t full_height) {
        return d.color_targets == 0 && d.depth_write && d.Geometry() && scene_depth != 0 &&
               d.depth_id == scene_depth && d.width == full_width && d.height == full_height;
    }
};

class TitleScene {
public:
    virtual ~TitleScene() = default;
    virtual const char* Name() const = 0;
    virtual void OnDraw(const Draw&) = 0;
    /// A constant buffer bound by a draw that uses the scene depth.
    virtual void OnConstants(const float* data, size_t bytes, const Draw&) = 0;
    /// Whether this draw is the first after the scene: the scene color it reads is complete
    /// and nothing drawn from here on belongs to the upscaler's input.
    virtual bool IsSceneEnd(const Draw&) = 0;
    /// Whether this draw's geometry is shifted by the frame's jitter.
    virtual bool Jitters(const Draw&) const = 0;
    /// A transparent draw over the scene (for the reactive mask).
    virtual bool IsBlendedScene(const Draw&) const = 0;
    virtual const FrameInfo& Frame() const = 0;
    /// Everything needed was found in each of the last frames.
    virtual bool Certain() const = 0;
    /// The display pass: a frame ends.
    virtual void EndFrame() = 0;
};

} // namespace Vulkan::Scene

// SPDX-License-Identifier: GPL-2.0-or-later
// The general part of scene upscaling: camera motion, TAAU, FSR 3.1, GSR 2, sharpening and the
// debug views, from a scene color and depth of the render size to a picture of the output size.
// It knows nothing of the game: what it needs comes in Inputs.
#pragma once

#include <array>
#include <memory>
#include "common/types.h"
#include "video_core/renderer_vulkan/upscale/scene_math.h"
#include "video_core/renderer_vulkan/vk_common.h"
#include "video_core/texture_cache/image.h"

struct FfxVkPortableUpscaleContext;

namespace Vulkan {

class Instance;
class Scheduler;
class GsrUpscaler;

class UpscaleCore {
public:
    /// PORT-PAD3 MotionOnly: the camera motion pass alone (Output::view stays null); the caller upscales itself.
    enum class Mode { Taau, Fsr3, Gsr2, MotionOnly };

    struct Inputs {
        Mode mode = Mode::Taau;
        /// Scene color (linear HDR) and depth of the render size, in General layout.
        vk::Image color_image, depth_image;
        vk::ImageView color, depth;
        vk::Format color_format{}, depth_format{};
        vk::ImageUsageFlags color_usage, depth_usage;
        u32 width = 0, height = 0, out_width = 0, out_height = 0;
        vk::ImageView reactive{};  ///< R8, render size; null without
        vk::Image reactive_image{};
        Scene::Mat4 reproject = Scene::Identity(); ///< Scene::Reprojection
        Scene::Mat4 projection = Scene::Identity();
        Scene::DepthMapping depth_mapping;
        std::array<float, 2> ndc_sign{1.0f, 1.0f};
        std::array<float, 2> jitter{};  ///< render pixels, the viewport's shift
        float frame_ms = 16.6f, sharpness = 0.0f;
        float pre_exposure = 1.0f; ///< of the scene color (FSR 3.1)
        u32 view = 0; ///< debug view: 0 none, 1 motion, 2 revealed/locks, 3 distance
        bool reset = false, camera_still = false;
        /// Look for what moved by itself (scene_moved.comp) and give its place no history.
        bool moved_guard = false;
        /// The G-buffer's motion vectors of what moves (RGBA32F, render size: previous minus
        /// current in pixels, valid, depth); null: the camera's motion alone.
        bool words = false; ///< PORT-PAD3: object_motion holds words (ObjectMotion::WordsWanted)
        vk::ImageView object_motion{};
        /// TAA: the output is the render size (taau.comp's narrower filter and stricter reveal).
        bool taa = false;
        /// The caller's write back sharpens: Output::sharpness then says how much.
        bool sharpen_in_write = false;
    };

    /// The result: an RGBA16F image of the output size in General layout.
    struct Output {
        vk::Image image;
        vk::ImageView view;
        float sharpness = 0.0f; ///< still to be applied (Inputs::sharpen_in_write)
        vk::Image motion, distance; ///< what the upscaler was given (General), for recordings
        vk::ImageView motion_view;  ///< and for the mask step's coverage
        vk::ImageView depth_view;   ///< PORT-PAD3: with Inputs::words and forward depth, the depth with the words in it
    };

    UpscaleCore(const Instance& instance, Scheduler& scheduler);
    ~UpscaleCore();

    /// Records into the scheduler's command buffer (which it may replace: fetch it again
    /// afterwards). False when the mode cannot run (then `Mode::Taau` can).
    bool Record(const Inputs& in, Output& out);

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

} // namespace Vulkan

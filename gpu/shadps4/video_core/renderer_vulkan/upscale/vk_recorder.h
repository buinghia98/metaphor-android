// SPDX-License-Identifier: GPL-2.0-or-later
// bbport (record_format.h): the upscaler's inputs of consecutive frames, copied to host memory in the
// frames' own command buffers and written to disk by a thread after the last one.
#pragma once

#include <memory>
#include <string>
#include <thread>
#include "common/types.h"
#include "video_core/renderer_vulkan/upscale/record_format.h"
#include "video_core/renderer_vulkan/vk_common.h"

namespace Vulkan {

class Instance;
class Scheduler;

class UpscaleRecorder {
public:
    UpscaleRecorder(const Instance& instance, Scheduler& scheduler);
    ~UpscaleRecorder();

    struct Images {
        vk::Image color, depth, motion, distance, mask, output; ///< General layout; mask may be null
        vk::Format color_format{}, depth_format{};
        u32 width = 0, height = 0, out_width = 0, out_height = 0;
    };

    /// Once an upscaled frame, after its result is written back. Does nothing but look for the
    /// trigger (twice a second) until there is one.
    void Frame(const UpscaleRecord::Frame& frame, const Images& images);

private:
    struct Capture;
    void Start(const Images& images);

    const Instance& instance;
    Scheduler& scheduler;
    std::string directory;
    std::shared_ptr<Capture> capture;
    std::thread writer;
    s64 looked_ns = 0;
};

} // namespace Vulkan

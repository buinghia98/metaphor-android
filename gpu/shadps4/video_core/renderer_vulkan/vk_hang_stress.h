// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <array>
#include <chrono>
#include <vector>

#include "common/types.h"

#include "video_core/renderer_vulkan/vk_common.h"

#include <vk_mem_alloc.h>

namespace Vulkan {

class Instance;
class Scheduler;

/// bbport BB_HANG_STRESS=passes,depth,copy,new,bind,cmdbufs (diagnostics, off): the rare GPU hang at the
/// start of a scene comes too seldom to tell suspects apart. Each mode repeats one suspected
/// operation BB_HANG_STRESS_N times (32) every frame, so that a wrong one hangs soon
/// (docs/mt/perf.md). Nothing of it shows in the picture.
class HangStress {
public:
    static bool On();
    HangStress(const Instance& instance, Scheduler& scheduler);
    ~HangStress();
    void Frame(); ///< once a frame, between draws

private:
    struct Image {
        VkImage image{};
        VmaAllocation allocation{};
        vk::ImageView view{};
    };
    bool Create(Image& out);
    void Destroy(Image& image);
    void Bind(u32 times);
    void CommandBuffers();

    const Instance& instance;
    Scheduler& scheduler;
    bool passes = false, depth = false, copy = false, renew = false, bind = false, cmdbufs = false;
    /// cmdbufs: empty primary command buffers, recorded once and submitted again every frame.
    vk::CommandPool pool{};
    std::vector<vk::CommandBuffer> empty;
    u32 per_frame = 256;
    bool fixed = false; ///< BB_HANG_STRESS_N given
    u64 submitted = 0;
    std::chrono::steady_clock::time_point last_frame{};
    double frame_ms = 0;
    u32 times = 32;
    std::array<Image, 2> images{};
    VkBuffer source{};
    VmaAllocation source_allocation{};
    vk::Buffer sparse{};
    vk::DeviceMemory page{};
    u64 page_size = 0;
    bool bound = false;
    u64 frames = 0;
};

} // namespace Vulkan

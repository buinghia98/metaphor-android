// SPDX-License-Identifier: GPL-2.0-or-later
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include "video_core/renderer_vulkan/upscale/vk_recorder.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"

#include <vk_mem_alloc.h>

namespace Vulkan {

struct UpscaleRecorder::Capture {
    VmaAllocator allocator{};
    UpscaleRecord::Header header;
    std::string path;
    struct Buffer {
        VkBuffer buffer{};
        VmaAllocation allocation{};
        void* mapped{};
    };
    std::vector<Buffer> buffers;
    std::vector<UpscaleRecord::Frame> frames;

    ~Capture() {
        for (auto& b : buffers) vmaDestroyBuffer(allocator, b.buffer, b.allocation);
    }

    void Save() {
        std::vector<UpscaleRecord::Picture> pictures;
        for (size_t i = 0; i < frames.size(); ++i) {
            vmaInvalidateAllocation(allocator, buffers[i].allocation, 0, VK_WHOLE_SIZE);
            pictures.push_back({frames[i], static_cast<const uint8_t*>(buffers[i].mapped)});
        }
        const bool ok = UpscaleRecord::Write(path, header, pictures);
        std::printf("Upscaler record: %zu frames %ux%u (to %ux%u), %llu MB, %s %s\n", frames.size(),
                    header.width, header.height, header.out_width, header.out_height,
                    (unsigned long long)(UpscaleRecord::TotalBytes(header) >> 20),
                    ok ? "written to" : "could NOT be written to", path.c_str());
    }
};

UpscaleRecorder::UpscaleRecorder(const Instance& instance_, Scheduler& scheduler_)
    : instance{instance_}, scheduler{scheduler_} {
    // Beside the running game's settings file.
    if (const char* state = std::getenv("BB_GRAPHICS_STATE_FILE")) {
        const std::string path = state;
        const size_t slash = path.rfind('/');
        if (slash != std::string::npos) directory = path.substr(0, slash);
    }
}

UpscaleRecorder::~UpscaleRecorder() {
    if (writer.joinable()) writer.join();
}

void UpscaleRecorder::Start(const Images& images) {
    auto next = std::make_shared<Capture>();
    next->allocator = instance.GetAllocator();
    next->header.width = images.width;
    next->header.height = images.height;
    next->header.out_width = images.out_width;
    next->header.out_height = images.out_height;
    if (images.color_format != vk::Format::eR16G16B16A16Sfloat ||
        (images.depth_format != vk::Format::eD32SfloatS8Uint &&
         images.depth_format != vk::Format::eD32Sfloat)) {
        std::printf("Upscaler record: not for these formats (%s, %s)\n",
                    vk::to_string(images.color_format).c_str(),
                    vk::to_string(images.depth_format).c_str());
        return;
    }
    const char* limit_env = std::getenv("BB_RECORD_LIMIT_MB");
    const u64 limit = limit_env ? std::strtoull(limit_env, nullptr, 10) : 1024;
    const u64 bytes = UpscaleRecord::TotalBytes(next->header);
    if (const std::string why = UpscaleRecord::Refusal(directory, bytes, limit); !why.empty()) {
        std::printf("Upscaler record: %llu MB refused: %s\n", (unsigned long long)(bytes >> 20),
                    why.c_str());
        return;
    }
    // All the memory before the first frame: nothing is allocated or written between frames.
    const auto sizes = UpscaleRecord::Sizes::Of(next->header);
    for (u32 i = 0; i < UpscaleRecord::Frames; ++i) {
        const VkBufferCreateInfo info{
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .size = sizes.FrameBytes(UpscaleRecord::OutputFrames >> i & 1),
            .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        };
        const VmaAllocationCreateInfo how{
            .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT,
            .usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
        };
        Capture::Buffer buffer;
        VmaAllocationInfo made{};
        if (vmaCreateBuffer(next->allocator, &info, &how, &buffer.buffer, &buffer.allocation,
                            &made) != VK_SUCCESS) {
            std::printf("Upscaler record: no memory for %llu MB\n", (unsigned long long)(bytes >> 20));
            return;
        }
        buffer.mapped = made.pMappedData;
        next->buffers.push_back(buffer);
    }
    next->path = UpscaleRecord::FreeName(directory);
    std::printf("Upscaler record: %u frames from here, %llu MB\n", UpscaleRecord::Frames,
                (unsigned long long)(bytes >> 20));
    capture = std::move(next);
}

void UpscaleRecorder::Frame(const UpscaleRecord::Frame& frame, const Images& images) {
    if (!capture) {
        const s64 now = std::chrono::steady_clock::now().time_since_epoch().count();
        if (directory.empty() || now - looked_ns < 500'000'000) return;
        looked_ns = now;
        if (!UpscaleRecord::Triggered(directory)) return;
        Start(images);
        if (!capture) return;
    }
    Capture& c = *capture;
    if (images.width != c.header.width || images.height != c.header.height ||
        images.out_width != c.header.out_width || images.out_height != c.header.out_height) {
        std::printf("Upscaler record: the size changed, given up\n");
        scheduler.Finish();
        capture.reset();
        return;
    }
    const u32 index = u32(c.frames.size());
    UpscaleRecord::Frame meta = frame;
    meta.has_mask = images.mask ? 1 : 0;
    meta.has_output = (UpscaleRecord::OutputFrames >> index & 1) && images.output ? 1 : 0;
    c.frames.push_back(meta);

    scheduler.EndRendering();
    const auto cmd = scheduler.CommandBuffer();
    const auto all = [&](vk::PipelineStageFlags2 to, vk::AccessFlags2 access) {
        const vk::MemoryBarrier2 barrier{
            .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .srcAccessMask = vk::AccessFlagBits2::eMemoryWrite,
            .dstStageMask = to,
            .dstAccessMask = access};
        cmd.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &barrier});
    };
    all(vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferRead);
    const auto sizes = UpscaleRecord::Sizes::Of(c.header);
    const vk::Buffer buffer = c.buffers[index].buffer;
    size_t at = 0;
    const auto copy = [&](vk::Image image, vk::ImageAspectFlagBits aspect, u32 w, u32 h,
                          size_t bytes) {
        if (image) {
            const vk::BufferImageCopy region{.bufferOffset = at,
                                             .imageSubresource = {aspect, 0, 0, 1},
                                             .imageExtent = {w, h, 1}};
            cmd.copyImageToBuffer(image, vk::ImageLayout::eGeneral, buffer, region);
        }
        at += bytes;
    };
    using A = vk::ImageAspectFlagBits;
    copy(images.color, A::eColor, images.width, images.height, sizes.color);
    copy(images.depth, A::eDepth, images.width, images.height, sizes.depth);
    copy(images.motion, A::eColor, images.width, images.height, sizes.motion);
    copy(images.distance, A::eColor, images.width, images.height, sizes.distance);
    copy(images.mask, A::eColor, images.width, images.height, sizes.mask);
    if (meta.has_output) {
        copy(images.output, A::eColor, images.out_width, images.out_height, sizes.output);
    }
    all(vk::PipelineStageFlagBits2::eHost | vk::PipelineStageFlagBits2::eAllCommands,
        vk::AccessFlagBits2::eHostRead | vk::AccessFlagBits2::eMemoryRead |
            vk::AccessFlagBits2::eMemoryWrite);

    if (c.frames.size() < UpscaleRecord::Frames) return;
    // The writing waits for the chip to be done with the last copy, and happens off this thread.
    if (writer.joinable()) writer.join();
    scheduler.DeferOperation([this, done = std::move(capture)] {
        writer = std::thread([done] { done->Save(); });
    });
    capture.reset();
}

} // namespace Vulkan

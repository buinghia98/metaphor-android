// SPDX-License-Identifier: GPL-2.0-or-later

#include <cstdio>
#include <cstdlib>
#include <string_view>

#include "video_core/renderer_vulkan/vk_hang_stress.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"

namespace Vulkan {
namespace {

constexpr u32 Size = 2048;
constexpr auto Format = vk::Format::eD32SfloatS8Uint; // as the game's depth
constexpr vk::ImageSubresourceRange Whole{
    vk::ImageAspectFlagBits::eDepth | vk::ImageAspectFlagBits::eStencil, 0, 1, 0, 1};

void Move(vk::CommandBuffer cmdbuf, VkImage image, vk::ImageLayout from, vk::ImageLayout to) {
    const vk::ImageMemoryBarrier barrier{
        .srcAccessMask = vk::AccessFlagBits::eMemoryWrite,
        .dstAccessMask = vk::AccessFlagBits::eMemoryRead | vk::AccessFlagBits::eMemoryWrite,
        .oldLayout = from,
        .newLayout = to,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = image,
        .subresourceRange = Whole,
    };
    cmdbuf.pipelineBarrier(vk::PipelineStageFlagBits::eAllCommands,
                           vk::PipelineStageFlagBits::eAllCommands, {}, {}, {}, barrier);
}

/// A pass with no draw: over a depth image, or with no attachment at all (the game has one).
void Pass(vk::CommandBuffer cmdbuf, vk::ImageView view, bool clear) {
    const vk::RenderingAttachmentInfo attachment{
        .imageView = view,
        .imageLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal,
        .loadOp = clear ? vk::AttachmentLoadOp::eClear : vk::AttachmentLoadOp::eLoad,
        .storeOp = vk::AttachmentStoreOp::eStore,
        .clearValue = vk::ClearValue{.depthStencil = vk::ClearDepthStencilValue{.depth = 1.0f}},
    };
    const u32 side = view ? Size : 16384;
    cmdbuf.beginRendering({.renderArea = {{0, 0}, {side, side}},
                           .layerCount = 1,
                           .pDepthAttachment = view ? &attachment : nullptr,
                           .pStencilAttachment = view ? &attachment : nullptr});
    cmdbuf.endRendering();
}

} // namespace

bool HangStress::On() {
    static const bool on = std::getenv("BB_HANG_STRESS") != nullptr;
    return on;
}

HangStress::HangStress(const Instance& instance_, Scheduler& scheduler_)
    : instance{instance_}, scheduler{scheduler_} {
    const char* env = std::getenv("BB_HANG_STRESS");
    const std::string_view modes = env ? env : "";
    const auto has = [&](std::string_view mode) { return modes.find(mode) != modes.npos; };
    passes = has("passes"), depth = has("depth"), copy = has("copy"), renew = has("new"),
    bind = has("bind");
    cmdbufs = has("cmdbufs");
    if (const char* n = std::getenv("BB_HANG_STRESS_N")) {
        times = std::max<u32>(1, std::strtoul(n, nullptr, 10));
        per_frame = times;
        fixed = true;
    }
    if (depth || copy || renew) {
        for (auto& image : images) {
            if (!Create(image)) depth = copy = renew = false;
        }
    }
    if (copy) {
        const VkBufferCreateInfo info{.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                                      .size = Size * Size * 4,
                                      .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT};
        const VmaAllocationCreateInfo alloc{.usage = VMA_MEMORY_USAGE_AUTO};
        copy = vmaCreateBuffer(instance.GetAllocator(), &info, &alloc, &source,
                               &source_allocation, nullptr) == VK_SUCCESS;
    }
    if (bind && instance.HasSparseBuffers()) {
        const auto device = instance.GetDevice();
        const auto [made, buffer] = device.createBuffer(
            {.flags = vk::BufferCreateFlagBits::eSparseBinding |
                      vk::BufferCreateFlagBits::eSparseResidency,
             .size = 16u << 20,
             .usage = vk::BufferUsageFlagBits::eStorageBuffer});
        bind = made == vk::Result::eSuccess;
        if (bind) {
            sparse = buffer;
            const auto needs = device.getBufferMemoryRequirements(sparse);
            page_size = needs.alignment;
            u32 type = 0;
            while (!(needs.memoryTypeBits & (1u << type))) ++type;
            const auto [got, memory] =
                device.allocateMemory({.allocationSize = page_size, .memoryTypeIndex = type});
            bind = got == vk::Result::eSuccess;
            page = memory;
        }
    } else {
        bind = false;
    }
    if (cmdbufs) {
        const auto [made, created] = instance.GetDevice().createCommandPool(
            {.queueFamilyIndex = instance.GetGraphicsQueueFamilyIndex()});
        cmdbufs = made == vk::Result::eSuccess;
        pool = created;
    }
    std::printf("HangStress: passes %d, depth %d, copy %d, new %d, bind %d, %u times a frame; "
                "cmdbufs %d (%s%u a frame)\n",
                passes, depth, copy, renew, bind, times, cmdbufs, fixed ? "" : "from ",
                per_frame);
}

HangStress::~HangStress() {
    const auto device = instance.GetDevice();
    if (pool) {
        (void)device.waitIdle();
        device.destroyCommandPool(pool);
    }
    for (auto& image : images) Destroy(image);
    if (source) vmaDestroyBuffer(instance.GetAllocator(), source, source_allocation);
    if (sparse) device.destroyBuffer(sparse);
    if (page) device.freeMemory(page);
}

bool HangStress::Create(Image& out) {
    const VkImageCreateInfo info{
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = VkFormat(Format),
        .extent = {Size, Size, 1},
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
    };
    const VmaAllocationCreateInfo alloc{.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (vmaCreateImage(instance.GetAllocator(), &info, &alloc, &out.image, &out.allocation,
                       nullptr) != VK_SUCCESS) {
        return false;
    }
    const auto [result, view] = instance.GetDevice().createImageView(
        {.image = vk::Image{out.image},
         .viewType = vk::ImageViewType::e2D,
         .format = Format,
         .subresourceRange = Whole});
    out.view = view;
    return result == vk::Result::eSuccess;
}

void HangStress::Destroy(Image& image) {
    if (image.view) instance.GetDevice().destroyImageView(image.view);
    if (image.image) vmaDestroyImage(instance.GetAllocator(), image.image, image.allocation);
    image = {};
}

void HangStress::Bind(u32 count) {
    // Pages bound and taken away again while the chip works on other things, as the buffer
    // cache does when its tables grow.
    for (u32 i = 0; i < count; ++i) {
        const vk::SparseMemoryBind one{
            .resourceOffset = (i % 64) * page_size,
            .size = page_size,
            .memory = bound ? vk::DeviceMemory{} : page,
        };
        const vk::SparseBufferMemoryBindInfo buffer{.buffer = sparse, .bindCount = 1,
                                                    .pBinds = &one};
        std::scoped_lock lock{Scheduler::submit_mutex};
        const auto result = instance.GetGraphicsQueue().bindSparse(
            vk::BindSparseInfo{.bufferBindCount = 1, .pBufferBinds = &buffer});
        if (result != vk::Result::eSuccess) {
            std::printf("HangStress: bind failed: %s\n", vk::to_string(result).c_str());
            bind = false;
            return;
        }
    }
    bound = !bound;
}

void HangStress::CommandBuffers() {
    // Each empty primary command buffer begins with the driver's start of a command buffer,
    // among it the write of its static registers. Recorded once, submitted again every frame.
    constexpr u32 Most = 16384, Batch = 256;
    // Without a number: as many as keep about 20 frames a second.
    const auto now = std::chrono::steady_clock::now();
    if (last_frame != std::chrono::steady_clock::time_point{}) {
        const double ms = std::chrono::duration<double, std::milli>(now - last_frame).count();
        frame_ms = frame_ms ? frame_ms * 0.9 + ms * 0.1 : ms;
    }
    last_frame = now;
    if (!fixed && frames % 30 == 0 && frame_ms > 0) {
        if (frame_ms < 42) {
            per_frame = std::min(per_frame + per_frame / 4, Most);
        } else if (frame_ms > 48) {
            per_frame = std::max(per_frame * 3 / 4, 16u);
        }
    }
    const u32 want = std::min(per_frame, Most);
    const auto device = instance.GetDevice();
    while (empty.size() < want) {
        const auto [made, more] = device.allocateCommandBuffers(
            {.commandPool = pool, .level = vk::CommandBufferLevel::ePrimary,
             .commandBufferCount = Batch});
        if (made != vk::Result::eSuccess) {
            cmdbufs = false;
            return;
        }
        for (const auto cmdbuf : more) {
            // (Again while still pending: the flag it takes.)
            if (cmdbuf.begin({.flags = vk::CommandBufferUsageFlagBits::eSimultaneousUse}) !=
                    vk::Result::eSuccess ||
                cmdbuf.end() != vk::Result::eSuccess) {
                cmdbufs = false;
                return;
            }
            empty.push_back(cmdbuf);
        }
    }
    for (u32 at = 0; at < want; at += Batch) {
        const vk::SubmitInfo info{.commandBufferCount = std::min(Batch, want - at),
                                  .pCommandBuffers = empty.data() + at};
        std::scoped_lock lock{Scheduler::submit_mutex};
        const auto result = instance.GetGraphicsQueue().submit(info);
        if (result != vk::Result::eSuccess) {
            std::printf("HangStress: submit of empty command buffers: %s\n",
                        vk::to_string(result).c_str());
            cmdbufs = false; // (a lost device is reported by the next real submission)
            return;
        }
    }
    submitted += want;
}

void HangStress::Frame() {
    if (scheduler.HasCarriedScope()) return; // the game's occlusion query: not inside it
    ++frames;
    if (bind) Bind(times);
    if (cmdbufs) CommandBuffers();
    static auto last = std::chrono::steady_clock::now();
    if (const auto now = std::chrono::steady_clock::now(); now - last >= std::chrono::seconds(5)) {
        last = now;
        std::printf("HangStress: %llu frames", (unsigned long long)frames);
        if (submitted) {
            std::printf(", %llu empty command buffers (%u a frame now, %.0f ms a frame)",
                        (unsigned long long)submitted, per_frame, frame_ms);
        }
        std::printf("\n");
    }
    if (!(passes || depth || copy || renew)) return;
    scheduler.EndRendering();
    const auto record = [&](const char* name, auto&& commands) {
        const Breadcrumbs::Crumb crumb{.kind = Breadcrumbs::Kind::Pass, .name = name};
        scheduler.RecordCrumb(crumb, std::forward<decltype(commands)>(commands));
    };
    if (renew) {
        // A depth image the chip has never seen (its LRZ memory holds what was there).
        Image& image = images[frames % 2];
        scheduler.DeferOperation([this, old = image]() mutable { Destroy(old); });
        image = {};
        if (!Create(image)) {
            renew = depth = copy = false;
            return;
        }
    }
    for (u32 i = 0; i < times; ++i) {
        const Image& image = images[i % 2];
        if (passes) {
            record("stress passes", [](vk::CommandBuffer cmdbuf) { Pass(cmdbuf, {}, false); });
        }
        if (depth || renew) {
            record("stress depth", [handle = image.image, view = image.view](
                                       vk::CommandBuffer cmdbuf) {
                Move(cmdbuf, handle, vk::ImageLayout::eUndefined,
                     vk::ImageLayout::eDepthStencilAttachmentOptimal);
                Pass(cmdbuf, view, true);  // the fast clear of the LRZ
                Pass(cmdbuf, view, false); // and the pass that goes on with it
            });
        }
        if (copy) {
            record("stress copy", [handle = image.image, view = image.view,
                                   from = source](vk::CommandBuffer cmdbuf) {
                Move(cmdbuf, handle, vk::ImageLayout::eUndefined,
                     vk::ImageLayout::eTransferDstOptimal);
                // A transfer into depth: the driver turns the image's LRZ off, with a wait of
                // one of the chip's two command processors for the other.
                const vk::BufferImageCopy region{
                    .imageSubresource = {vk::ImageAspectFlagBits::eDepth, 0, 0, 1},
                    .imageExtent = {256, 256, 1}};
                cmdbuf.copyBufferToImage(vk::Buffer{from}, vk::Image{handle},
                                         vk::ImageLayout::eTransferDstOptimal, region);
                Move(cmdbuf, handle, vk::ImageLayout::eTransferDstOptimal,
                     vk::ImageLayout::eDepthStencilAttachmentOptimal);
                Pass(cmdbuf, view, false);
            });
        }
    }
}

} // namespace Vulkan

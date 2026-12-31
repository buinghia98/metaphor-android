// SPDX-License-Identifier: GPL-2.0-or-later
// PORT-PAD3 diagnosis of the shown pictures' order (bb_order_probe.h): each picture on its way to the display is kept small
// (order.sig) and gets its number as a row of black and white cells, so that a recording of the screen tells the order.
#pragma once
#include <array>
#include <cstring>
#include <vk_mem_alloc.h>
#include "bb_order_probe.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"

namespace Vulkan {

class OrderProbe {
public:
    static constexpr u32 W = 96, H = 54, Slots = 16;
    static constexpr u32 Cell = 32, Cells = 18; ///< white, black, 15 bits of the number (low first), their parity
    struct Header {
        u32 magic, number;
        double ms;
        s32 source, buffer;
    };

    /// Before the blit; the source is in TransferSrcOptimal. `source` may be exchanged (the fault made on purpose).
    void Take(const Instance& instance, Scheduler& scheduler, vk::CommandBuffer cmd, vk::Image image, u32 width, u32 height,
              int source, u32 buffer) {
        const int test = BbOrder::Test();
        if (!(test & (BbOrder::Stamp | BbOrder::Log)) || failed) return;
        if (!ready && !Create(instance)) return;
        ++number;
        slot = number % Slots;
        Slot& s = slots[slot];
        if (s.pending) {
            scheduler.Wait(s.tick); // (sixteen pictures ago: done long since)
            Write(s, slot);
        }
        if (!BbOrder::Logging()) return;
        BbOrder::Line("queued %u source %d buffer %u", number, source, buffer);
        s.pending = true;
        s.tick = scheduler.CurrentTick();
        s.header = {0x4452424F, number, BbOrder::NowMs(), source, s32(buffer)};
        Barrier(cmd, s.image, vk::ImageLayout::eUndefined, vk::ImageLayout::eTransferDstOptimal);
        const vk::ImageSubresourceLayers layers{vk::ImageAspectFlagBits::eColor, 0, 0, 1};
        cmd.blitImage(image, vk::ImageLayout::eTransferSrcOptimal, s.image, vk::ImageLayout::eTransferDstOptimal,
                      vk::ImageBlit{.srcSubresource = layers,
                                    .srcOffsets = std::array{vk::Offset3D{0, 0, 0}, vk::Offset3D{s32(width), s32(height), 1}},
                                    .dstSubresource = layers,
                                    .dstOffsets = std::array{vk::Offset3D{0, 0, 0}, vk::Offset3D{s32(W), s32(H), 1}}},
                      vk::Filter::eLinear);
        Barrier(cmd, s.image, vk::ImageLayout::eTransferDstOptimal, vk::ImageLayout::eTransferSrcOptimal);
        cmd.copyImageToBuffer(s.image, vk::ImageLayout::eTransferSrcOptimal, buffer_handle,
                              vk::BufferImageCopy{.bufferOffset = SlotBytes * slot, .imageSubresource = layers,
                                                  .imageExtent = {W, H, 1}});
        const vk::MemoryBarrier host{.srcAccessMask = vk::AccessFlagBits::eTransferWrite,
                                     .dstAccessMask = vk::AccessFlagBits::eHostRead};
        cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer, vk::PipelineStageFlagBits::eHost, {}, host, {}, {});
    }

    /// After the blit; the target is in TransferDstOptimal.
    void Stamp(vk::CommandBuffer cmd, vk::Image target) {
        if (!(BbOrder::Test() & BbOrder::Stamp) || !ready) return;
        auto* out = reinterpret_cast<u32*>(view + SlotBytes * Slots + StampBytes * slot);
        u32 parity = 0;
        for (u32 c = 0; c < Cells; ++c) {
            u32 bit = c == 0;
            if (c >= 2 && c < Cells - 1) {
                bit = number >> (c - 2) & 1;
                parity ^= bit;
            } else if (c == Cells - 1) {
                bit = parity;
            }
            for (u32 y = 0; y < Cell; ++y) {
                for (u32 x = 0; x < Cell; ++x) out[y * Cells * Cell + c * Cell + x] = bit ? 0xFFFFFFFFu : 0xFF000000u;
            }
        }
        const vk::MemoryBarrier after{.srcAccessMask = vk::AccessFlagBits::eTransferWrite | vk::AccessFlagBits::eHostWrite,
                                      .dstAccessMask = vk::AccessFlagBits::eTransferWrite | vk::AccessFlagBits::eTransferRead};
        cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer | vk::PipelineStageFlagBits::eHost,
                            vk::PipelineStageFlagBits::eTransfer, {}, after, {}, {});
        cmd.copyBufferToImage(buffer_handle, target, vk::ImageLayout::eTransferDstOptimal,
                              vk::BufferImageCopy{.bufferOffset = SlotBytes * Slots + StampBytes * slot,
                                                  .imageSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1},
                                                  .imageExtent = {Cells * Cell, Cell, 1}});
    }

    /// The number of the last picture taken.
    [[nodiscard]] u32 Number() const {
        return number;
    }

    /// The fault made on purpose, to see that the counting finds it: now and then the picture of two before.
    bool Faulty() {
        return (BbOrder::Test() & BbOrder::Fault) && ++faults % 45 == 0;
    }

private:
    static constexpr u64 SlotBytes = W * H * 4, StampBytes = u64{Cells} * Cell * Cell * 4;
    struct Slot {
        vk::Image image{};
        VmaAllocation allocation{};
        bool pending{};
        u64 tick{};
        Header header{};
    };

    static void Barrier(vk::CommandBuffer cmd, vk::Image image, vk::ImageLayout from, vk::ImageLayout to) {
        const vk::ImageMemoryBarrier barrier{
            .srcAccessMask = vk::AccessFlagBits::eTransferWrite,
            .dstAccessMask = vk::AccessFlagBits::eTransferWrite | vk::AccessFlagBits::eTransferRead,
            .oldLayout = from,
            .newLayout = to,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = image,
            .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
        };
        cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer, vk::PipelineStageFlagBits::eTransfer, {}, {}, {}, barrier);
    }

    void Write(Slot& s, u32 index) {
        s.pending = false;
        if (!file && !(file = BbOrder::Open("order.sig"))) return;
        std::fwrite(&s.header, sizeof s.header, 1, file);
        std::fwrite(view + SlotBytes * index, SlotBytes, 1, file);
    }

    bool Create(const Instance& instance) {
        failed = true;
        const VmaAllocator allocator = instance.GetAllocator();
        const VkBufferCreateInfo buffer_info{
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .size = (SlotBytes + StampBytes) * Slots,
            .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        };
        const VmaAllocationCreateInfo host{
            .flags = VMA_ALLOCATION_CREATE_MAPPED_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT,
            .usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
            .requiredFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
        };
        VkBuffer made{};
        VmaAllocation allocation{};
        VmaAllocationInfo info{};
        if (vmaCreateBuffer(allocator, &buffer_info, &host, &made, &allocation, &info) != VK_SUCCESS) return false;
        buffer_handle = made;
        view = static_cast<u8*>(info.pMappedData);
        const VkImageCreateInfo image_info{
            .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
            .imageType = VK_IMAGE_TYPE_2D,
            .format = VK_FORMAT_R8G8B8A8_UNORM,
            .extent = {W, H, 1},
            .mipLevels = 1,
            .arrayLayers = 1,
            .samples = VK_SAMPLE_COUNT_1_BIT,
            .tiling = VK_IMAGE_TILING_OPTIMAL,
            .usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        };
        const VmaAllocationCreateInfo device{.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
        for (Slot& s : slots) {
            VkImage image{};
            if (vmaCreateImage(allocator, &image_info, &device, &image, &s.allocation, nullptr) != VK_SUCCESS) return false;
            s.image = image;
        }
        failed = false;
        return ready = true;
    }

    std::array<Slot, Slots> slots{};
    vk::Buffer buffer_handle{};
    u8* view{};
    std::FILE* file{};
    u32 number{}, slot{}, faults{};
    bool ready{}, failed{};
};

} // namespace Vulkan

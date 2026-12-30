// SPDX-License-Identifier: GPL-2.0-or-later
// Exercises the production target/resolve path on Vulkan (Lavapipe works, no game/window).
#include "vk_driver_loader.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include "common/slot_vector.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_runtime.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/renderer_vulkan/vk_pass_load.h"
#include "video_core/renderer_vulkan/vk_shader_util.h"
#include "video_core/renderer_vulkan/vk_scene_resolution.h"
#include "video_core/texture_cache/blit_helper.h"
#include <vk_mem_alloc.h>

int main() {
    using namespace Vulkan;
    Instance instance(0, false);
    // Calls emitted by this executable use a local dispatcher. libbbgpu.so initializes
    // its own default dispatcher while constructing Instance.
    vk::detail::DispatchLoaderDynamic dispatch;
    dispatch.init(
        reinterpret_cast<PFN_vkGetInstanceProcAddr>(bb_vk_get_instance_proc_addr()));
    dispatch.init(instance.GetInstance());
    dispatch.init(instance.GetDevice());
    Scheduler scheduler(instance);
    Runtime runtime(instance, scheduler);
    Common::SlotVector<VideoCore::ImageView> views;
    Common::SlotVector<VideoCore::Image> images;
    VideoCore::ImageInfo ci;
    ci.size = {1920,1080,1};
    ci.resources = {1,1};
    ci.type = AmdGpu::ImageType::Color2D;
    ci.pixel_format = vk::Format::eR8G8B8A8Unorm;
    ci.num_bits = 32;
    const auto color_id = images.insert(instance, runtime, views, ci);
    auto di = ci;
    di.pixel_format = vk::Format::eD32SfloatS8Uint;
    di.props.is_depth = di.props.has_stencil = true;
    const auto depth_id = images.insert(instance, runtime, views, di);
    SceneTargets targets(instance, scheduler, runtime, [&](VideoCore::ImageId id, u64 uid) {
        if (!images.is_allocated(id)) return static_cast<VideoCore::Image*>(nullptr);
        return !uid || images[id].image_uid == uid ? &images[id] : nullptr;
    });
    const bool color_eligible = targets.Eligible(images[color_id]);
    const bool depth_eligible = targets.Eligible(images[depth_id]);
    std::fprintf(stderr, "Scene target eligibility: color=%d depth=%d\n",
                 color_eligible, depth_eligible);
    if (!color_eligible || !depth_eligible) {
        std::puts("Scene targets: unsupported format blit, live scaling skipped");
        return 0;
    }

    VkBuffer readback{};
    VmaAllocation allocation{};
    VmaAllocationInfo ai{};
    const VkBufferCreateInfo bi{.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size=16, .usage=VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT};
    const VmaAllocationCreateInfo ac{.flags=VMA_ALLOCATION_CREATE_MAPPED_BIT |
        VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT, .usage=VMA_MEMORY_USAGE_AUTO,
        .requiredFlags=VK_MEMORY_PROPERTY_HOST_COHERENT_BIT};
    assert(vmaCreateBuffer(instance.GetAllocator(), &bi, &ac, &readback, &allocation, &ai) == VK_SUCCESS);
    const auto pixel = [&](vk::Image image, vk::ImageAspectFlagBits aspect,
                           vk::ImageLayout layout, u32 w, u32 h) {
        scheduler.EndRendering();
        const auto cmd = scheduler.CommandBuffer();
        const vk::MemoryBarrier2 b{.srcStageMask=vk::PipelineStageFlagBits2::eAllCommands,
            .srcAccessMask=vk::AccessFlagBits2::eMemoryWrite,
            .dstStageMask=vk::PipelineStageFlagBits2::eTransfer,
            .dstAccessMask=vk::AccessFlagBits2::eTransferRead};
        cmd.pipelineBarrier2({.memoryBarrierCount=1,.pMemoryBarriers=&b}, dispatch);
        const vk::BufferImageCopy region{.imageSubresource={aspect,0,0,1},
            .imageOffset={s32(w-1),s32(h-1),0},.imageExtent={1,1,1}};
        cmd.copyImageToBuffer(image, layout, readback, region, dispatch);
        const vk::MemoryBarrier2 host{.srcStageMask=vk::PipelineStageFlagBits2::eTransfer,
            .srcAccessMask=vk::AccessFlagBits2::eTransferWrite,
            .dstStageMask=vk::PipelineStageFlagBits2::eHost,
            .dstAccessMask=vk::AccessFlagBits2::eHostRead};
        cmd.pipelineBarrier2({.memoryBarrierCount=1,.pMemoryBarriers=&host}, dispatch);
        scheduler.Finish();
        u32 result;
        std::memcpy(&result, ai.pMappedData, 4);
        return result;
    };
    VideoCore::ImageViewInfo cv;
    cv.format = ci.pixel_format;
    auto dv = cv;
    dv.format = di.pixel_format;
    const auto clear_native = [&](u32 rgba, u32 stencil = 7) {
        vk::ClearValue clear{};
        clear.color.float32 = std::array{float(rgba & 255)/255, float((rgba>>8)&255)/255,
                                        float((rgba>>16)&255)/255, 1.0f};
        runtime.ClearImage(&images[color_id], {}, clear);
        runtime.Transit(&images[depth_id], vk::ImageLayout::eTransferDstOptimal,
            vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferWrite);
        runtime.FlushBarriers();
        scheduler.CommandBuffer().clearDepthStencilImage(
            images[depth_id].GetImage(), vk::ImageLayout::eTransferDstOptimal,
            vk::ClearDepthStencilValue{0.25f, stencil},
            vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eDepth |
                vk::ImageAspectFlagBits::eStencil, 0, 1, 0, 1}, dispatch);
    };
    constexpr u32 stencil_values[] = {0, 255, 128, 85, 170, 7, 13, 255, 0, 170};
    u32 stencil_index = 0;
    for (int preset : {3,1,4,2,0,3,0,1,0,3}) {
        const u32 copied_stencil = stencil_values[stencil_index++];
        const u32 resolved_stencil = copied_stencil ^ 255;
        const auto output = stencil_index > 7 ? SceneResolution::Size{3840,2160}
                                             : SceneResolution::Size{};
        const auto size = SceneResolution::ForPreset(preset, output);
        targets.SetSize(size);
        assert(SceneResolution::Unpack(SceneResolution::Pack(size)) == size);
        clear_native(0xffff0000, copied_stencil); // blue
        auto c = targets.Read(color_id,cv);
        assert(pixel(c.image,vk::ImageAspectFlagBits::eColor,c.layout,size.width,size.height)==0xffff0000);
        auto d = targets.Read(depth_id,dv);
        const u32 depth_bits = pixel(d.image,vk::ImageAspectFlagBits::eDepth,d.layout,size.width,size.height);
        assert(std::bit_cast<float>(depth_bits)==0.25f);
        assert((pixel(d.image,vk::ImageAspectFlagBits::eStencil,d.layout,size.width,size.height)&255)==copied_stencil);

        c = targets.Attachment(color_id,cv);
        d = targets.Attachment(depth_id,dv);
        auto cmd = scheduler.CommandBuffer();
        const vk::RenderingAttachmentInfo color{.imageView=c.view,.imageLayout=c.layout,
            .loadOp=vk::AttachmentLoadOp::eClear,.storeOp=vk::AttachmentStoreOp::eStore,
            .clearValue=vk::ClearValue{.color={.float32=std::array{1.f,0.f,0.f,1.f}}}};
        const vk::RenderingAttachmentInfo depth{.imageView=d.view,.imageLayout=d.layout,
            .loadOp=vk::AttachmentLoadOp::eClear,.storeOp=vk::AttachmentStoreOp::eStore,
            .clearValue=vk::ClearValue{.depthStencil={0.75f,resolved_stencil}}};
        cmd.beginRendering({.renderArea={{0,0},{size.width,size.height}},.layerCount=1,
            .colorAttachmentCount=1,.pColorAttachments=&color,
            .pDepthAttachment=&depth,.pStencilAttachment=&depth}, dispatch);
        cmd.endRendering(dispatch);
        runtime.Transit(&images[color_id],vk::ImageLayout::eTransferSrcOptimal,
            vk::PipelineStageFlagBits2::eTransfer,vk::AccessFlagBits2::eTransferRead);
        runtime.FlushBarriers();
        assert(pixel(images[color_id].GetImage(),vk::ImageAspectFlagBits::eColor,
                     vk::ImageLayout::eTransferSrcOptimal,1920,1080)==0xff0000ff);
        runtime.Transit(&images[depth_id],vk::ImageLayout::eTransferSrcOptimal,
            vk::PipelineStageFlagBits2::eTransfer,vk::AccessFlagBits2::eTransferRead);
        runtime.FlushBarriers();
        assert(std::bit_cast<float>(pixel(images[depth_id].GetImage(),vk::ImageAspectFlagBits::eDepth,
                     vk::ImageLayout::eTransferSrcOptimal,1920,1080))==0.75f);
        assert((pixel(images[depth_id].GetImage(),vk::ImageAspectFlagBits::eStencil,
                     vk::ImageLayout::eTransferSrcOptimal,1920,1080)&255)==resolved_stencil);
        clear_native(0xff00ff00); // overwrite after reduced render: proxy must be invalidated
        c=targets.Read(color_id,cv);
        assert(pixel(c.image,vk::ImageAspectFlagBits::eColor,c.layout,size.width,size.height)==0xff00ff00);
        // A deferred clear taken as a reduced pass's loadOp (Rasterizer::BeginRenderingFull): the
        // proxy is not filled from the native image, and the native image gets the pass's result.
        clear_native(0xff00ffff); // yellow, not recorded yet
        std::array<u32, 4> taken{};
        assert(runtime.TakePendingClear(images[color_id], taken));
        c = targets.Attachment(color_id, cv, true);
        const vk::RenderingAttachmentInfo cleared{.imageView=c.view,.imageLayout=c.layout,
            .loadOp=vk::AttachmentLoadOp::eClear,.storeOp=vk::AttachmentStoreOp::eStore,
            .clearValue=vk::ClearValue{.color=std::bit_cast<vk::ClearColorValue>(taken)}};
        cmd = scheduler.CommandBuffer();
        cmd.beginRendering({.renderArea={{0,0},{size.width,size.height}},.layerCount=1,
            .colorAttachmentCount=1,.pColorAttachments=&cleared}, dispatch);
        cmd.endRendering(dispatch);
        runtime.Transit(&images[color_id],vk::ImageLayout::eTransferSrcOptimal,
            vk::PipelineStageFlagBits2::eTransfer,vk::AccessFlagBits2::eTransferRead);
        runtime.FlushBarriers();
        assert(pixel(images[color_id].GetImage(),vk::ImageAspectFlagBits::eColor,
                     vk::ImageLayout::eTransferSrcOptimal,1920,1080)==0xff00ffff);
        std::printf("Scene targets: %ux%u color/depth/stencil roundtrip PASS\n",size.width,size.height);
    }

    // After a title's upscale: the full-size scene is written over the image (no resolve of the
    // older proxy), what reads it then reads the native image, and a one-pixel pattern stays.
    {
        targets.SetSize(SceneResolution::ForPreset(3));
        clear_native(0xff000000);
        const auto c = targets.Attachment(color_id, cv); // the scene, drawn reduced: red
        const vk::RenderingAttachmentInfo drawn{.imageView=c.view,.imageLayout=c.layout,
            .loadOp=vk::AttachmentLoadOp::eClear,.storeOp=vk::AttachmentStoreOp::eStore,
            .clearValue=vk::ClearValue{.color={.float32=std::array{1.f,0.f,0.f,1.f}}}};
        const auto extent = targets.Size();
        auto cmd = scheduler.CommandBuffer();
        cmd.beginRendering({.renderArea={{0,0},{extent.width,extent.height}},.layerCount=1,
            .colorAttachmentCount=1,.pColorAttachments=&drawn}, dispatch);
        cmd.endRendering(dispatch);
        targets.NativeOverwrite(images[color_id]); // the write back
        runtime.Transit(&images[color_id], vk::ImageLayout::eTransferDstOptimal,
            vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferWrite);
        runtime.FlushBarriers();
        const u32 pattern[2] = {0xffffffff, 0xff000000};
        cmd = scheduler.CommandBuffer();
        cmd.updateBuffer(readback, 0, sizeof(pattern), pattern, dispatch);
        const vk::MemoryBarrier2 ready{.srcStageMask=vk::PipelineStageFlagBits2::eTransfer,
            .srcAccessMask=vk::AccessFlagBits2::eTransferWrite,
            .dstStageMask=vk::PipelineStageFlagBits2::eTransfer,
            .dstAccessMask=vk::AccessFlagBits2::eTransferRead};
        cmd.pipelineBarrier2({.memoryBarrierCount=1,.pMemoryBarriers=&ready}, dispatch);
        const vk::BufferImageCopy at{.imageSubresource={vk::ImageAspectFlagBits::eColor,0,0,1},
            .imageOffset={1918,1079,0},.imageExtent={2,1,1}};
        cmd.copyBufferToImage(readback, images[color_id].GetImage(),
                              vk::ImageLayout::eTransferDstOptimal, at, dispatch);
        assert(!targets.ProxyCurrent(images[color_id], 0, 1));
        assert(!targets.SampleProxy(images[color_id], cv));
        runtime.Transit(&images[color_id], vk::ImageLayout::eTransferSrcOptimal,
            vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferRead);
        runtime.FlushBarriers();
        const auto src = vk::ImageLayout::eTransferSrcOptimal;
        const auto aspect = vk::ImageAspectFlagBits::eColor;
        assert(pixel(images[color_id].GetImage(), aspect, src, 1919, 1080) == 0xffffffff);
        assert(pixel(images[color_id].GetImage(), aspect, src, 1920, 1080) == 0xff000000);
        // A write back by a storage write (keep_alpha) makes the proxy stale as a copy does.
        targets.Attachment(color_id, cv);
        assert(targets.ProxyCurrent(images[color_id], 0, 1));
        runtime.Transit(&images[color_id], vk::ImageLayout::eGeneral,
            vk::PipelineStageFlagBits2::eComputeShader,
            vk::AccessFlagBits2::eShaderStorageRead | vk::AccessFlagBits2::eShaderStorageWrite);
        runtime.FlushBarriers();
        assert(!targets.ProxyCurrent(images[color_id], 0, 1));
        std::puts("Scene targets: full-size picture after the upscale PASS");
    }

    // Two sizes in a frame: the scene at the upscaler's render size, what follows it at an output below 1080p.
    {
        const auto scene = SceneResolution::Size{640, 360}, after = SceneResolution::Size{1280, 720};
        targets.SetSize(scene, after);
        assert(targets.Size() == scene);
        const auto draw = [&](const SceneTargets::Target& t, std::array<float, 4> colour, SceneResolution::Size e) {
            const vk::RenderingAttachmentInfo a{.imageView=t.view,.imageLayout=t.layout,
                .loadOp=vk::AttachmentLoadOp::eClear,.storeOp=vk::AttachmentStoreOp::eStore,
                .clearValue=vk::ClearValue{.color={.float32=colour}}};
            auto cmd = scheduler.CommandBuffer();
            cmd.beginRendering({.renderArea={{0,0},{e.width,e.height}},.layerCount=1,
                .colorAttachmentCount=1,.pColorAttachments=&a}, dispatch);
            cmd.endRendering(dispatch);
        };
        const auto aspect = vk::ImageAspectFlagBits::eColor;
        const auto native_is = [&](u32 value) {
            runtime.Transit(&images[color_id], vk::ImageLayout::eTransferSrcOptimal,
                vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferRead);
            runtime.FlushBarriers();
            return pixel(images[color_id].GetImage(), aspect, vk::ImageLayout::eTransferSrcOptimal, 1919, 1079) == value;
        };
        clear_native(0xff000000);
        draw(targets.Attachment(color_id, cv), {1.f, 0.f, 0.f, 1.f}, scene); // the scene: red
        targets.SetPhase(true);
        assert(targets.Size() == after);
        // Sampled before anything is drawn after the scene: the scene's own proxy, no write back.
        assert(targets.ProxyCurrent(images[color_id]));
        const auto sampled = targets.SampleProxy(images[color_id], cv);
        assert(sampled);
        // Drawn into (not cleared): it holds what the scene left, at the output's size.
        auto t = targets.Attachment(color_id, cv);
        assert(pixel(t.image, aspect, t.layout, 1279, 719) == 0xff0000ff);
        draw(targets.Attachment(color_id, cv), {0.f, 1.f, 0.f, 1.f}, after); // after the scene: green
        // The next frame's scene size sees the newer picture, and so does the game.
        targets.SetPhase(false);
        auto c = targets.Read(color_id, cv);
        assert(pixel(c.image, aspect, c.layout, 639, 359) == 0xff00ff00);
        assert(native_is(0xff00ff00));
        // A write to the native image makes both stale.
        clear_native(0xffff0000);
        targets.SetPhase(true);
        t = targets.Attachment(color_id, cv);
        assert(pixel(t.image, aspect, t.layout, 1279, 719) == 0xffff0000);
        targets.SetPhase(false);
        c = targets.Read(color_id, cv);
        assert(pixel(c.image, aspect, c.layout, 639, 359) == 0xffff0000);
        // bbport: written whole by a transfer (TAA's write back below 1080p): the proxy is newest, the game's
        // picture gets it on its next read.
        targets.SetSize(after);
        clear_native(0xff000000);
        const auto put = targets.Overwrite(color_id, cv);
        assert(put.layout == vk::ImageLayout::eGeneral && targets.ProxyCurrent(images[color_id]));
        scheduler.CommandBuffer().clearColorImage(
            put.image, put.layout, vk::ClearColorValue{.float32 = std::array{0.f, 1.f, 0.f, 1.f}},
            vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1}, dispatch);
        assert(native_is(0xff00ff00));
        std::puts("Scene targets: proxy written by a transfer PASS");
        std::puts("Scene targets: two sizes in a frame PASS");

        // bbport: a target the draw replaces whole: neither the other size's proxy nor the native picture gets the
        // old content first. (The native picture is read as it lies, without asking for it.)
        const auto lies = [&] {
            return pixel(images[color_id].GetImage(), aspect, images[color_id].backing->state.layout, 1919, 1079);
        };
        targets.SetSize(scene, after);
        clear_native(0xff000000);
        draw(targets.Attachment(color_id, cv), {1.f, 0.f, 0.f, 1.f}, scene); // the scene: red, newer than the native
        targets.SetPhase(true);
        assert(targets.WouldCopy(images[color_id], 0) && targets.NativeStale(images[color_id]));
        t = targets.Attachment(color_id, cv, true); // replaced whole: no write back, no fill
        assert(lies() == 0xff000000);
        assert(!targets.WouldCopy(images[color_id], 0));
        draw(t, {1.f, 1.f, 0.f, 1.f}, after);
        assert(native_is(0xff00ffff)); // the new picture, resolved from the size it was drawn at
        targets.SetPhase(false);
        clear_native(0xff000000);
        draw(targets.Attachment(color_id, cv), {1.f, 0.f, 0.f, 1.f}, scene);
        assert(targets.NativeStale(images[color_id]));
        targets.NativeOverwrite(images[color_id]); // a whole draw at the native size follows
        assert(!targets.NativeStale(images[color_id]));
        runtime.Transit(&images[color_id], vk::ImageLayout::eColorAttachmentOptimal,
                        vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                        vk::AccessFlagBits2::eColorAttachmentWrite);
        runtime.FlushBarriers();
        assert(lies() == 0xff000000);
        std::puts("Scene targets: a replaced target is not copied PASS");

        // bbport: BbPassLoad::FacingKept against the driver: a full-screen strip in every corner order, both front
        // faces and both culled faces, with the viewport the right way up and upside down (as the game's).
        {
            const auto device = instance.GetDevice();
            static const u32 vert[] = {
#include "facing_vert.inc"
            };
            static const u32 frag[] = {
#include "facing_frag.inc"
            };
            const auto vs = CompileSPV(vert, device), fs = CompileSPV(frag, device);
            const vk::PushConstantRange range{vk::ShaderStageFlagBits::eVertex, 0, sizeof(float) * 8};
            const auto layout = Check<"facing layout">(device.createPipelineLayoutUnique(
                {.pushConstantRangeCount = 1, .pPushConstantRanges = &range}, nullptr, dispatch));
            const std::array stages{
                vk::PipelineShaderStageCreateInfo{.stage = vk::ShaderStageFlagBits::eVertex, .module = vs, .pName = "main"},
                vk::PipelineShaderStageCreateInfo{.stage = vk::ShaderStageFlagBits::eFragment, .module = fs, .pName = "main"}};
            const vk::Format format = vk::Format::eR8G8B8A8Unorm;
            const vk::PipelineRenderingCreateInfo rendering{.colorAttachmentCount = 1, .pColorAttachmentFormats = &format};
            const vk::PipelineVertexInputStateCreateInfo input{};
            const vk::PipelineInputAssemblyStateCreateInfo assembly{.topology = vk::PrimitiveTopology::eTriangleStrip};
            const vk::PipelineViewportStateCreateInfo viewports{.viewportCount = 1, .scissorCount = 1};
            const vk::PipelineMultisampleStateCreateInfo samples{.rasterizationSamples = vk::SampleCountFlagBits::e1};
            const vk::PipelineColorBlendAttachmentState write{.colorWriteMask =
                vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG | vk::ColorComponentFlagBits::eB |
                vk::ColorComponentFlagBits::eA};
            const vk::PipelineColorBlendStateCreateInfo blend{.attachmentCount = 1, .pAttachments = &write};
            const std::array dynamic{vk::DynamicState::eViewport, vk::DynamicState::eScissor};
            const vk::PipelineDynamicStateCreateInfo states{.dynamicStateCount = 2, .pDynamicStates = dynamic.data()};
            u32 kept_count = 0;
            for (u32 bits = 0; bits < 4; ++bits) {
                const bool cull_front = bits & 1, ccw = bits & 2;
                const vk::PipelineRasterizationStateCreateInfo raster{
                    .cullMode = cull_front ? vk::CullModeFlagBits::eFront : vk::CullModeFlagBits::eBack,
                    .frontFace = ccw ? vk::FrontFace::eCounterClockwise : vk::FrontFace::eClockwise,
                    .lineWidth = 1.0f};
                const auto pipeline = Check<"facing pipeline">(device.createGraphicsPipelineUnique(
                    {}, vk::GraphicsPipelineCreateInfo{
                        .pNext = &rendering, .stageCount = 2, .pStages = stages.data(), .pVertexInputState = &input,
                        .pInputAssemblyState = &assembly, .pViewportState = &viewports, .pRasterizationState = &raster,
                        .pMultisampleState = &samples, .pColorBlendState = &blend, .pDynamicState = &states,
                        .layout = *layout}, nullptr, dispatch));
                // Corner orders of a 16x16 rectangle whose shared edge is a diagonal (window coordinates).
                const std::array<BbPassLoad::Point, 4> at{{{0, 0}, {16, 0}, {0, 16}, {16, 16}}};
                for (const auto& order : {std::array{0, 1, 2, 3}, std::array{1, 0, 3, 2}, std::array{2, 0, 3, 1},
                                          std::array{0, 2, 1, 3}}) {
                    for (const bool flipped : {false, true}) {
                        const std::array<BbPassLoad::Point, 4> corners{at[order[0]], at[order[1]], at[order[2]], at[order[3]]};
                        assert(BbPassLoad::CoversTarget(BbPassLoad::Shape::TriangleStrip, corners, 16, 16));
                        const bool kept = BbPassLoad::FacingKept(corners, cull_front, !cull_front, ccw);
                        std::array<float, 8> ndc{};
                        for (u32 i = 0; i < 4; ++i) {
                            ndc[2 * i] = corners[i][0] / 8.0f - 1.0f;
                            ndc[2 * i + 1] = (flipped ? -1.0f : 1.0f) * (corners[i][1] / 8.0f - 1.0f);
                        }
                        targets.SetPhase(false);
                        const auto target = targets.Attachment(color_id, cv);
                        const vk::RenderingAttachmentInfo a{.imageView = target.view, .imageLayout = target.layout,
                            .loadOp = vk::AttachmentLoadOp::eClear, .storeOp = vk::AttachmentStoreOp::eStore,
                            .clearValue = vk::ClearValue{.color = {.float32 = std::array{0.f, 0.f, 0.f, 1.f}}}};
                        const auto cmd = scheduler.CommandBuffer();
                        cmd.beginRendering({.renderArea = {{0, 0}, {16, 16}}, .layerCount = 1,
                                            .colorAttachmentCount = 1, .pColorAttachments = &a}, dispatch);
                        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *pipeline, dispatch);
                        cmd.setViewport(0, vk::Viewport{0, flipped ? 16.f : 0.f, 16, flipped ? -16.f : 16.f, 0, 1}, dispatch);
                        cmd.setScissor(0, vk::Rect2D{{0, 0}, {16, 16}}, dispatch);
                        cmd.pushConstants(*layout, vk::ShaderStageFlagBits::eVertex, 0, sizeof(ndc), ndc.data(), dispatch);
                        cmd.draw(4, 1, 0, 0, dispatch);
                        cmd.endRendering(dispatch);
                        // Two points, one in each triangle: both drawn or both not.
                        const u32 low = pixel(target.image, aspect, target.layout, 3, 3);
                        const u32 high = pixel(target.image, aspect, target.layout, 14, 14);
                        assert(low == high && low == (kept ? 0xffffffffu : 0xff000000u));
                        kept_count += kept;
                    }
                }
            }
            assert(kept_count == 16); // half of the cases
            device.destroyShaderModule(vs);
            device.destroyShaderModule(fs);
            std::puts("Scene targets: a strip's facing as the driver culls it PASS");
        }
    }

    // Half-resolution mip chain (the game's bloom pyramid): one proxy per level, scaled by the
    // scene's factor, resolved into its own native level.
    auto hi = ci;
    hi.size = {960, 540, 1};
    hi.resources = {4, 1};
    const auto half_id = images.insert(instance, runtime, views, hi);
    const auto scene = SceneResolution::ForPreset(4); // 640x360 (x3 of 1080p)
    targets.SetSize(scene);
    auto& half = images[half_id];
    assert(targets.Eligible(half) && !targets.EligibleScene(half));
    assert((targets.ProxySize(half, 0) == SceneResolution::Size{320, 180}));
    assert((targets.ProxySize(half, 2) == SceneResolution::Size{80, 45}));
    auto lv = cv;
    lv.range.base.level = 2;
    const auto proxy = targets.Attachment(half_id, lv);
    {
        auto cmd = scheduler.CommandBuffer();
        const vk::RenderingAttachmentInfo color{.imageView=proxy.view,.imageLayout=proxy.layout,
            .loadOp=vk::AttachmentLoadOp::eClear,.storeOp=vk::AttachmentStoreOp::eStore,
            .clearValue=vk::ClearValue{.color={.float32=std::array{0.f,1.f,0.f,1.f}}}};
        cmd.beginRendering({.renderArea={{0,0},{80,45}},.layerCount=1,
            .colorAttachmentCount=1,.pColorAttachments=&color}, dispatch);
        cmd.endRendering(dispatch);
    }
    assert(targets.ProxyCurrent(half, 2, 1) && !targets.ProxyCurrent(half, 0, 4));
    // A native access resolves the level: its last texel (239, 134) is the proxy's colour.
    runtime.Transit(&half, vk::ImageLayout::eTransferSrcOptimal,
                    vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferRead);
    runtime.FlushBarriers();
    {
        scheduler.EndRendering();
        const auto cmd = scheduler.CommandBuffer();
        const vk::MemoryBarrier2 b{.srcStageMask=vk::PipelineStageFlagBits2::eAllCommands,
            .srcAccessMask=vk::AccessFlagBits2::eMemoryWrite,
            .dstStageMask=vk::PipelineStageFlagBits2::eTransfer,
            .dstAccessMask=vk::AccessFlagBits2::eTransferRead};
        cmd.pipelineBarrier2({.memoryBarrierCount=1,.pMemoryBarriers=&b}, dispatch);
        const vk::BufferImageCopy region{.imageSubresource={vk::ImageAspectFlagBits::eColor,2,0,1},
            .imageOffset={239,134,0},.imageExtent={1,1,1}};
        cmd.copyImageToBuffer(half.GetImage(), vk::ImageLayout::eTransferSrcOptimal, readback,
                              region, dispatch);
        scheduler.Finish();
        u32 result;
        std::memcpy(&result, ai.pMappedData, 4);
        assert(result == 0xff00ff00);
    }
    std::puts("Scene targets: half-resolution mip level proxy roundtrip PASS");
    scheduler.Finish();
    vmaDestroyBuffer(instance.GetAllocator(),readback,allocation);
}

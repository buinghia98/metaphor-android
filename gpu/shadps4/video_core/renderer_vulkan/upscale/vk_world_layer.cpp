// SPDX-License-Identifier: GPL-2.0-or-later
// PORT-PAD3 see vk_world_layer.h
#include "video_core/renderer_vulkan/upscale/vk_world_layer.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <utility>

#include "bbport_live.h"
#include "bbport_output.h"
#include "video_core/cache_storage.h"
#include "video_core/host_shaders/world_layer_comp.h"
#include "video_core/renderer_vulkan/upscale/metaphor_scene.h"
#include "video_core/renderer_vulkan/upscale/vk_native_fg.h"
#include "video_core/renderer_vulkan/upscale/vk_title_upscaler.h"
#include "video_core/renderer_vulkan/vk_gpu_profiler.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_platform.h"
#include "video_core/renderer_vulkan/vk_runtime.h"
#include "video_core/renderer_vulkan/vk_scene_resolution.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/renderer_vulkan/vk_shader_util.h"
#include "video_core/texture_cache/texture_cache.h"

namespace Vulkan {

namespace {

std::atomic<u32> live_samples{0};

constexpr auto LayerFormat = vk::Format::eR16G16B16A16Sfloat;
constexpr auto DepthLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal;

int Choice() {
    static const int started = [] {
        const char* env = std::getenv("BB_NATIVE_FG_WORLD");
        return env && *env ? std::atoi(env) : 0;
    }();
    const int now = BbLive::native_fg_world.load(std::memory_order_relaxed);
    return now < 0 ? started : now;
}

bool Smaa(u64 ps) {
    return std::ranges::find(Scene::MetaphorScene::SmaaPixel, ps) != Scene::MetaphorScene::SmaaPixel.end();
}

void Barrier(vk::CommandBuffer cmd) {
    const vk::MemoryBarrier2 barrier{
        .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
        .srcAccessMask = vk::AccessFlagBits2::eMemoryWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
        .dstAccessMask = vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite,
    };
    cmd.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &barrier});
}

} // namespace

u32 WorldLayer::Live() noexcept {
    return live_samples.load(std::memory_order_relaxed);
}

WorldLayer::WorldLayer(const Instance& instance_, Scheduler& scheduler_, VideoCore::TextureCache& texture_cache_,
                       Runtime& runtime_, SceneTargets& scene_targets_, TitleUpscaler& upscaler_)
    : instance{instance_}, device{instance_.GetDevice()}, scheduler{scheduler_}, texture_cache{texture_cache_},
      runtime{runtime_}, scene_targets{scene_targets_}, upscaler{upscaler_} {}

WorldLayer::~WorldLayer() = default;

void WorldLayer::Make(Target& target, vk::Format format, u32 samples, vk::ImageUsageFlags usage,
                      vk::ImageAspectFlags aspect) {
    target.view.reset();
    target.image = VideoCore::UniqueImage(device, instance.GetAllocator());
    target.image.Create(vk::ImageCreateInfo{
        .imageType = vk::ImageType::e2D,
        .format = format,
        .extent = {size.width, size.height, 1},
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = samples == 4 ? vk::SampleCountFlagBits::e4 : vk::SampleCountFlagBits::e1,
        .tiling = vk::ImageTiling::eOptimal,
        .usage = usage,
        .initialLayout = vk::ImageLayout::eUndefined,
    });
    target.view = Check(device.createImageViewUnique({
        .image = vk::Image(target.image),
        .viewType = vk::ImageViewType::e2D,
        .format = format,
        .subresourceRange = {aspect, 0, 1, 0, 1},
    }));
    const bool color = aspect == vk::ImageAspectFlagBits::eColor;
    const vk::ImageMemoryBarrier2 ready{
        .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
        .dstAccessMask = vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite,
        .oldLayout = vk::ImageLayout::eUndefined,
        .newLayout = color ? vk::ImageLayout::eGeneral : DepthLayout,
        .image = vk::Image(target.image),
        .subresourceRange = {aspect, 0, 1, 0, 1}};
    scheduler.CommandBuffer().pipelineBarrier2({.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &ready});
}

void WorldLayer::Ensure(vk::Format format, u32 samples) {
    using Usage = vk::ImageUsageFlagBits;
    if (!pipeline) {
        const std::array bindings{
            vk::DescriptorSetLayoutBinding{0, vk::DescriptorType::eCombinedImageSampler, 1, vk::ShaderStageFlagBits::eCompute},
            vk::DescriptorSetLayoutBinding{1, vk::DescriptorType::eStorageImage, 1, vk::ShaderStageFlagBits::eCompute},
        };
        set_layout = Check(device.createDescriptorSetLayoutUnique({
            .flags = vk::DescriptorSetLayoutCreateFlagBits::ePushDescriptorKHR,
            .bindingCount = u32(bindings.size()),
            .pBindings = bindings.data(),
        }));
        const vk::PushConstantRange push{vk::ShaderStageFlagBits::eCompute, 0, 12};
        layout = Check(device.createPipelineLayoutUnique({
            .setLayoutCount = 1,
            .pSetLayouts = &*set_layout,
            .pushConstantRangeCount = 1,
            .pPushConstantRanges = &push,
        }));
        const auto module = CompileSPV(WORLD_LAYER_COMP, device);
        pipeline = CreateComputePipeline(device, module, *layout);
        device.destroyShaderModule(module);
        linear = Check(device.createSamplerUnique({
            .magFilter = vk::Filter::eLinear,
            .minFilter = vk::Filter::eLinear,
            .mipmapMode = vk::SamplerMipmapMode::eNearest,
            .addressModeU = vk::SamplerAddressMode::eClampToEdge,
            .addressModeV = vk::SamplerAddressMode::eClampToEdge,
            .addressModeW = vk::SamplerAddressMode::eClampToEdge,
        }));
    }
    if (made != size) {
        if (layer.view) scheduler.Finish(); // another output: rare
        for (Target* t : {&layer, &layer4, &depth_own, &depth4}) t->view.reset();
        swapped.reset();
        made = size;
    }
    if (!layer.view) {
        Make(layer, LayerFormat, 1, Usage::eColorAttachment | Usage::eSampled | Usage::eTransferDst,
             vk::ImageAspectFlagBits::eColor);
        swapped = Check(device.createImageViewUnique({
            .image = vk::Image(layer.image),
            .viewType = vk::ImageViewType::e2D,
            .format = LayerFormat,
            .components = {.r = vk::ComponentSwizzle::eB, .b = vk::ComponentSwizzle::eR},
            .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
        }));
        std::printf("World layer: words and bubbles into a layer of %ux%u\n", size.width, size.height);
    }
    if (samples == 4 && !layer4.view) {
        Make(layer4, LayerFormat, 4, Usage::eColorAttachment | Usage::eTransferSrc | Usage::eTransferDst,
             vk::ImageAspectFlagBits::eColor);
        std::printf("World layer: with four samples a pixel\n");
    }
    if (format != depth_format && (depth_own.view || depth4.view)) {
        scheduler.Finish(); // the game's depth has another format: not seen
        depth_own.view.reset();
        depth4.view.reset();
    }
    depth_format = format;
    if (Target& own = samples == 4 ? depth4 : depth_own; !own.view) {
        const bool stencil = format == vk::Format::eD32SfloatS8Uint || format == vk::Format::eD24UnormS8Uint ||
                             format == vk::Format::eD16UnormS8Uint;
        Make(own, format, samples, Usage::eDepthStencilAttachment,
             stencil ? vk::ImageAspectFlagBits::eDepth | vk::ImageAspectFlagBits::eStencil
                     : vk::ImageAspectFlags{vk::ImageAspectFlagBits::eDepth});
    }
}

void WorldLayer::Open(VideoCore::ImageId color, VideoCore::ImageId depth, u32 samples) {
    scheduler.EndRendering();
    GpuStages mark{scheduler};
    mark("world layer: emptied, its depth");
    Ensure(texture_cache.GetImage(depth).backing->image.image_ci.format, samples);
    scheduler.Record([to = vk::Image(samples == 4 ? layer4.image : layer.image)](vk::CommandBuffer cmd) {
        Barrier(cmd);
        cmd.clearColorImage(to, vk::ImageLayout::eGeneral, vk::ClearColorValue{std::array{0.0f, 0.0f, 0.0f, 1.0f}},
                            vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1});
    });
    scene_targets.EnlargeDepth(depth, vk::Image(samples == 4 ? depth4.image : depth_own.image), {size.width, size.height}, samples);
    scheduler.Record([](vk::CommandBuffer cmd) { Barrier(cmd); });
    stage = Stage::Open;
    drawn_samples = samples;
    scene = color;
    picture = {};
}

void WorldLayer::Attach(RenderState& state) const {
    const bool four = drawn_samples == 4;
    auto& color = state.color_attachments[0];
    color = {};
    color.image_view = four ? *layer4.view : *layer.view;
    color.image_layout = vk::ImageLayout::eGeneral;
    state.num_color_attachments = 1;
    auto& depth = state.depth_stencil_attachment;
    depth.image_view = four ? *depth4.view : *depth_own.view;
    depth.image_layout = DepthLayout;
    state.width = size.width;
    state.height = size.height;
    state.num_layers = 1;
}

/// The layer over a picture, at the size its newest content has.
void WorldLayer::Compose(VideoCore::ImageId id) {
    scheduler.EndRendering();
    GpuStages mark{scheduler};
    mark("world layer: over the picture");
    auto& image = texture_cache.GetImage(id);
    u32 w = image.info.size.width, h = image.info.size.height;
    vk::ImageView to;
    if (scene_targets.ProxyCurrent(image)) {
        VideoCore::ImageViewInfo info;
        info.format = image.info.pixel_format;
        const auto size = scene_targets.ProxySize(image);
        w = size.width;
        h = size.height;
        to = scene_targets.Overwrite(id, info).view; // (its newest content is there already)
    } else {
        runtime.Transit(&image, vk::ImageLayout::eGeneral, vk::PipelineStageFlagBits2::eComputeShader,
                        vk::AccessFlagBits2::eShaderStorageRead | vk::AccessFlagBits2::eShaderStorageWrite);
        runtime.FlushBarriers();
        to = upscaler.StorageView(id);
    }
    const bool resolve = drawn_samples == 4;
    scheduler.Record([this, to, w, h, resolve, size = size](vk::CommandBuffer cmd) {
        Barrier(cmd);
        if (resolve) {
            const vk::ImageSubresourceLayers whole{vk::ImageAspectFlagBits::eColor, 0, 0, 1};
            const vk::ImageResolve region{.srcSubresource = whole, .dstSubresource = whole, .extent = {size.width, size.height, 1}};
            cmd.resolveImage(vk::Image(layer4.image), vk::ImageLayout::eGeneral, vk::Image(layer.image),
                             vk::ImageLayout::eGeneral, region);
            Barrier(cmd);
        }
        const std::array infos{
            vk::DescriptorImageInfo{*linear, *layer.view, vk::ImageLayout::eGeneral},
            vk::DescriptorImageInfo{{}, to, vk::ImageLayout::eGeneral},
        };
        const std::array writes{
            vk::WriteDescriptorSet{.dstBinding = 0, .descriptorCount = 1,
                                   .descriptorType = vk::DescriptorType::eCombinedImageSampler, .pImageInfo = &infos[0]},
            vk::WriteDescriptorSet{.dstBinding = 1, .descriptorCount = 1,
                                   .descriptorType = vk::DescriptorType::eStorageImage, .pImageInfo = &infos[1]},
        };
        const std::array<u32, 3> push{w, h, u32(w < size.width || h < size.height)};
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *pipeline);
        cmd.pushDescriptorSetKHR(vk::PipelineBindPoint::eCompute, *layout, 0, writes);
        cmd.pushConstants(*layout, vk::ShaderStageFlagBits::eCompute, 0, sizeof(push), push.data());
        cmd.dispatch((w + 15) / 16, (h + 15) / 16, 1);
        Barrier(cmd);
    });
}

void WorldLayer::Flush() {
    Compose(scene);
    stage = Stage::Empty;
    ++flushed;
    ++in_scene;
}

void WorldLayer::Before(const Scene::Draw& draw, VideoCore::ImageId color, VideoCore::ImageId depth, u32 samples) {
    if (samples) {
        if (stage != Stage::Empty && (stage != Stage::Open || drawn_samples != samples || scene != color)) Flush();
        if (stage == Stage::Empty) Open(color, depth, samples);
        ++draws;
        return;
    }
    const bool smaa = Smaa(draw.ps_hash);
    if (stage == Stage::Open) {
        if (smaa && upscaler.WaitsForSmaa()) {
            stage = Stage::Waits;
        } else {
            Flush();
        }
    }
    if (stage == Stage::Waits && draw.ps_hash == Scene::MetaphorScene::SmaaPixel[2]) picture = color;
    if (draw.ps_hash == ColorTable) {
        table = window = true;
        in_scene = 0;
        scene = color;
    } else if (smaa) {
        window = false;
        upscaler.WordsApart(on_now && table && in_scene == 0);
    } else if (window) {
        ++in_scene;
        ++left;
        if (Live() && unknown_told < 40) {
            ++unknown_told;
            std::printf("World layer: a draw left in the scene: vs %08llx ps %08llx n %u, targets %u, depth write %d, blend %d%s\n",
                        (unsigned long long)draw.vs_hash, (unsigned long long)draw.ps_hash, draw.elements,
                        draw.color_targets, int(draw.depth_write), int(draw.blend), color == scene ? "" : ", another target");
        }
    }
}

void WorldLayer::After(const Scene::Draw& draw, bool writes) {
    if (stage != Stage::Waits || !picture || !writes || Smaa(draw.ps_hash)) return;
    Compose(picture);
    stage = Stage::Empty;
    ++with;
}

WorldLayer::ForGenerator WorldLayer::Taken() const noexcept {
    const bool there = stage == Stage::Waits && picture;
    return {there ? *layer.view : vk::ImageView{}, there ? *swapped : vk::ImageView{}, on_now && table && in_scene == 0};
}

void WorldLayer::FrameStart() {
    ++frames;
    lost += stage != Stage::Empty;
    if (on_now) {
        // Four for a frame that could not keep its words apart, one back for a good one: 8 in a row, or every second to
        // fourth one for some seconds, and the words stay in the scene for a while. Each time longer, until it held.
        const bool fault = stage != Stage::Empty || in_scene != 0;
        faults = fault ? faults + 4 : faults - std::min(faults, 1u);
        held = fault ? 0 : held + 1;
        if (held >= 600) rest = 120;
        if (faults >= 32) {
            std::printf("World layer: set aside for %u frames: draws it cannot take between the colour table and SMAA\n", rest);
            resting = rest;
            rest = std::min(2 * rest, 3840u);
            faults = held = 0;
        }
    }
    resting -= std::min(resting, 1u);
    no_table += !table;
    stage = Stage::Empty;
    table = window = false;
    in_scene = 0;
    const int choice = Choice();
    // With frames generated, only when the generator can put the layer over them (native_fg_layer).
    static const bool tagged = *Storage::DataBase::NameTag() != 0; // (its pipelines are not for the release's cache)
    if (choice > 0 && !tagged && !std::exchange(refused, true)) std::printf("World layer: none without BB_CACHE_TAG\n");
    const bool on = choice > 0 && tagged && !resting && upscaler.SmaaFirst() && (!NativeFg::Wanted() || NativeFg::TakesLayers());
    on_now = on;
    if (on) size = BbOutput::Drawn(); // (with SGSR 1 only at the full one: SmaaFirst)
    live_samples.store(!on ? 0 : choice == 2 ? 4 : 1, std::memory_order_relaxed);
    upscaler.WordsApart(false);
    Report();
}

void WorldLayer::Report() {
    const auto now = std::chrono::steady_clock::now();
    if (now - told < std::chrono::seconds(5)) return;
    told = now;
    if (draws || flushed || lost || Live()) {
        std::printf("World layer (%u): %u frames, %u with words, %u draws; %u draws left in the scene, %u times put into the small "
                    "picture, %u lost, %u frames without the colour table\n",
                    Live(), frames, with, draws, left, flushed, lost, no_table);
        std::fflush(stdout);
    }
    frames = with = draws = left = flushed = lost = no_table = 0;
}

} // namespace Vulkan

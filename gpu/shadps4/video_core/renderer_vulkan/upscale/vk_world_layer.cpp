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

/// 0 the generated frame's words as in the real one, 1 half-way, 2 and their places in the log.
int Moving() {
    static const int started = [] {
        const char* env = std::getenv("BB_NATIVE_FG_WORLD_MOVE");
        return env && *env ? std::atoi(env) : 1;
    }();
    const int now = BbLive::native_fg_world_move.load(std::memory_order_relaxed);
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

void WorldLayer::Make(Target& target, vk::Format format, u32 samples, u32 high, vk::ImageUsageFlags usage,
                      vk::ImageAspectFlags aspect) {
    target.view.reset();
    target.image = VideoCore::UniqueImage(device, instance.GetAllocator());
    target.image.Create(vk::ImageCreateInfo{
        .imageType = vk::ImageType::e2D,
        .format = format,
        .extent = {size.width, size.height * high, 1},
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

vk::UniqueImageView WorldLayer::Swapped(const Target& target) const {
    return Check(device.createImageViewUnique({
        .image = vk::Image(target.image),
        .viewType = vk::ImageViewType::e2D,
        .format = LayerFormat,
        .components = {.r = vk::ComponentSwizzle::eB, .b = vk::ComponentSwizzle::eR},
        .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
    }));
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
    if (made != size || made_rows != rows) {
        if (layer.view) scheduler.Finish(); // another output, or the switch: rare
        swapped.reset();
        between_swapped.reset();
        for (Target* t : {&layer, &layer4, &depth_own, &depth4, &between, &tall}) {
            t->view.reset();
            t->image = VideoCore::UniqueImage(device, instance.GetAllocator());
        }
        made = size;
        made_rows = rows;
    }
    constexpr auto Read = Usage::eSampled | Usage::eTransferDst, Drawn = Usage::eColorAttachment | Usage::eTransferSrc | Usage::eTransferDst;
    if (!layer.view) {
        Make(layer, LayerFormat, 1, 1, Usage::eColorAttachment | Read, vk::ImageAspectFlagBits::eColor);
        swapped = Swapped(layer);
        std::printf("World layer: words and bubbles into a layer of %ux%u%s\n", size.width, size.height,
                    rows == 2 ? ", and into another half-way for the generated frame" : "");
    }
    if (rows == 2 && !between.view) {
        Make(between, LayerFormat, 1, 1, Read, vk::ImageAspectFlagBits::eColor);
        between_swapped = Swapped(between);
    }
    if (rows == 2 && samples != 4 && !tall.view) {
        Make(tall, LayerFormat, 1, rows, Drawn, vk::ImageAspectFlagBits::eColor);
    }
    if (samples == 4 && !layer4.view) {
        Make(layer4, LayerFormat, 4, rows, Drawn, vk::ImageAspectFlagBits::eColor);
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
        Make(own, format, samples, rows, Usage::eDepthStencilAttachment,
             stencil ? vk::ImageAspectFlagBits::eDepth | vk::ImageAspectFlagBits::eStencil
                     : vk::ImageAspectFlags{vk::ImageAspectFlagBits::eDepth});
    }
}

void WorldLayer::Open(VideoCore::ImageId color, VideoCore::ImageId depth, u32 samples) {
    scheduler.EndRendering();
    GpuStages mark{scheduler};
    mark("world layer: emptied, its depth");
    Ensure(texture_cache.GetImage(depth).backing->image.image_ci.format, samples);
    scheduler.Record([to = vk::Image(samples == 4 ? layer4.image : rows == 2 ? tall.image : layer.image)](vk::CommandBuffer cmd) {
        Barrier(cmd);
        cmd.clearColorImage(to, vk::ImageLayout::eGeneral, vk::ClearColorValue{std::array{0.0f, 0.0f, 0.0f, 1.0f}},
                            vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1});
    });
    scene_targets.EnlargeDepth(depth, vk::Image(samples == 4 ? depth4.image : depth_own.image), {size.width, size.height}, samples, rows);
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
    color.image_view = four ? *layer4.view : rows == 2 ? *tall.view : *layer.view;
    color.image_layout = vk::ImageLayout::eGeneral;
    state.num_color_attachments = 1;
    auto& depth = state.depth_stencil_attachment;
    depth.image_view = four ? *depth4.view : *depth_own.view;
    depth.image_layout = DepthLayout;
    state.width = size.width;
    state.height = size.height * rows;
    state.num_layers = 1;
}

void WorldLayer::Move(u64 vs_hash, u64 ps_hash, u32 elements, float* constants, u32 count) {
    if (!constants || count < 32 || !WorldBetween::Knows(vs_hash)) {
        ++moved[size_t(WorldBetween::How::Stays)];
        if (unknown_programs++ < 8) {
            std::printf("World layer: no half-way place for vs %08llx ps %08llx n %u: %s\n", (unsigned long long)vs_hash,
                        (unsigned long long)ps_hash, elements, WorldBetween::Knows(vs_hash) ? "its constants cannot be read" : "its program is not known");
        }
        return;
    }
    WorldBetween::Mat world, clip;
    std::copy_n(constants, 16, world.begin());
    std::copy_n(constants + 16, 16, clip.begin());
    const auto placed = places.Place(vs_hash, ps_hash, elements, world, clip);
    std::copy_n(placed.clip.begin(), 16, constants + 16);
    ++moved[size_t(placed.how)];
    const auto x = [&](float v) { return (0.5f + 0.5f * v) * float(size.width); };
    const auto y = [&](float v) { return (0.5f - 0.5f * v) * float(size.height); };
    most_moved = std::max({most_moved, std::abs(x(placed.now[0]) - x(placed.before[0])), std::abs(y(placed.now[1]) - y(placed.before[1]))});
    if (Moving() == 2) {
        std::printf("World place: f %llu vs %08llx n %u how %u before %.2f %.2f between %.2f %.2f now %.2f %.2f\n",
                    (unsigned long long)frame_count, (unsigned long long)vs_hash, elements, u32(placed.how), x(placed.before[0]),
                    y(placed.before[1]), x(placed.between[0]), y(placed.between[1]), x(placed.now[0]), y(placed.now[1]));
    }
}

/// The layer over a picture, at the size its newest content has. `for_generator`: and the one half-way made ready.
void WorldLayer::Compose(VideoCore::ImageId id, bool for_generator) {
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
    const u32 pictures = for_generator ? rows : 1;
    scheduler.Record([this, to, w, h, resolve, pictures, both = rows == 2, size = size](vk::CommandBuffer cmd) {
        Barrier(cmd);
        const vk::ImageSubresourceLayers whole{vk::ImageAspectFlagBits::eColor, 0, 0, 1};
        for (u32 row = 0; row < pictures && (resolve || both); ++row) {
            const vk::Offset3D from{0, s32(row * size.height), 0};
            const vk::Extent3D extent{size.width, size.height, 1};
            const vk::Image target{row ? between.image : layer.image};
            if (resolve) {
                cmd.resolveImage(vk::Image(layer4.image), vk::ImageLayout::eGeneral, target, vk::ImageLayout::eGeneral,
                                 vk::ImageResolve{.srcSubresource = whole, .srcOffset = from, .dstSubresource = whole, .extent = extent});
            } else {
                cmd.copyImage(vk::Image(tall.image), vk::ImageLayout::eGeneral, target, vk::ImageLayout::eGeneral,
                              vk::ImageCopy{.srcSubresource = whole, .srcOffset = from, .dstSubresource = whole, .extent = extent});
            }
        }
        if (resolve || both) Barrier(cmd);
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
    Compose(scene, false);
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
        if (smaa && (upscaler.WaitsForSmaa() || (afterwards && upscaler.SceneDone()))) {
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
    Compose(picture, true);
    stage = Stage::Empty;
    ++with;
}

WorldLayer::ForGenerator WorldLayer::Taken() const noexcept {
    const bool there = stage == Stage::Waits && picture;
    const bool two = there && rows == 2;
    return {there ? *layer.view : vk::ImageView{}, there ? *swapped : vk::ImageView{}, on_now && table && in_scene == 0,
            two ? *between.view : vk::ImageView{}, two ? *between_swapped : vk::ImageView{}};
}

void WorldLayer::FrameStart() {
    ++frames;
    ++frame_count;
    places.NextFrame();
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
    const bool move = Moving() > 0 && NativeFg::Wanted();
    afterwards = move && !upscaler.SmaaFirst() && upscaler.WordsAfterwards();
    const bool on = choice > 0 && tagged && !resting && (upscaler.SmaaFirst() || afterwards) && (!NativeFg::Wanted() || NativeFg::TakesLayers());
    on_now = on;
    rows = move ? 2 : 1;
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
        if (moved[0] || moved[1] || moved[2]) {
            std::printf("World layer half-way%s: %u draws by their own last place, %u by the camera, %u not moved; farthest step %.1f pixels\n",
                        afterwards ? " (after the upscale)" : "", moved[0], moved[1], moved[2], most_moved);
        }
        std::fflush(stdout);
    }
    std::ranges::fill(moved, 0u);
    most_moved = 0.0f;
    frames = with = draws = left = flushed = lost = no_table = 0;
}

} // namespace Vulkan

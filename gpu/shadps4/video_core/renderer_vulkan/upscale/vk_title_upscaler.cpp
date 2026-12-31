// SPDX-License-Identifier: GPL-2.0-or-later
#include "common/scope_exit.h"
#include "bbport_output.h"
#include "video_core/renderer_vulkan/bb_effects.h"
#include "bbport_live.h"
#include "video_core/renderer_vulkan/vk_gpu_profiler.h"
#include "video_core/renderer_vulkan/upscale/vk_title_upscaler.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <utility>

#include <vk_mem_alloc.h>

#include "bbport_settings.h"
#include "bbport_smaa_size.h"
#include "shader_recompiler/info.h"
#include "video_core/host_shaders/scene_sides_comp.h"
#include "video_core/host_shaders/scene_write_comp.h"
#include "video_core/host_shaders/sgsr1_comp.h"
#include "video_core/host_shaders/upscale_reactive_comp.h"
#include "video_core/renderer_vulkan/upscale/vk_native_fg.h"
#include "video_core/renderer_vulkan/upscale/metaphor_scene.h"
#include "video_core/renderer_vulkan/upscale/vk_upscale_core.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_object_motion.h"
#include "video_core/renderer_vulkan/vk_platform.h"
#include "video_core/renderer_vulkan/vk_runtime.h"
#include "video_core/renderer_vulkan/vk_scene_resolution.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/renderer_vulkan/vk_shader_util.h"
#include "video_core/texture_cache/texture_cache.h"

namespace Vulkan {

namespace {
/// PORT-PAD3 graphics.state sgsr_smaa, BB_SGSR_SMAA (bbport_live.h).
enum SgsrSmaa : int { SmaaAfter = 0, SmaaBefore = 1, SmaaNone = 2 };
int SgsrSmaaPlace() {
    static const int started = [] {
        const char* env = std::getenv("BB_SGSR_SMAA");
        return env && env[0] >= '0' && env[0] <= '2' ? env[0] - '0' : int(SmaaBefore);
    }();
    const int live = BbLive::sgsr_smaa.load(std::memory_order_relaxed);
    return live < 0 ? started : live;
}
/// scene_write.comp `light`: the linear luminance from which a texel counts as a light.
constexpr float SceneLight = 3.0f;
/// scene_write.comp `apart_from`: the squared distance of the two sides' squashed colours from which
/// an edge's colour is made one side's: every edge. (0.04, against dashed lines, left white outlines round figures
/// on the device: docs/mt/upscale.md.)
constexpr float SceneUnmixFrom = 0.0001f;
} // namespace

namespace {

constexpr u32 OutputWidth = 1920, OutputHeight = 1080;

bool FloatColor(vk::Format format) {
    return format == vk::Format::eR16G16B16A16Sfloat ||
           format == vk::Format::eB10G11R11UfloatPack32;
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

void Blit(vk::CommandBuffer cmd, vk::Image from, vk::Image to, u32 width, u32 height) {
    const vk::ImageSubresourceLayers layers{vk::ImageAspectFlagBits::eColor, 0, 0, 1};
    const std::array<vk::Offset3D, 2> box{{{0, 0, 0}, {s32(width), s32(height), 1}}};
    const vk::ImageBlit region{layers, box, layers, box};
    cmd.blitImage(from, vk::ImageLayout::eGeneral, to, vk::ImageLayout::eGeneral, region,
                  vk::Filter::eNearest);
}

} // namespace

TitleUpscaler::TitleUpscaler(const Instance& instance_, Scheduler& scheduler_,
                             VideoCore::TextureCache& texture_cache_, Runtime& runtime_,
                             SceneTargets& scene_targets_,
                             std::unique_ptr<Scene::TitleScene> scene_)
    : instance{instance_}, scheduler{scheduler_}, texture_cache{texture_cache_},
      runtime{runtime_}, scene_targets{scene_targets_}, scene{std::move(scene_)} {
    if (const char* env = std::getenv("BB_SCENE_VIEW")) {
        view_mode = std::atoi(env);
    }
    const auto device = instance.GetDevice();
    const auto make = [&](std::span<const u32> code, std::initializer_list<vk::DescriptorType> types,
                          u32 push_size, vk::UniqueDescriptorSetLayout& set_layout,
                          vk::UniquePipelineLayout& layout, vk::UniquePipeline& pipeline) {
        std::array<vk::DescriptorSetLayoutBinding, 9> bindings{};
        u32 n = 0;
        for (const auto type : types) {
            bindings[n] = {.binding = n,
                           .descriptorType = type,
                           .descriptorCount = 1,
                           .stageFlags = vk::ShaderStageFlagBits::eCompute};
            ++n;
        }
        set_layout = Check(device.createDescriptorSetLayoutUnique({
            .flags = vk::DescriptorSetLayoutCreateFlagBits::ePushDescriptorKHR,
            .bindingCount = n,
            .pBindings = bindings.data(),
        }));
        const vk::PushConstantRange push{vk::ShaderStageFlagBits::eCompute, 0, push_size};
        layout = Check(device.createPipelineLayoutUnique({
            .setLayoutCount = 1,
            .pSetLayouts = &*set_layout,
            .pushConstantRangeCount = push_size ? 1u : 0u,
            .pPushConstantRanges = push_size ? &push : nullptr,
        }));
        const auto module = CompileSPV(code, device);
        pipeline = CreateComputePipeline(device, module, *layout);
        device.destroyShaderModule(module);
    };
    using enum vk::DescriptorType;
    make(SCENE_WRITE_COMP,
         {eSampledImage, eStorageImage, eSampledImage, eSampledImage, eStorageImage, eSampledImage,
          eSampledImage, eStorageImage, eSampledImage},
         32, write_layout, write_pipeline_layout, write_pipeline);
    make(UPSCALE_REACTIVE_COMP, {eStorageImage, eStorageImage, eStorageImage}, 12,
         reactive_layout, reactive_pipeline_layout, reactive_pipeline);
    make(SGSR1_COMP, {eCombinedImageSampler, eStorageImage}, 20, sgsr_layout, sgsr_pipeline_layout, sgsr_pipeline);
    sgsr_sampler = Check(device.createSamplerUnique({
        .magFilter = vk::Filter::eLinear,
        .minFilter = vk::Filter::eLinear,
        .mipmapMode = vk::SamplerMipmapMode::eNearest,
        .addressModeU = vk::SamplerAddressMode::eClampToEdge,
        .addressModeV = vk::SamplerAddressMode::eClampToEdge,
        .addressModeW = vk::SamplerAddressMode::eClampToEdge,
    }));
    make(SCENE_SIDES_COMP, {eSampledImage, eStorageImage}, 0, sides_layout, sides_pipeline_layout,
         sides_pipeline);
    std::printf("Scene: upscaling for %s by its passes (BB_SCENE_LOG=1 shows what is found)\n",
                scene->Name());
}

TitleUpscaler::~TitleUpscaler() = default;

bool TitleUpscaler::RasterScaling() const noexcept {
    return (whole_frame || after_small || (active && !done && !span.ended)) && scene_targets.Reduced();
}

bool TitleUpscaler::UpscaledFromSmaller() const noexcept {
    // PORT-PAD3: SGSR 1 smooths nothing, so the game's SMAA is not left out after it (but by choice).
    if (mode == BbSettings::UpscalerSgsr1 && !taa && SgsrSmaaPlace() != SmaaNone) return false;
    return active && done && from_smaller;
}

SceneResolution::Size TitleUpscaler::SmaaSize() const {
    if (DrawnSmall()) return BbOutput::Drawn();
    return tone_output && RasterScaling() ? scene_targets.Size() : SceneResolution::Size{};
}

bool TitleUpscaler::SmaaFirst() const {
    if (watching) return blend_known && !blend_unfit;
    return active && !taa && mode == BbSettings::UpscalerSgsr1 && blend_known && !blend_unfit &&
           SgsrSmaaPlace() == SmaaBefore && scene_targets.Reduced() && BbOutput::Shape() == 1.0f &&
           BbOutput::Drawn() == SceneResolution::Size{};
}

bool TitleUpscaler::WordsAfterwards() const {
    return active && (taa || mode != BbSettings::UpscalerSgsr1) && blend_known && blend_late && BbOutput::Shape() == 1.0f;
}

vk::ImageView TitleUpscaler::StorageView(VideoCore::ImageId id) {
    return View(id, texture_cache.GetImage(id).info.pixel_format, vk::ImageAspectFlagBits::eColor);
}

bool TitleUpscaler::SmaaReadsSmall() const {
    static const int started = [] {
        const char* env = std::getenv("BB_SMAA_SMALL");
        return env && env[0] >= '0' && env[0] <= '2' ? env[0] - '0' : 2;
    }();
    const int live = BbLive::smaa_small.load(std::memory_order_relaxed);
    return SmaaSize() != SceneResolution::Size{} &&
           BbSmaaSize::ReadsSmall(live < 0 ? started : live, mode == BbSettings::UpscalerSgsr1 && !taa, DrawnSmall());
}

// bbport: on a screen that is not 16:9 the picture that is shown has fewer points than the game's 1920x1080
// (1240x1080: two thirds): the upscaler makes it at that size, into the picture's proxy of the passes after the scene,
// and nothing is made at 1920x1080 to be shrunk. (16:9: none, the output is the game's own size.)
static SceneResolution::Size ShownSize() {
    return BbOutput::Shape() != 1.0f ? BbOutput::Drawn() : SceneResolution::Size{};
}

static u32 ShownWidth() {
    const auto shown = ShownSize();
    return shown == SceneResolution::Size{} ? OutputWidth : shown.width;
}

float TitleUpscaler::MipBias() const {
    // (TAA draws at the output's own size: the textures' own levels are the right ones.)
    if (!active || done || taa) return 0.0f;
    const float ratio = std::log2(float(scene_targets.Size().width) / float(ShownWidth()));
    if (mode == BbSettings::UpscalerGsr2 || mode == BbSettings::UpscalerSgsr1) return ratio;
    return ratio - (mode == BbSettings::UpscalerTaa ? 0.5f : 1.0f);
}

void TitleUpscaler::OnDraw(const Scene::Draw& draw, const Shader::Info* ps,
                           VideoCore::ImageId color, VideoCore::ImageId depth) {
    current_draw = draw;
    draw_jitter = {};
    span.Draw(draw.color_targets, draw.depth_id != 0, draw.width, draw.height, OutputWidth,
              OutputHeight);
    scene->OnDraw(draw);
    const auto& frame = scene->Frame();
    // Live (graphics.state scene_prepass), BB_SCENE_PREPASS=0: the pre-pass at the native size as
    // before.
    static const bool prepass_started = [] {
        const char* env = std::getenv("BB_SCENE_PREPASS");
        return !env || env[0] != '0';
    }();
    const int prepass_live = BbLive::scene_prepass.load(std::memory_order_relaxed);
    if (prepass_live < 0 ? prepass_started : prepass_live != 0) {
        span.Prepass(draw, frame.depth_id, OutputWidth, OutputHeight, done);
    }
    if (active && !done && scene_targets.Reduced() && draw.depth_id &&
        draw.depth_id == frame.depth_id && draw.Geometry()) {
        if (span.ended) {
            span.depth_before = span.depth_before || draw.depth_write;
        } else if (span.depth_before) {
            span.depth_before = false;
            static u32 told = 0;
            if (told++ % 600 == 0) {
                std::printf("Scene: depth written at the native size before the scene opened, "
                            "then tested reduced (first reduced draw: vs %08llx ps %08llx)\n",
                            (unsigned long long)draw.vs_hash, (unsigned long long)draw.ps_hash);
            }
        }
    }
    if (draw.depth_id && draw.depth_id == frame.depth_id) {
        depth_id = depth;
        scene_started = scene_started || !done;
        if (color) color_id = color;
    }
    const bool sgsr = active && !taa && mode == BbSettings::UpscalerSgsr1; // PORT-PAD3
    // (Watching for Native FG goes the same way: what it takes is the picture after SMAA.)
    const bool after_smaa = watching || (sgsr && SgsrSmaaPlace() == SmaaBefore);
    const bool blend = draw.ps_hash == Scene::MetaphorScene::SmaaPixel[2];
    if (blend) {
        blend_seen = true;
        blend_late = done;
    }
    // PORT-PAD3 SGSR 1: a spatial upscaler wants a picture that is already anti-aliased, and it sharpens the steps SMAA
    // looks for. So the tone mapping's output stays small until the SMAA blend pass has been drawn from it; the
    // picture taken is then that pass's target. (Only when the frame before had the pass.)
    if (tone_output && after_smaa && !blend_drawn && blend_known && !blend_unfit) {
        if (!blend) return;
        if (AfterTone(color)) {
            tone_output = color;
            blend_drawn = true;
            return;
        }
        // A target that cannot be taken: the upscale here, before the blend, and from the next frame on before SMAA.
        blend_unfit = true;
        std::printf("Scene: %s cannot take the SMAA blend's target: SMAA runs after it\n", sgsr ? "SGSR 1" : "Native FG");
    }
    // bbport AfterTone: the tone mapping has been drawn (at the render size); this is the draw after it.
    if (tone_output) {
        took_blend = std::exchange(blend_drawn, false);
        Run(nullptr, std::exchange(tone_output, {}));
        return;
    }
    if ((!active && !watching) || done) {
        // Detection goes on also while nothing is upscaled.
        if (ps) scene->IsSceneEnd(draw);
        return;
    }
    // bbport: where the upscaler takes the picture: the tone mapping's input here, or its output one draw later
    // (AfterTone, always so for TAA).
    if (ps && scene->IsSceneEnd(draw)) {
        if (AfterTone(color)) {
            tone_output = color;
        } else if (taa) {
            // TAA has no other place: the game's SMAA from the next frame on.
            taa_unfit = true;
            std::printf("Scene: TAA cannot take the tone mapping's output here: the game's SMAA stays\n");
        } else {
            Run(ps, {});
        }
        return;
    }
    if (!taa && !sgsr && !watching && !snapshot_taken && BbSettings::Get().reactive && scene->IsBlendedScene(draw)) {
        Snapshot();
    }
    if (scene->Jitters(draw)) {
        ++jittered;
        draw_jitter = jitter;
    }
}

void TitleUpscaler::OnConstants(const float* data, size_t bytes) {
    scene->OnConstants(data, bytes, current_draw);
}

vk::ImageView TitleUpscaler::View(VideoCore::ImageId id, vk::Format format,
                                  vk::ImageAspectFlags aspect) {
    auto& image = texture_cache.GetImage(id);
    const vk::Image handle = image.GetImage();
    for (auto& entry : views) {
        if (entry.view && entry.uid == image.image_uid && entry.image == handle &&
            entry.format == format) {
            return *entry.view;
        }
    }
    auto& entry = views[next_view++ % views.size()];
    if (entry.view) {
        scheduler.DeferOperation([view = std::move(entry.view)]() mutable { view.reset(); });
    }
    entry = {image.image_uid, handle, format,
             Check(instance.GetDevice().createImageViewUnique(
                 {.image = handle,
                  .viewType = vk::ImageViewType::e2D,
                  .format = format,
                  .subresourceRange = {aspect, 0, 1, 0, 1}}))};
    return *entry.view;
}

VideoCore::ImageId TitleUpscaler::SceneColorOf(const Shader::Info& ps) {
    // The picture the scene-ending pass reads: its full-size floating point texture.
    for (const auto& resource : ps.images) {
        const auto sharp = resource.GetSharp(ps);
        if (!sharp.Address() || sharp.width + 1 != OutputWidth || sharp.height + 1 != OutputHeight) {
            continue;
        }
        VideoCore::TextureCache::ImageDesc desc{sharp, resource};
        const auto id = texture_cache.FindImage(desc);
        if (id && FloatColor(texture_cache.GetImage(id).info.pixel_format)) {
            return id;
        }
    }
    return {};
}

void TitleUpscaler::Ensure(u32 width, u32 height) {
    if (opaque_view && width == mask_width && height == mask_height) {
        return;
    }
    scheduler.Finish();
    const auto device = instance.GetDevice();
    const auto make = [&](VideoCore::UniqueImage& image, vk::UniqueImageView& view,
                          vk::Format format) {
        view.reset();
        image = VideoCore::UniqueImage(device, instance.GetAllocator());
        image.Create(vk::ImageCreateInfo{
            .imageType = vk::ImageType::e2D,
            .format = format,
            .extent = {width, height, 1},
            .mipLevels = 1,
            .arrayLayers = 1,
            .samples = vk::SampleCountFlagBits::e1,
            .tiling = vk::ImageTiling::eOptimal,
            .usage = vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled |
                     vk::ImageUsageFlagBits::eTransferDst,
            .initialLayout = vk::ImageLayout::eUndefined,
        });
        view = Check(device.createImageViewUnique({
            .image = vk::Image(image),
            .viewType = vk::ImageViewType::e2D,
            .format = format,
            .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
        }));
    };
    make(opaque, opaque_view, vk::Format::eR16G16B16A16Sfloat);
    make(after, after_view, vk::Format::eR16G16B16A16Sfloat);
    make(mask, mask_view, vk::Format::eR8Unorm);
    mask_width = width;
    mask_height = height;
    const auto cmd = scheduler.CommandBuffer();
    std::array<vk::ImageMemoryBarrier2, 3> barriers{};
    u32 n = 0;
    for (const vk::Image image : {vk::Image(opaque), vk::Image(after), vk::Image(mask)}) {
        barriers[n++] = {.dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
                         .dstAccessMask = vk::AccessFlagBits2::eMemoryRead |
                                          vk::AccessFlagBits2::eMemoryWrite,
                         .oldLayout = vk::ImageLayout::eUndefined,
                         .newLayout = vk::ImageLayout::eGeneral,
                         .image = image,
                         .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1}};
    }
    cmd.pipelineBarrier2({.imageMemoryBarrierCount = n, .pImageMemoryBarriers = barriers.data()});
}

void TitleUpscaler::Snapshot() {
    if (!color_id) return;
    auto& color = texture_cache.GetImage(color_id);
    if (!FloatColor(color.info.pixel_format)) return;
    const bool reduced = scene_targets.Reduced() && scene_targets.EligibleScene(color);
    const u32 w = reduced ? scene_targets.Size().width : color.info.size.width;
    const u32 h = reduced ? scene_targets.Size().height : color.info.size.height;
    scheduler.EndRendering();
    Ensure(w, h);
    GpuStages stage{scheduler};
    stage("upscaler opaque snapshot");
    vk::Image source = color.GetImage();
    if (reduced) {
        VideoCore::ImageViewInfo info;
        info.format = color.info.pixel_format;
        source = scene_targets
                     .Read(color_id, info, vk::PipelineStageFlagBits2::eTransfer,
                           vk::AccessFlagBits2::eTransferRead)
                     .image;
    } else {
        runtime.Transit(&color, vk::ImageLayout::eGeneral,
                        vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferRead);
        runtime.FlushBarriers();
    }
    const auto cmd = scheduler.CommandBuffer();
    Barrier(cmd);
    Blit(cmd, source, vk::Image(opaque), w, h);
    Barrier(cmd);
    snapshot_taken = true;
}

bool TitleUpscaler::RecordReactive(vk::Image color, vk::ImageView& out) {
    const auto cmd = scheduler.CommandBuffer();
    Barrier(cmd);
    Blit(cmd, color, vk::Image(after), mask_width, mask_height);
    Barrier(cmd);
    const auto& settings = BbSettings::Get();
    const std::array<float, 3> params{settings.reactive_scale, settings.reactive_max,
                                      settings.reactive_threshold};
    const std::array<vk::DescriptorImageInfo, 3> infos{{
        {.imageView = *opaque_view, .imageLayout = vk::ImageLayout::eGeneral},
        {.imageView = *after_view, .imageLayout = vk::ImageLayout::eGeneral},
        {.imageView = *mask_view, .imageLayout = vk::ImageLayout::eGeneral},
    }};
    std::array<vk::WriteDescriptorSet, 3> writes{};
    for (u32 i = 0; i < 3; ++i) {
        writes[i] = {.dstBinding = i,
                     .descriptorCount = 1,
                     .descriptorType = vk::DescriptorType::eStorageImage,
                     .pImageInfo = &infos[i]};
    }
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *reactive_pipeline);
    cmd.pushDescriptorSetKHR(vk::PipelineBindPoint::eCompute, *reactive_pipeline_layout, 0, writes);
    cmd.pushConstants(*reactive_pipeline_layout, vk::ShaderStageFlagBits::eCompute, 0,
                      sizeof(params), params.data());
    cmd.dispatch((mask_width + 7) / 8, (mask_height + 7) / 8, 1);
    Barrier(cmd);
    out = *mask_view;
    return true;
}

TitleUpscaler::MaskViews TitleUpscaler::PrepareMask(const Shader::Info& ps) {
    static const bool off = [] {
        const char* env = std::getenv("BB_SCENE_MASK");
        return env && env[0] == '0';
    }();
    const int live = BbLive::scene_mask.load(std::memory_order_relaxed);
    if (live < 0 ? off : live == 0) return {};
    const u32 width = scene_targets.Size().width, height = scene_targets.Size().height;
    // The pass's integer loads want the guest's size (needs_native): of a 1920x1080 picture of four
    // 8-bit channels that the scene drew reduced.
    for (const auto& resource : ps.images) {
        if (!resource.needs_native || resource.is_written) continue;
        const auto sharp = resource.GetSharp(ps);
        if (!sharp.Address() || sharp.width + 1 != OutputWidth || sharp.height + 1 != OutputHeight) {
            continue;
        }
        VideoCore::TextureCache::ImageDesc desc{sharp, resource};
        const auto id = texture_cache.FindImage(desc);
        if (!id) continue;
        auto& mask = texture_cache.GetImage(id);
        const auto format = mask.info.pixel_format;
        if (format != vk::Format::eR8G8B8A8Unorm && format != vk::Format::eR8G8B8A8Srgb) {
            continue;
        }
        if (!(mask.usage_flags & vk::ImageUsageFlagBits::eStorage)) {
            static bool told = false;
            if (!std::exchange(told, true)) {
                std::printf("Scene: the tone mapping's mask picture cannot be written (no storage "
                            "use): edges stay as they are\n");
            }
            continue;
        }
        if (!scene_targets.EligibleScene(mask) || !scene_targets.ProxyCurrent(mask)) {
            continue; // not drawn reduced this frame
        }
        if (width != differs_width || height != differs_height) {
            const auto device = instance.GetDevice();
            scheduler.Finish(); // a preset change: rare
            differs_view.reset();
            differs = VideoCore::UniqueImage(device, instance.GetAllocator());
            differs.Create(vk::ImageCreateInfo{
                .imageType = vk::ImageType::e2D,
                .format = vk::Format::eR8Unorm,
                .extent = {width, height, 1},
                .mipLevels = 1,
                .arrayLayers = 1,
                .samples = vk::SampleCountFlagBits::e1,
                .tiling = vk::ImageTiling::eOptimal,
                .usage = vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled,
                .initialLayout = vk::ImageLayout::eUndefined,
            });
            differs_view = Check(device.createImageViewUnique({
                .image = vk::Image(differs),
                .viewType = vk::ImageViewType::e2D,
                .format = vk::Format::eR8Unorm,
                .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
            }));
            differs_width = width;
            differs_height = height;
            const vk::ImageMemoryBarrier2 ready{
                .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
                .dstAccessMask = vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite,
                .oldLayout = vk::ImageLayout::eUndefined,
                .newLayout = vk::ImageLayout::eGeneral,
                .image = vk::Image(differs),
                .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1}};
            scheduler.CommandBuffer().pipelineBarrier2(
                {.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &ready});
        }
        VideoCore::ImageViewInfo info;
        info.format = vk::Format::eR8G8B8A8Unorm; // the bytes as they are
        // (Read before NativeOverwrite: after it the reduced picture counts as out of date.)
        const auto reduced = scene_targets.Read(id, info);
        scene_targets.NativeOverwrite(mask);
        runtime.Transit(&mask, vk::ImageLayout::eGeneral,
                        vk::PipelineStageFlagBits2::eComputeShader,
                        vk::AccessFlagBits2::eShaderStorageWrite);
        runtime.FlushBarriers();
        const std::array<vk::DescriptorImageInfo, 2> infos{{
            {.imageView = reduced.view, .imageLayout = vk::ImageLayout::eGeneral},
            {.imageView = *differs_view, .imageLayout = vk::ImageLayout::eGeneral},
        }};
        const std::array<vk::WriteDescriptorSet, 2> writes{{
            {.dstBinding = 0,
             .descriptorCount = 1,
             .descriptorType = vk::DescriptorType::eSampledImage,
             .pImageInfo = &infos[0]},
            {.dstBinding = 1,
             .descriptorCount = 1,
             .descriptorType = vk::DescriptorType::eStorageImage,
             .pImageInfo = &infos[1]},
        }};
        const auto cmd = scheduler.CommandBuffer();
        Barrier(cmd);
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *sides_pipeline);
        cmd.pushDescriptorSetKHR(vk::PipelineBindPoint::eCompute, *sides_pipeline_layout, 0, writes);
        cmd.dispatch((width + 7) / 8, (height + 7) / 8, 1);
        Barrier(cmd);
        ++mask_pictures;
        return {reduced.view, View(id, vk::Format::eR8G8B8A8Unorm, vk::ImageAspectFlagBits::eColor),
                reduced.image};
    }
    return {};
}

// bbport (record_format.h): the frame's inputs for a recording, when one was asked for.
void TitleUpscaler::Record(const UpscaleCore::Inputs& in, const UpscaleCore::Output& out,
                           vk::Image mask, vk::Image written) {
    if (!recorder) recorder = std::make_unique<UpscaleRecorder>(instance, scheduler);
    const auto& frame = scene->Frame();
    UpscaleRecord::Frame meta;
    meta.frame = u32(BbStats::frame_number.load(std::memory_order_relaxed));
    meta.mode = u32(mode);
    meta.preset = u32(preset);
    meta.reset = in.reset;
    meta.camera_still = in.camera_still;
    const Scene::DepthRange range = Scene::RangeOf(in.projection, in.depth_mapping);
    meta.reversed = range.reversed;
    meta.near_plane = range.near_plane;
    meta.far_plane = range.far_plane;
    meta.infinite = range.infinite;
    meta.object_motion = in.object_motion != vk::ImageView{};
    meta.moved_guard = in.moved_guard;
    meta.jitter[0] = in.jitter[0];
    meta.jitter[1] = in.jitter[1];
    meta.ndc_sign[0] = in.ndc_sign[0];
    meta.ndc_sign[1] = in.ndc_sign[1];
    meta.depth_scale = in.depth_mapping.scale;
    meta.depth_offset = in.depth_mapping.offset;
    meta.pre_exposure = in.pre_exposure;
    meta.frame_ms = in.frame_ms;
    meta.sharpness = out.sharpness;
    std::copy(in.projection.begin(), in.projection.end(), meta.projection);
    std::copy(frame.camera.view.begin(), frame.camera.view.end(), meta.view);
    std::copy(in.reproject.begin(), in.reproject.end(), meta.reproject);
    recorder->Frame(meta, {in.color_image, in.depth_image, out.motion, out.distance, mask, written,
                           in.color_format, in.depth_format, in.width, in.height, in.out_width,
                           in.out_height});
}

bool TitleUpscaler::AfterTone(VideoCore::ImageId output) {
    static const bool started = [] {
        const char* env = std::getenv("BB_SCENE_AFTER_TONE");
        return !env || env[0] != '0';
    }();
    const int live = BbLive::scene_after_tone.load(std::memory_order_relaxed);
    // TAA always: at one size the tone mapped picture needs no mask.
    // (PORT-PAD3 SGSR 1 too: its thresholds are for display values.)
    const bool always = taa || watching || mode == BbSettings::UpscalerSgsr1;
    if ((!always && !(live < 0 ? started : live != 0)) || !output || !depth_id) {
        return false;
    }
    auto& image = texture_cache.GetImage(output);
    return image.info.pixel_format == vk::Format::eR16G16B16A16Sfloat &&
           (image.usage_flags & vk::ImageUsageFlagBits::eStorage) && image.info.size.width == OutputWidth &&
           image.info.size.height == OutputHeight &&
           (!scene_targets.Reduced() || scene_targets.EligibleScene(image));
}

void TitleUpscaler::Run(const Shader::Info* ps, VideoCore::ImageId tone) {
    done = true;
    span.SceneEnd();
    from_smaller = scene_targets.Reduced();
    // bbport: an output below 1080p: what follows the scene is drawn at it (the second proxy size), after the
    // upscale's write back into the full-size scene colour, whatever becomes of it.
    SCOPE_EXIT {
        const auto drawn = BbOutput::Drawn();
        if (!watching && drawn != SceneResolution::Size{}) { // (watching: the whole frame is drawn at it already)
            scene_targets.SetPhase(true);
            after_small = true;
        }
    };
    const auto& frame = scene->Frame();
    // (After tone mapping the values are of one kind, display-linear: no mask step, no sides to choose between.)
    const VideoCore::ImageId scene_color = ps ? SceneColorOf(*ps) : tone;
    UpscaleCore::Inputs in;
    in.reset = reset || upscaled_tone != !ps; // the history holds values of the other kind
    upscaled_tone = !ps;
    if (!scene_color || !depth_id || !frame.camera.valid ||
        !Scene::Reprojection(frame.camera, previous_camera, in.reproject)) {
        static u32 told = 0;
        if (frame.camera.valid && previous_camera.valid && ++told % 600 == 1) {
            std::printf("Scene: no upscale at the scene end: scene color %s, depth %s\n",
                        scene_color ? "found" : "not found (no 1920x1080 float texture)",
                        depth_id ? "found" : "not found");
        }
        reset = true;
        return; // the reduced targets resolve to the guest's size when read
    }
    auto& color = texture_cache.GetImage(scene_color);
    auto& depth = texture_cache.GetImage(depth_id);
    if (color.info.size.width != OutputWidth || color.info.size.height != OutputHeight ||
        depth.info.size.width != OutputWidth || depth.info.size.height != OutputHeight) {
        reset = true;
        return;
    }
    const bool reduced = scene_targets.Reduced() && scene_targets.EligibleScene(color) &&
                         scene_targets.EligibleScene(depth);
    if (scene_targets.Reduced() && !reduced) {
        reset = true;
        return;
    }
    const u32 w = reduced ? scene_targets.Size().width : OutputWidth;
    const u32 h = reduced ? scene_targets.Size().height : OutputHeight;

    scheduler.EndRendering();
    GpuStages stage{scheduler};
    stage("upscaler inputs and reactive mask");
    const auto color_format = color.info.pixel_format;
    const auto depth_format = depth.info.pixel_format;
    in.color_format = color_format;
    in.depth_format = depth_format;
    in.color_usage = color.usage_flags;
    in.depth_usage = depth.usage_flags;
    if (watching) { // PORT-PAD3: the depth alone, the colour stays as the game left it
        VideoCore::ImageViewInfo info;
        info.format = depth_format;
        if (reduced) {
            in.depth = scene_targets.Read(depth_id, info).view;
        } else {
            runtime.Transit(&depth, vk::ImageLayout::eGeneral, vk::PipelineStageFlagBits2::eComputeShader,
                            vk::AccessFlagBits2::eShaderRead);
            runtime.FlushBarriers();
            in.depth = View(depth_id, depth_format, vk::ImageAspectFlagBits::eDepth);
        }
    } else if (reduced) {
        VideoCore::ImageViewInfo info;
        info.format = color_format;
        const auto c = scene_targets.Read(scene_color, info);
        info.format = depth_format;
        const auto d = scene_targets.Read(depth_id, info);
        in.color_image = c.image;
        in.color = c.view;
        in.depth_image = d.image;
        in.depth = d.view;
    } else {
        runtime.Transit(&color, vk::ImageLayout::eGeneral,
                        vk::PipelineStageFlagBits2::eAllCommands,
                        vk::AccessFlagBits2::eShaderRead | vk::AccessFlagBits2::eTransferRead);
        runtime.Transit(&depth, vk::ImageLayout::eGeneral,
                        vk::PipelineStageFlagBits2::eComputeShader,
                        vk::AccessFlagBits2::eShaderRead);
        runtime.FlushBarriers();
        in.color_image = color.GetImage();
        in.depth_image = depth.GetImage();
        in.color = View(scene_color, color_format, vk::ImageAspectFlagBits::eColor);
        in.depth = View(depth_id, depth_format, vk::ImageAspectFlagBits::eDepth);
    }
    const auto& settings = BbSettings::Get();
    in.mode = watching ? UpscaleCore::Mode::MotionOnly // PORT-PAD3
              : taa || mode == BbSettings::UpscalerTaa ? UpscaleCore::Mode::Taau
              : mode == BbSettings::UpscalerGsr2 ? UpscaleCore::Mode::Gsr2
              : mode == BbSettings::UpscalerSgsr1 ? UpscaleCore::Mode::MotionOnly
                                                 : UpscaleCore::Mode::Fsr3;
    // TAA resolves at the size the scene is drawn at; an upscaler at the game's own, or (after the tone mapping, on a
    // screen of another shape) at the size that is shown.
    const auto shown = !taa && !ps && reduced && color_format == vk::Format::eR16G16B16A16Sfloat &&
                               (color.usage_flags & vk::ImageUsageFlagBits::eStorage)
                           ? ShownSize()
                           : SceneResolution::Size{};
    const bool into_shown = shown != SceneResolution::Size{};
    const u32 out_w = taa ? w : into_shown ? shown.width : OutputWidth;
    const u32 out_h = taa ? h : into_shown ? shown.height : OutputHeight;
    in.taa = taa;
    in.width = w;
    in.height = h;
    in.out_width = out_w;
    in.out_height = out_h;
    in.projection = frame.camera.proj;
    in.depth_mapping = frame.depth_mapping;
    in.ndc_sign = {frame.x_sign, frame.y_sign};
    in.jitter = jitter;
    in.frame_ms = frame_ms;
    in.pre_exposure = frame.exposure;
    in.sharpness = settings.sharpen ? settings.sharpness.load() : 0.0f;
    in.view = u32(view_mode);
    in.camera_still = Scene::Near(frame.camera.view, previous_camera.view, 1e-5f);
    in.reset = in.reset || Scene::CameraCut(frame.camera, previous_camera, 200.0f, 45.0f);
    if (ps && snapshot_taken && mask_width == w && mask_height == h &&
        RecordReactive(in.color_image, in.reactive)) {
        in.reactive_image = vk::Image(mask);
    }

    const bool keep_alpha = color_format == vk::Format::eR16G16B16A16Sfloat &&
                            (color.usage_flags & vk::ImageUsageFlagBits::eStorage);
    static const bool moved_guard = [] {
        const char* env = std::getenv("BB_SCENE_MOVED");
        return !env || env[0] != '0';
    }();
    const int fsr_test = BbLive::fsr_test.load(std::memory_order_relaxed); // PORT-PAD3 diagnosis
    in.moved_guard = moved_guard && !(fsr_test & 4);
    if (fsr_test & 8) in.reproject = Scene::Identity();
    in.sharpen_in_write = keep_alpha;
    if (object_motion && object_motion->Enabled() &&
        BbLive::object_motion.load(std::memory_order_relaxed) != 0) {
        bool valid = false;
        const vk::ImageView vectors = object_motion->PrepareRead(w, h, valid);
        if (valid) in.object_motion = vectors;
        in.words = valid && !words_apart && ObjectMotion::WordsWanted() && in.mode == UpscaleCore::Mode::MotionOnly; // PORT-PAD3
    }
    const bool sgsr = in.mode == UpscaleCore::Mode::MotionOnly; // PORT-PAD3
    const bool run_core = !sgsr || want_motion.load(std::memory_order_relaxed);
    if (run_core && !core) core = std::make_unique<UpscaleCore>(instance, scheduler);
    UpscaleCore::Output out;
    if (run_core && !core->Record(in, out)) {
        // FSR 3.1 or GSR 2 cannot run: TAAU from the next frame.
        BbSettings::Get().upscaler = BbSettings::UpscalerTaa;
        reset = true;
        return;
    }
    if (native_fg) { // PORT-PAD3
        native_fg->OnScene({.depth = out.depth_view ? out.depth_view : in.depth,
                            .motion = out.motion_view,
                            .width = w,
                            .height = h,
                            .reversed = Scene::RangeOf(in.projection, in.depth_mapping).reversed,
                            .cut = in.reset});
    }

    if (watching) { // PORT-PAD3: nothing is written
        static u32 told_size = 0;
        const u32 what = w << 14 | h << 2 | u32(took_blend);
        if (std::exchange(told_size, what) != what) {
            std::printf("Scene: no upscaler, depth and motion for Native FG at %ux%u, taken %s SMAA\n", w, h,
                        took_blend ? "after" : "before");
        }
        reset = false;
        dispatched = true;
        return;
    }
    if (sgsr) { // PORT-PAD3: out.motion, motion_view and distance are there when WantMotion() asked
        if (reduced && !keep_alpha) { // cannot be written: it resolves to the guest's size when read
            reset = true;
            return;
        }
        stage("upscaler SGSR 1");
        if (reduced) WriteSgsr1(in, scene_color, into_shown); // (at the native size the picture is what it should be)
        static u32 told_size = 0;
        const u32 what = w << 14 | h << 2 | (SgsrSmaaPlace() == SmaaNone ? 2u : u32(took_blend));
        if (std::exchange(told_size, what) != what) {
            std::printf("Scene upscale: SGSR 1, %ux%u to %ux%u, SMAA %s, sharpness %.2f\n", w, h, out_w, out_h,
                        SgsrSmaaPlace() == SmaaNone ? "left out" : took_blend ? "before it" : "after it",
                        1.0f + 2.0f * std::min(in.sharpness, 1.0f));
        }
        reset = false;
        dispatched = true;
        return;
    }

    // The mask picture is written by the write back itself, which reads the colour anyway.
    MaskViews mask;
    if (ps && reduced && keep_alpha) {
        stage("upscaler mask");
        mask = PrepareMask(*ps);
    }
    // bbport graphics.state scene_edge_cover=1, BB_SCENE_EDGE_COVER=1: the mask step's choice at edges gathered
    // over frames. Off: white rims on figures on the device.
    static const bool cover_started = [] {
        const char* env = std::getenv("BB_SCENE_EDGE_COVER");
        return env && env[0] == '1';
    }();
    const int cover_live = BbLive::scene_edge_cover.load(std::memory_order_relaxed);
    const bool covering = mask.full && (cover_live < 0 ? cover_started : cover_live != 0);
    if (covering && (cover_width != out_w || cover_height != out_h)) {
        const auto device = instance.GetDevice();
        scheduler.Finish(); // a size change: rare
        for (u32 i = 0; i < 2; ++i) {
            cover_view[i].reset();
            cover[i] = VideoCore::UniqueImage(device, instance.GetAllocator());
            cover[i].Create(vk::ImageCreateInfo{
                .imageType = vk::ImageType::e2D,
                .format = vk::Format::eR8G8B8A8Unorm,
                .extent = {out_w, out_h, 1},
                .mipLevels = 1,
                .arrayLayers = 1,
                .samples = vk::SampleCountFlagBits::e1,
                .tiling = vk::ImageTiling::eOptimal,
                .usage = vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled |
                         vk::ImageUsageFlagBits::eTransferDst,
                .initialLayout = vk::ImageLayout::eUndefined,
            });
            cover_view[i] = Check(device.createImageViewUnique({
                .image = vk::Image(cover[i]),
                .viewType = vk::ImageViewType::e2D,
                .format = vk::Format::eR8G8B8A8Unorm,
                .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
            }));
            const vk::ImageMemoryBarrier2 ready{
                .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
                .dstAccessMask = vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite,
                .oldLayout = vk::ImageLayout::eUndefined,
                .newLayout = vk::ImageLayout::eGeneral,
                .image = vk::Image(cover[i]),
                .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1}};
            scheduler.CommandBuffer().pipelineBarrier2(
                {.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &ready});
            scheduler.CommandBuffer().clearColorImage(
                vk::Image(cover[i]), vk::ImageLayout::eGeneral, vk::ClearColorValue{},
                vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1});
        }
        cover_width = out_w;
        cover_height = out_h;
    }
    u32 cover_frame = 0, cover_to = 0;
    if (covering) {
        // Two on after a cut: what was gathered is of another picture.
        cover_count += in.reset ? 2 : 1;
        cover_frame = cover_count % 255 + 1;
        cover_to = cover_count & 1;
    }
    if (!unused_view) {
        const auto device = instance.GetDevice();
        unused = VideoCore::UniqueImage(device, instance.GetAllocator());
        unused.Create(vk::ImageCreateInfo{
            .imageType = vk::ImageType::e2D,
            .format = vk::Format::eR8G8B8A8Unorm,
            .extent = {1, 1, 1},
            .mipLevels = 1,
            .arrayLayers = 1,
            .samples = vk::SampleCountFlagBits::e1,
            .tiling = vk::ImageTiling::eOptimal,
            .usage = vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled,
            .initialLayout = vk::ImageLayout::eUndefined,
        });
        unused_view = Check(device.createImageViewUnique({
            .image = vk::Image(unused),
            .viewType = vk::ImageViewType::e2D,
            .format = vk::Format::eR8G8B8A8Unorm,
            .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
        }));
        const vk::ImageMemoryBarrier2 ready{
            .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .dstAccessMask = vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite,
            .oldLayout = vk::ImageLayout::eUndefined,
            .newLayout = vk::ImageLayout::eGeneral,
            .image = vk::Image(unused),
            .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1}};
        scheduler.CommandBuffer().pipelineBarrier2(
            {.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &ready});
    }

    stage("upscaler write back");
    // Into the game's scene color, which everything after reads at the guest's size. Every
    // texel is replaced (the alpha of a reduced scene comes from its proxy), so a newer proxy
    // is not resolved first; the write then makes the proxy stale.
    // TAA at an output below 1080p puts its result into the proxy the game reads from then on, so that nothing is
    // done at 1080p; the alpha is the picture's own, read where it is written.
    const bool into_proxy = (taa && reduced && keep_alpha) || into_shown;
    vk::ImageView proxy_view{};
    if (into_shown) {
        scene_targets.SetPhase(true); // the picture's proxy of the passes after the scene, at the shown size
    }
    if (into_proxy) {
        VideoCore::ImageViewInfo info;
        info.format = color_format;
        proxy_view = scene_targets.Overwrite(scene_color, info).view;
    } else {
        if (!keep_alpha || reduced) {
            scene_targets.NativeOverwrite(color);
        }
        runtime.Transit(&color, vk::ImageLayout::eGeneral,
                        keep_alpha ? vk::PipelineStageFlagBits2::eComputeShader
                                   : vk::PipelineStageFlagBits2::eBlit,
                        keep_alpha ? vk::AccessFlagBits2::eShaderStorageRead |
                                         vk::AccessFlagBits2::eShaderStorageWrite
                                   : vk::AccessFlagBits2::eTransferWrite);
        runtime.FlushBarriers();
    }
    const auto cmd = scheduler.CommandBuffer();
    Barrier(cmd);
    if (keep_alpha) {
        const vk::DescriptorImageInfo source{.imageView = out.view,
                                             .imageLayout = vk::ImageLayout::eGeneral};
        const vk::DescriptorImageInfo target{
            .imageView = into_proxy ? proxy_view
                                    : View(scene_color, color_format, vk::ImageAspectFlagBits::eColor),
            .imageLayout = vk::ImageLayout::eGeneral};
        const bool alpha_apart = reduced && !into_proxy;
        const vk::DescriptorImageInfo alpha{.imageView = alpha_apart ? in.color : out.view,
                                            .imageLayout = vk::ImageLayout::eGeneral};
        const vk::DescriptorImageInfo reduced_mask{
            .imageView = mask.reduced ? mask.reduced : *unused_view,
            .imageLayout = vk::ImageLayout::eGeneral};
        const vk::DescriptorImageInfo full_mask{.imageView = mask.full ? mask.full : *unused_view,
                                                .imageLayout = vk::ImageLayout::eGeneral};
        const vk::DescriptorImageInfo sides{
            .imageView = mask.full ? *differs_view : *unused_view,
            .imageLayout = vk::ImageLayout::eGeneral};
        const auto sampled = [](u32 binding, const vk::DescriptorImageInfo& info) {
            return vk::WriteDescriptorSet{.dstBinding = binding,
                                          .descriptorCount = 1,
                                          .descriptorType = vk::DescriptorType::eSampledImage,
                                          .pImageInfo = &info};
        };
        const auto stored = [](u32 binding, const vk::DescriptorImageInfo& info) {
            return vk::WriteDescriptorSet{.dstBinding = binding,
                                          .descriptorCount = 1,
                                          .descriptorType = vk::DescriptorType::eStorageImage,
                                          .pImageInfo = &info};
        };
        const vk::DescriptorImageInfo none_read{.imageView = *unused_view,
                                                .imageLayout = vk::ImageLayout::eGeneral};
        const vk::DescriptorImageInfo before{
            .imageView = covering ? *cover_view[cover_to ^ 1] : *unused_view,
            .imageLayout = vk::ImageLayout::eGeneral};
        const vk::DescriptorImageInfo after{.imageView = covering ? *cover_view[cover_to] : *unused_view,
                                            .imageLayout = vk::ImageLayout::eGeneral};
        const vk::DescriptorImageInfo moved_by{
            .imageView = covering ? out.motion_view : *unused_view,
            .imageLayout = vk::ImageLayout::eGeneral};
        const std::array<vk::WriteDescriptorSet, 9> writes{
            sampled(0, source),       stored(1, target),    sampled(2, alpha),
            sampled(3, reduced_mask), stored(4, full_mask), sampled(5, sides),
            sampled(6, before),       stored(7, after),     sampled(8, moved_by)};
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *write_pipeline);
        cmd.pushDescriptorSetKHR(vk::PipelineBindPoint::eCompute, *write_pipeline_layout, 0,
                                 writes);
        static const bool unmix_started = [] {
            const char* env = std::getenv("BB_SCENE_UNMIX");
            return !env || env[0] != '0';
        }();
        const int unmix_live = BbLive::scene_unmix.load(std::memory_order_relaxed);
        const bool unmix = unmix_live < 0 ? unmix_started : unmix_live != 0;
        static const float lights_started = [] {
            const char* env = std::getenv("BB_SCENE_LIGHTS");
            return env ? float(std::atof(env)) : SceneLight;
        }();
        const float lights_live = BbLive::scene_lights.load(std::memory_order_relaxed);
        static const float from_started = [] {
            const char* env = std::getenv("BB_SCENE_UNMIX_FROM");
            return env ? float(std::atof(env)) : SceneUnmixFrom;
        }();
        const float from_live = BbLive::scene_unmix_from.load(std::memory_order_relaxed);
        const struct {
            float sharpness;
            u32 alpha_from_reduced;
            float jitter[2];
            u32 mask_mode;
            float light;
            float apart_from;
            u32 frame;
        } push{out.sharpness, alpha_apart ? 1u : 0u, {jitter[0], jitter[1]},
               mask.full ? (unmix ? 2u : 1u) |
                               u32(std::max(BbLive::scene_path.load(std::memory_order_relaxed), 0)) << 4
                         : 0u,
               lights_live >= 0.0f ? lights_live : lights_started,
               from_live >= 0.0f ? from_live : from_started, cover_frame};
        static_assert(sizeof(push) == 32);
        cmd.pushConstants(*write_pipeline_layout, vk::ShaderStageFlagBits::eCompute, 0,
                          sizeof(push), &push);
        cmd.dispatch((out_w + 7) / 8, (out_h + 7) / 8, 1);
    } else {
        Blit(cmd, out.image, color.GetImage(), OutputWidth, OutputHeight);
    }
    Barrier(cmd);
    Record(in, out, mask.reduced ? mask.reduced_image : vk::Image{},
           keep_alpha && !into_proxy ? color.GetImage() : vk::Image{});
    // BB_SCENE_LOG=1, once a second: what shows that the upscaler gets what it needs and that
    // what follows reads its result.
    resets += in.reset;
    ++upscales;
    static const bool log = [] {
        const char* env = std::getenv("BB_SCENE_LOG");
        return env && env[0] == '1';
    }();
    if (const s64 now = std::chrono::steady_clock::now().time_since_epoch().count();
        log && now - told_ns >= 1'000'000'000) {
        std::printf("Scene upscale: %ux%u to %ux%u, jitter %+.3f %+.3f px on %u draws, history "
                    "reset %u of %u, reactive %d, mask pictures %u, moved guard %d, object motion %d (%llu of %llu draws move), result "
                    "read back from %s\n",
                    w, h, out_w, out_h, jitter[0], jitter[1], jittered, resets,
                    upscales, int(in.reactive_image != vk::Image{}), mask_pictures,
                    int(in.moved_guard), int(in.object_motion != vk::ImageView{}),
                    (unsigned long long)motion_moving, (unsigned long long)motion_drawn,
                    scene_targets.ProxyCurrent(color, 0, 1) ? "a STALE REDUCED PROXY"
                                                            : "the full-size image");
        told_ns = now;
        resets = upscales = mask_pictures = 0;
    }
    reset = false;
    dispatched = true;
}

// PORT-PAD3
void TitleUpscaler::WriteSgsr1(const UpscaleCore::Inputs& in, VideoCore::ImageId scene_color, bool into_shown) {
    // (`in.color` was read before the native picture is said to be overwritten: that makes the proxy stale.)
    auto& color = texture_cache.GetImage(scene_color);
    vk::ImageView target;
    if (into_shown) {
        scene_targets.SetPhase(true);
        VideoCore::ImageViewInfo info;
        info.format = in.color_format;
        target = scene_targets.Overwrite(scene_color, info).view;
    } else {
        scene_targets.NativeOverwrite(color);
        runtime.Transit(&color, vk::ImageLayout::eGeneral, vk::PipelineStageFlagBits2::eComputeShader,
                        vk::AccessFlagBits2::eShaderStorageWrite);
        runtime.FlushBarriers();
        target = View(scene_color, in.color_format, vk::ImageAspectFlagBits::eColor);
    }
    const auto cmd = scheduler.CommandBuffer();
    Barrier(cmd);
    const vk::DescriptorImageInfo source{.sampler = *sgsr_sampler,
                                         .imageView = in.color,
                                         .imageLayout = vk::ImageLayout::eGeneral};
    const vk::DescriptorImageInfo written{.imageView = target, .imageLayout = vk::ImageLayout::eGeneral};
    const std::array<vk::WriteDescriptorSet, 2> writes{{
        {.dstBinding = 0,
         .descriptorCount = 1,
         .descriptorType = vk::DescriptorType::eCombinedImageSampler,
         .pImageInfo = &source},
        {.dstBinding = 1,
         .descriptorCount = 1,
         .descriptorType = vk::DescriptorType::eStorageImage,
         .pImageInfo = &written},
    }};
    // Sharpening off: 1, the filter alone; the settings' 0.5 is Qualcomm's own 2.
    const std::array<float, 5> push{1.0f / float(in.width), 1.0f / float(in.height), float(in.width),
                                    float(in.height), 1.0f + 2.0f * std::min(in.sharpness, 1.0f)};
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *sgsr_pipeline);
    cmd.pushDescriptorSetKHR(vk::PipelineBindPoint::eCompute, *sgsr_pipeline_layout, 0, writes);
    cmd.pushConstants(*sgsr_pipeline_layout, vk::ShaderStageFlagBits::eCompute, 0, sizeof(push), push.data());
    cmd.dispatch((in.out_width + 7) / 8, (in.out_height + 7) / 8, 1);
    Barrier(cmd);
}

void TitleUpscaler::OnFrameStart() {
    blend_known = std::exchange(blend_seen, false); // PORT-PAD3
    blend_drawn = false;
    if (tone_output) { // (the tone mapping was the frame's last draw)
        tone_output = {};
        reset = true;
    }
    scene->EndFrame();
    // The camera of the frame that just ended is the next one's previous camera.
    previous_camera = scene->Frame().camera;
    // BB_PRESET_FILE=<file> with "preset output upscaler view", read about once a second: switches like the menu does,
    // for comparisons in one place of the game (its second number is not used for titles).
    static const char* const preset_file = std::getenv("BB_PRESET_FILE");
    static u32 preset_file_frames = 0;
    if (preset_file && ++preset_file_frames % 32 == 0) {
        if (FILE* f = std::fopen(preset_file, "r")) {
            int value = -1, output = -1, provider = -1, view = -1;
            const int fields = std::fscanf(f, "%d %d %d %d", &value, &output, &provider, &view);
            if (fields >= 1 && value >= 0 && value < BbSettings::PresetCount) {
                BbSettings::Get().preset.store(value);
            }
            if (fields >= 3 && provider >= 0 && provider < BbSettings::UpscalerCount) {
                BbSettings::Get().upscaler.store(provider);
            }
            if (fields == 4 && view >= 0) {
                view_mode = view;
            }
            std::fclose(f);
        }
    }
    const auto& settings = BbSettings::Get();
    mode = settings.upscaler.load();
    preset = settings.preset.load();
    // bbport: the game is drawn at the output's size when that is below 1080p (bbport_output.h): with an upscaler at
    // work its render size is the preset's share of it, up to the scene's end; without one the whole frame is, and TAA
    // (the Anti-aliasing row, only then) resolves at that size.
    const auto drawn = BbOutput::Drawn();
    if (Effects::AaMode() != Effects::AaTaa) taa_unfit = false; // tried again when chosen anew
    const auto plan = BbOutput::FramePlan(mode != BbSettings::UpscalerOff,
                                          Effects::AaMode() == Effects::AaTaa && !taa_unfit,
                                          scene->Certain(), preset,
                                          BbLive::scene_percent.load(std::memory_order_relaxed), drawn,
                                          NativeFg::Wanted() && BbOutput::Shape() == 1.0f);
    const auto size = plan.size;
    scene_targets.SetPhase(false);
    after_small = false;
    if (scene_targets.SetSize(size, plan.after ? std::optional{drawn} : std::nullopt) || plan.active != active ||
        plan.taa != taa || plan.watch != watching || !dispatched) {
        reset = true;
    }
    active = plan.active;
    taa = plan.taa;
    watching = plan.watch;
    Effects::taa_running.store(taa, std::memory_order_relaxed);
    // TAA chosen and no scene for it for some seconds: said once (SMAA stays meanwhile).
    const bool waiting = mode == BbSettings::UpscalerOff && Effects::AaMode() == Effects::AaTaa && !taa;
    taa_waited = waiting ? taa_waited + 1 : 0;
    if (taa_waited == 300 && !std::exchange(taa_told, true)) {
        std::printf("Scene: TAA has no scene it knows to work on: the game's SMAA stays\n");
    }
    whole_frame = plan.whole;
    BbSettings::Get().active_render_width = size.width;
    BbSettings::Get().active_render_height = size.height;
    jitter = {};
    if (active && settings.jitter && (taa || mode != BbSettings::UpscalerSgsr1)) {
        const u32 phases = Scene::JitterPhases(size.width, taa ? size.width : ShownWidth());
        jitter_index = jitter_index % phases + 1;
        jitter = {Scene::Halton(jitter_index, 2) - 0.5f, Scene::Halton(jitter_index, 3) - 0.5f};
    }
    const s64 ns = std::chrono::steady_clock::now().time_since_epoch().count();
    frame_ms = float(ns - last_frame_ns) * 1e-6f;
    if (!(frame_ms > 0.0f && frame_ms < 200.0f)) frame_ms = 16.6f;
    last_frame_ns = ns;
    scene_started = done = dispatched = snapshot_taken = false;
    span.depth_before = false;
    jittered = 0;
    draw_jitter = {};
}

} // namespace Vulkan

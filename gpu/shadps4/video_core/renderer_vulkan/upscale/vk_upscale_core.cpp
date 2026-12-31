// SPDX-License-Identifier: GPL-2.0-or-later
#include "video_core/renderer_vulkan/upscale/vk_native_fg.h"
#include "video_core/renderer_vulkan/vk_gpu_profiler.h"
#include "video_core/renderer_vulkan/upscale/vk_upscale_core.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <utility>

#include <vk_mem_alloc.h>

#include "bbport_live.h"
#include "ffx_vk_portable.h"
#include "video_core/host_shaders/scene_motion_comp.h"
#include "video_core/host_shaders/scene_moved_comp.h"
#include "video_core/host_shaders/scene_output_comp.h"
#include "video_core/host_shaders/taau_comp.h"
#include "video_core/renderer_vulkan/upscale/fsr_tune.h"
#include "video_core/renderer_vulkan/vk_gsr2.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_platform.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/renderer_vulkan/vk_shader_util.h"

namespace Vulkan {

namespace {

struct MotionPush {
    float reproject[16]; ///< column major
    float depth_map[4];
    float size[2];
    float jitter[2];
    float ndc_sign[2];
    u32 reversed;
    u32 objects; ///< the object motion image is bound
};
struct TaauPush {
    float render_size[2];
    float output_size[2];
    float jitter[2];
    u32 reset;
    u32 use_reactive;
};
struct MovedPush {
    float jitter[2];
    float previous_jitter[2];
    u32 reset;
    u32 use_title;
};
struct OutputPush {
    float sharpness;
    u32 view;
};

constexpr u32 Slices = 4;
/// PORT-PAD3: how soon FSR 3.1 gives its history less weight when the camera moves (weight 0.15 from 0.5 / this pixels of a
/// 3840x2160 picture a frame). AMD's is 1. This game's camera always sways, 0.2 to 0.8 such pixels a frame while the player
/// stands: the long history was then resampled every frame and lost its detail (docs/mt/upscale.md).
/// Below 0: left at AMD's value (the default until seen on the device); 2 is the proposal.
constexpr float FsrVelocity = -1.0f;
constexpr u32 Queries = 4; ///< start, after motion, after upscale, after output

/// One compute pass: `sampled` combined image samplers, then `storage` storage images.
struct Pass {
    vk::UniqueDescriptorSetLayout set_layout;
    vk::UniquePipelineLayout layout;
    vk::UniquePipeline pipeline;
};

struct Target {
    VideoCore::UniqueImage image;
    vk::UniqueImageView view;
};

} // namespace

struct UpscaleCore::Impl {
    const Instance& instance;
    Scheduler& scheduler;
    vk::Device device;
    vk::UniqueSampler nearest, linear;
    Pass motion_pass, taau_pass, output_pass, moved_pass;
    Target moved, keep[2]; ///< scene_moved.comp's mask, and last frame's distances
    u32 keep_now = 0;
    bool keep_valid = false;
    std::array<float, 2> previous_jitter{};
    Target motion, distance, depth01, history[2], aux[2], upscaled, result;
    u32 width = 0, height = 0, out_width = 0, out_height = 0;
    u32 current = 0;
    bool fresh = true, complete = false;

    std::unique_ptr<GsrUpscaler> gsr2;
    FfxVkPortableUpscaleContext* fsr = nullptr;
    u32 fsr_flags = 0;
    bool fsr_failed = false;
    u64 frame_id = 0;

    // BB_SCENE_PROFILE=1: GPU milliseconds of each pass, every 120 frames.
    vk::UniqueQueryPool pool;
    double period_ns = 1.0;
    std::array<bool, Slices> recorded{};
    double sums[3]{};
    u32 samples = 0;

    Impl(const Instance& instance_, Scheduler& scheduler_)
        : instance{instance_}, scheduler{scheduler_}, device{instance_.GetDevice()} {
        const auto sampler = [&](vk::Filter filter) {
            return Check(device.createSamplerUnique({
                .magFilter = filter,
                .minFilter = filter,
                .mipmapMode = vk::SamplerMipmapMode::eNearest,
                .addressModeU = vk::SamplerAddressMode::eClampToEdge,
                .addressModeV = vk::SamplerAddressMode::eClampToEdge,
                .addressModeW = vk::SamplerAddressMode::eClampToEdge,
            }));
        };
        nearest = sampler(vk::Filter::eNearest);
        linear = sampler(vk::Filter::eLinear);
        motion_pass = MakePass(SCENE_MOTION_COMP, 2, 3, sizeof(MotionPush));
        taau_pass = MakePass(TAAU_COMP, 6, 2, sizeof(TaauPush));
        output_pass = MakePass(SCENE_OUTPUT_COMP, 4, 1, sizeof(OutputPush));
        moved_pass = MakePass(SCENE_MOVED_COMP, 4, 2, sizeof(MovedPush));
        const char* env = std::getenv("BB_SCENE_PROFILE");
        if (env && env[0] == '1') {
            pool = Check(device.createQueryPoolUnique(
                {.queryType = vk::QueryType::eTimestamp, .queryCount = Slices * Queries}));
            period_ns = instance.GetPhysicalDevice().getProperties().limits.timestampPeriod;
        }
    }

    ~Impl() {
        scheduler.Finish();
        if (fsr) {
            ffxVkPortableUpscaleContextDestroy(fsr);
        }
    }

    template <class Code>
    Pass MakePass(const Code& code, u32 sampled, u32 storage, u32 push_size) {
        Pass pass;
        std::array<vk::DescriptorSetLayoutBinding, 8> bindings{};
        for (u32 i = 0; i < sampled + storage; ++i) {
            bindings[i] = {.binding = i,
                           .descriptorType = i < sampled
                                                 ? vk::DescriptorType::eCombinedImageSampler
                                                 : vk::DescriptorType::eStorageImage,
                           .descriptorCount = 1,
                           .stageFlags = vk::ShaderStageFlagBits::eCompute};
        }
        pass.set_layout = Check(device.createDescriptorSetLayoutUnique({
            .flags = vk::DescriptorSetLayoutCreateFlagBits::ePushDescriptorKHR,
            .bindingCount = sampled + storage,
            .pBindings = bindings.data(),
        }));
        const vk::PushConstantRange push{vk::ShaderStageFlagBits::eCompute, 0, push_size};
        pass.layout = Check(device.createPipelineLayoutUnique({.setLayoutCount = 1,
                                                               .pSetLayouts = &*pass.set_layout,
                                                               .pushConstantRangeCount = 1,
                                                               .pPushConstantRanges = &push}));
        const auto module = CompileSPV(code, device);
        pass.pipeline = CreateComputePipeline(device, module, *pass.layout);
        device.destroyShaderModule(module);
        return pass;
    }

    Target MakeTarget(vk::Format format, u32 w, u32 h) {
        Target t;
        t.image = VideoCore::UniqueImage(device, instance.GetAllocator());
        t.image.Create(vk::ImageCreateInfo{
            .imageType = vk::ImageType::e2D,
            .format = format,
            .extent = {w, h, 1},
            .mipLevels = 1,
            .arrayLayers = 1,
            .samples = vk::SampleCountFlagBits::e1,
            .tiling = vk::ImageTiling::eOptimal,
            .usage = vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled |
                     vk::ImageUsageFlagBits::eTransferSrc,
            .initialLayout = vk::ImageLayout::eUndefined,
        });
        t.view = Check(device.createImageViewUnique({
            .image = vk::Image(t.image),
            .viewType = vk::ImageViewType::e2D,
            .format = format,
            .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
        }));
        return t;
    }

    /// May send the current command buffer (Finish): fetch it afterwards.
    /// `all`: also what an upscaler needs, not the motion pass alone (PORT-PAD3 Mode::MotionOnly).
    void Ensure(u32 w, u32 h, u32 ow, u32 oh, bool all) {
        if (motion.view && w == width && h == height && ow == out_width && oh == out_height &&
            (complete || !all)) {
            return;
        }
        // A rare event (start, a preset change): wait rather than track the old images.
        scheduler.Finish();
        if (fsr) {
            ffxVkPortableUpscaleContextDestroy(fsr);
            fsr = nullptr;
        }
        gsr2.reset();
        width = w;
        height = h;
        out_width = ow;
        out_height = oh;
        motion = MakeTarget(vk::Format::eR16G16Sfloat, w, h);
        distance = MakeTarget(vk::Format::eR16G16Sfloat, w, h);
        depth01 = MakeTarget(vk::Format::eR32Sfloat, w, h);
        complete = all;
        for (Target* t : {&history[0], &history[1], &aux[0], &aux[1], &upscaled, &result, &moved, &keep[0],
                          &keep[1]}) {
            t->view.reset();
            t->image = VideoCore::UniqueImage{};
        }
        for (u32 i = 0; all && i < 2; ++i) {
            history[i] = MakeTarget(vk::Format::eR16G16B16A16Sfloat, ow, oh);
            aux[i] = MakeTarget(vk::Format::eR16G16B16A16Sfloat, ow, oh);
        }
        if (all) {
            upscaled = MakeTarget(vk::Format::eR16G16B16A16Sfloat, ow, oh);
            result = MakeTarget(vk::Format::eR16G16B16A16Sfloat, ow, oh);
            moved = MakeTarget(vk::Format::eR8Unorm, w, h);
        }
        for (u32 i = 0; all && i < 2; ++i) {
            keep[i] = MakeTarget(vk::Format::eR16G16Sfloat, w, h);
        }
        keep_valid = false;
        std::array<vk::ImageMemoryBarrier2, 12> barriers{};
        u32 n = 0;
        for (Target* t : {&motion, &distance, &depth01, &history[0], &history[1], &aux[0], &aux[1],
                          &upscaled, &result, &moved, &keep[0], &keep[1]}) {
            if (!t->view) continue;
            barriers[n++] = {
                .srcStageMask = vk::PipelineStageFlagBits2::eNone,
                .dstStageMask = vk::PipelineStageFlagBits2::eComputeShader,
                .dstAccessMask = vk::AccessFlagBits2::eShaderRead |
                                 vk::AccessFlagBits2::eShaderWrite,
                .oldLayout = vk::ImageLayout::eUndefined,
                .newLayout = vk::ImageLayout::eGeneral,
                .image = vk::Image(t->image),
                .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
            };
        }
        const auto cmd = scheduler.CommandBuffer();
        cmd.pipelineBarrier2({.imageMemoryBarrierCount = n, .pImageMemoryBarriers = barriers.data()});
        fresh = true;
    }

    static void Barrier(vk::CommandBuffer cmd) {
        const vk::MemoryBarrier2 barrier{
            .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .srcAccessMask = vk::AccessFlagBits2::eMemoryWrite,
            .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .dstAccessMask = vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite,
        };
        cmd.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &barrier});
    }

    template <class Push>
    void Dispatch(vk::CommandBuffer cmd, const Pass& pass, std::initializer_list<vk::ImageView> in,
                  std::initializer_list<vk::ImageView> out, const Push& push, u32 w, u32 h,
                  u32 linear_mask = 0) {
        std::array<vk::DescriptorImageInfo, 8> infos{};
        std::array<vk::WriteDescriptorSet, 8> writes{};
        u32 i = 0;
        for (const auto view : in) {
            infos[i] = {.sampler = linear_mask >> i & 1 ? *linear : *nearest,
                        .imageView = view,
                        .imageLayout = vk::ImageLayout::eGeneral};
            writes[i] = {.dstBinding = i,
                         .descriptorCount = 1,
                         .descriptorType = vk::DescriptorType::eCombinedImageSampler,
                         .pImageInfo = &infos[i]};
            ++i;
        }
        for (const auto view : out) {
            infos[i] = {.imageView = view, .imageLayout = vk::ImageLayout::eGeneral};
            writes[i] = {.dstBinding = i,
                         .descriptorCount = 1,
                         .descriptorType = vk::DescriptorType::eStorageImage,
                         .pImageInfo = &infos[i]};
            ++i;
        }
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *pass.pipeline);
        cmd.pushDescriptorSetKHR(vk::PipelineBindPoint::eCompute, *pass.layout, 0, i, writes.data());
        cmd.pushConstants(*pass.layout, vk::ShaderStageFlagBits::eCompute, 0, sizeof(push), &push);
        cmd.dispatch((w + 7) / 8, (h + 7) / 8, 1);
    }

    void Timestamp(vk::CommandBuffer cmd, u32 slice, u32 index) {
        if (pool) {
            cmd.writeTimestamp2(vk::PipelineStageFlagBits2::eAllCommands, *pool,
                                slice * Queries + index);
        }
    }

    void Collect(u32 slice) {
        if (!recorded[slice]) {
            return;
        }
        std::array<u64, Queries * 2> data{};
        const auto status = device.getQueryPoolResults(
            *pool, slice * Queries, Queries, sizeof(data), data.data(), 2 * sizeof(u64),
            vk::QueryResultFlagBits::e64 | vk::QueryResultFlagBits::eWithAvailability);
        if (status != vk::Result::eSuccess || !data[1] || !data[3] || !data[5] || !data[7]) {
            return;
        }
        recorded[slice] = false;
        for (u32 i = 0; i < 3; ++i) {
            sums[i] += double(data[2 * i + 2] - data[2 * i]) * period_ns * 1e-6;
        }
        if (++samples == 120) {
            std::printf("Scene upscale GPU: motion %.3f ms, upscale %.3f ms, output %.3f ms "
                        "(%ux%u -> %ux%u)\n",
                        sums[0] / samples, sums[1] / samples, sums[2] / samples, width, height,
                        out_width, out_height);
            sums[0] = sums[1] = sums[2] = 0.0;
            samples = 0;
        }
    }

    static u32 FsrFlags(const Scene::DepthRange& range) {
        u32 flags = FFX_VK_PORTABLE_CONTEXT_HDR_COLOR_INPUT | FFX_VK_PORTABLE_CONTEXT_AUTO_EXPOSURE;
        const int test = BbLive::fsr_test.load(std::memory_order_relaxed); // PORT-PAD3 diagnosis
        if (test & 1) flags &= ~u32(FFX_VK_PORTABLE_CONTEXT_HDR_COLOR_INPUT);
        if (test & 2) flags &= ~u32(FFX_VK_PORTABLE_CONTEXT_AUTO_EXPOSURE);
        if (range.reversed) flags |= FFX_VK_PORTABLE_CONTEXT_DEPTH_INVERTED;
        if (range.infinite) flags |= FFX_VK_PORTABLE_CONTEXT_DEPTH_INFINITE;
        return flags;
    }

    bool Fsr(vk::CommandBuffer cmd, const Inputs& in, const Scene::DepthRange& range) {
        if (fsr_failed) {
            return false;
        }
        const u32 flags = FsrFlags(range);
        FfxVkPortableUpscaleCreateInfo create{};
        create.structSize = sizeof(create);
        create.flags = flags;
        create.maxRenderSize = {width, height};
        create.maxOutputSize = {out_width, out_height};
        if (!fsr) {
            FfxVkPortableDeviceInfo dev{};
            dev.structSize = sizeof(dev);
            dev.instance = instance.GetInstance();
            dev.physicalDevice = instance.GetPhysicalDevice();
            dev.device = device;
            dev.getDeviceProcAddr = VULKAN_HPP_DEFAULT_DISPATCHER.vkGetDeviceProcAddr;
            dev.queue = instance.GetGraphicsQueue();
            dev.queueFamilyIndex = instance.GetGraphicsQueueFamilyIndex();
            dev.shaderFloat16Enabled = instance.IsShaderFloat16Enabled();
            dev.subgroupSizeControlEnabled = instance.IsSubgroupSizeControlEnabled();
            dev.synchronization2Enabled = VK_TRUE;
            dev.shaderStorageImageWriteWithoutFormatEnabled = VK_TRUE;
            if (ffxVkPortableUpscaleContextCreate(&dev, &create, &fsr) != FFX_VK_PORTABLE_OK) {
                std::printf("Scene upscale: FSR 3.1 context creation failed\n");
                fsr = nullptr;
                fsr_failed = true;
                return false;
            }
            fsr_flags = flags;
            fresh = true;
        }
        const auto describe = [](vk::Image image, vk::Format format, u32 w, u32 h,
                                 vk::ImageUsageFlags usage, vk::ImageAspectFlags aspect,
                                 FfxVkPortableResourceState state) {
            FfxVkPortableImage d{};
            d.structSize = sizeof(d);
            d.image = image;
            d.format = static_cast<VkFormat>(format);
            d.extent = {w, h};
            d.mipCount = d.arrayLayers = 1;
            d.usage = static_cast<VkImageUsageFlags>(usage);
            d.aspect = static_cast<VkImageAspectFlags>(aspect);
            d.state = state;
            return d;
        };
        using Usage = vk::ImageUsageFlagBits;
        const auto read = FFX_VK_PORTABLE_RESOURCE_STATE_GENERIC_READ;
        const auto color_aspect = vk::ImageAspectFlagBits::eColor;
        FfxVkPortableUpscaleDispatchInfo info{};
        info.structSize = sizeof(info);
        info.commandBuffer = cmd;
        info.color = describe(in.color_image, in.color_format, width, height, in.color_usage,
                              color_aspect, read);
        info.depth = describe(in.depth_image, in.depth_format, width, height, in.depth_usage,
                              vk::ImageAspectFlagBits::eDepth, read);
        info.motionVectors = describe(vk::Image(motion.image), vk::Format::eR16G16Sfloat, width,
                                      height, Usage::eStorage | Usage::eSampled, color_aspect, read);
        info.output = describe(vk::Image(upscaled.image), vk::Format::eR16G16B16A16Sfloat,
                               out_width, out_height,
                               Usage::eStorage | Usage::eSampled | Usage::eTransferSrc,
                               color_aspect, FFX_VK_PORTABLE_RESOURCE_STATE_UNORDERED_ACCESS);
        info.exposure.structSize = sizeof(info.exposure);
        info.reactiveMask.structSize = sizeof(info.reactiveMask);
        info.transparencyAndCompositionMask.structSize = sizeof(info.transparencyAndCompositionMask);
        if (in.reactive_image) {
            info.reactiveMask = describe(in.reactive_image, vk::Format::eR8Unorm, width, height,
                                         Usage::eStorage | Usage::eSampled, color_aspect, read);
        }
        info.jitterOffset = {in.jitter[0], in.jitter[1]};
        info.motionVectorScale = {1.0f, 1.0f};
        info.renderSize = {width, height};
        info.outputSize = {out_width, out_height};
        info.frameTimeMilliseconds = in.frame_ms;
        info.preExposure = in.pre_exposure;
        info.cameraNear = range.near_plane;
        info.cameraFar = range.far_plane;
        info.cameraVerticalFovRadians = 2.0f * std::atan(1.0f / std::abs(in.projection[5]));
        info.viewSpaceToMeters = 1.0f;
        info.sharpness = std::min(in.sharpness, 1.0f);
        info.enableSharpening = in.sharpness > 0.0f ? VK_TRUE : VK_FALSE;
        info.reset = in.reset || fresh ? VK_TRUE : VK_FALSE;
        info.frameId = frame_id++;
        // PORT-PAD3: AMD's velocityFactor (see docs/mt/upscale.md).
        static const float velocity_started = [] {
            const char* env = std::getenv("BB_FSR_VELOCITY");
            const float factor = env ? float(std::atof(env)) : FsrVelocity;
            return factor >= 0.0f && factor <= 8.0f ? factor : FsrVelocity;
        }();
        const float velocity_live = BbLive::fsr_velocity.load(std::memory_order_relaxed);
        FsrTune::velocity.store(velocity_live >= 0.0f ? velocity_live : velocity_started,
                                std::memory_order_relaxed);
        if (ffxVkPortableValidateUpscaleDispatchInfo(&create, &info) ||
            ffxVkPortableUpscaleContextRecordDispatch(fsr, &info) != FFX_VK_PORTABLE_OK) {
            std::printf("Scene upscale: FSR 3.1 dispatch failed\n");
            fsr_failed = true;
            return false;
        }
        return true;
    }

    bool Record(const Inputs& in, Output& out) {
        const Scene::DepthRange range = Scene::RangeOf(in.projection, in.depth_mapping);
        if (fsr && FsrFlags(range) != fsr_flags) {
            scheduler.Finish();
            ffxVkPortableUpscaleContextDestroy(fsr);
            fsr = nullptr;
        }
        Ensure(in.width, in.height, in.out_width, in.out_height, in.mode != Mode::MotionOnly);
        const auto cmd = scheduler.CommandBuffer();
        const u32 slice = u32(frame_id % Slices);
        if (pool) {
            Collect(slice);
            cmd.resetQueryPool(*pool, slice * Queries, Queries);
        }
        GpuStages stage{scheduler}; // bbport measuring mode
        stage("upscaler camera motion");
        Barrier(cmd);
        Timestamp(cmd, slice, 0);
        {
            MotionPush push{};
            const Scene::Mat4 columns = Scene::Transpose(in.reproject);
            std::copy(columns.begin(), columns.end(), push.reproject);
            push.depth_map[0] = in.depth_mapping.scale;
            push.depth_map[1] = in.depth_mapping.offset;
            push.depth_map[2] = in.projection[10] / in.projection[14];
            push.depth_map[3] = in.projection[11];
            push.size[0] = float(width);
            push.size[1] = float(height);
            push.jitter[0] = in.jitter[0];
            push.jitter[1] = in.jitter[1];
            push.ndc_sign[0] = in.ndc_sign[0];
            push.ndc_sign[1] = in.ndc_sign[1];
            push.reversed = range.reversed;
            push.objects = in.object_motion ? (in.words ? 3u : 1u) | (NativeFg::Figures() ? 4u : 0u) : 0u; // PORT-PAD3
            Dispatch(cmd, motion_pass,
                     {in.depth, in.object_motion ? in.object_motion : in.depth},
                     {*motion.view, *distance.view, *depth01.view},
                     push, width, height);
        }
        Barrier(cmd);
        if (in.mode == Mode::MotionOnly) { // PORT-PAD3
            out = {};
            out.motion = vk::Image(motion.image);
            out.motion_view = *motion.view;
            out.distance = vk::Image(distance.image);
            if (in.object_motion && in.words && !range.reversed) out.depth_view = *depth01.view;
            previous_jitter = in.jitter;
            keep_valid = false;
            fresh = true; // an upscaler chosen next starts anew
            ++frame_id;
            return true;
        }
        // What moved by itself: its place gets no history (the title's mask is taken along).
        vk::ImageView reactive = in.reactive;
        vk::Image reactive_image = in.reactive_image;
        if (in.moved_guard) {
            MovedPush push{{in.jitter[0], in.jitter[1]},
                           {previous_jitter[0], previous_jitter[1]},
                           in.reset || fresh || !keep_valid,
                           in.reactive ? 1u : 0u};
            Dispatch(cmd, moved_pass,
                     {*distance.view, *motion.view, *keep[keep_now ^ 1].view,
                      in.reactive ? in.reactive : *motion.view},
                     {*moved.view, *keep[keep_now].view}, push, width, height);
            Barrier(cmd);
            keep_now ^= 1;
            reactive = *moved.view;
            reactive_image = vk::Image(moved.image);
        }
        keep_valid = in.moved_guard;
        out.motion = vk::Image(motion.image);
        out.motion_view = *motion.view;
        out.distance = vk::Image(distance.image);
        previous_jitter = in.jitter;
        Timestamp(cmd, slice, 1);

        const Target* image = &upscaled;
        const Target* aux_now = &aux[current];
        stage(in.mode == Mode::Gsr2   ? "upscaler GSR 2"
              : in.mode == Mode::Fsr3 ? "upscaler FSR 3.1"
                                      : "upscaler TAAU");
        if (in.mode == Mode::Gsr2) {
            if (!gsr2) {
                gsr2 = std::make_unique<GsrUpscaler>(instance, scheduler);
                fresh = true;
            }
            if (!gsr2->Record({cmd, in.color, *depth01.view, *motion.view, *upscaled.view, width,
                               height, out_width, out_height, in.jitter,
                               2.0f * std::atan(1.0f / std::abs(in.projection[5])), in.camera_still,
                               in.reset || fresh, in.moved_guard ? reactive : vk::ImageView{}})) {
                return false;
            }
            ++frame_id;
        } else if (in.mode == Mode::Fsr3) {
            Inputs with = in;
            with.reactive_image = reactive_image;
            if (!Fsr(cmd, with, range)) {
                return false;
            }
        } else {
            const u32 previous = current ^ 1;
            TaauPush push{};
            push.render_size[0] = float(width);
            push.render_size[1] = float(height);
            push.output_size[0] = float(out_width);
            push.output_size[1] = float(out_height);
            push.jitter[0] = in.jitter[0];
            push.jitter[1] = in.jitter[1];
            push.reset = in.reset || fresh;
            push.use_reactive = (reactive ? 1u : 0u) | (in.taa ? 2u : 0u);
            Dispatch(cmd, taau_pass,
                     {in.color, *motion.view, *distance.view, *history[previous].view,
                      *aux[previous].view, reactive ? reactive : *motion.view},
                     {*history[current].view, *aux[current].view}, push, out_width, out_height,
                     1u << 3 | 1u << 4);
            image = &history[current];
            current = previous;
            ++frame_id;
        }
        fresh = false;
        Barrier(cmd);
        Timestamp(cmd, slice, 2);

        // FSR 3.1 has its own sharpening (up to 1).
        const float sharpness = in.mode == Mode::Fsr3 ? std::max(in.sharpness - 1.0f, 0.0f)
                                                      : in.sharpness;
        const bool sharpen_later = in.sharpen_in_write && !in.view;
        if ((sharpness > 0.0f && !sharpen_later) || in.view) {
            stage("upscaler sharpen");
            OutputPush push{sharpness, in.view};
            Dispatch(cmd, output_pass, {*image->view, *motion.view, *aux_now->view, *distance.view},
                     {*result.view}, push, out_width, out_height);
            image = &result;
            Barrier(cmd);
        }
        Timestamp(cmd, slice, 3);
        if (pool) {
            recorded[slice] = true;
        }
        // PORT-PAD3: not a whole new Output: motion, motion_view and distance, set above, were emptied by it (recordings
        // held zeros for both, and nobody after the upscale could read them).
        out.image = vk::Image(image->image);
        out.view = *image->view;
        out.sharpness = sharpen_later ? std::max(sharpness, 0.0f) : 0.0f;
        return true;
    }
};

UpscaleCore::UpscaleCore(const Instance& instance, Scheduler& scheduler)
    : impl{std::make_unique<Impl>(instance, scheduler)} {}

UpscaleCore::~UpscaleCore() = default;

bool UpscaleCore::Record(const Inputs& in, Output& out) {
    return impl->Record(in, out);
}

} // namespace Vulkan

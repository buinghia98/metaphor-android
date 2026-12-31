// SPDX-License-Identifier: GPL-2.0-or-later
// PORT-PAD3 Native FG: see vk_native_fg.h. The passes' order, push constants and the splat key's layout follow
// BananaNative's vka_fgmv.c (MIT, Copyright (c) 2026 seedds, Swap2-Native contributors, EddizEge).
#include "video_core/renderer_vulkan/upscale/vk_native_fg.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <vk_mem_alloc.h>

#include "bb_input_live.h"
#include "bbport_live.h"
#include "bbport_output.h"
#include "shader_recompiler/runtime_info.h"
#include "video_core/cache_storage.h"
#include "video_core/host_shaders/nfg_atom_comp.h"
#include "video_core/host_shaders/nfg_bare_comp.h"
#include "video_core/host_shaders/nfg_compose_comp.h"
#include "video_core/host_shaders/nfg_fill_comp.h"
#include "video_core/host_shaders/nfg_layers_comp.h"
#include "video_core/host_shaders/nfg_op_comp.h"
#include "video_core/host_shaders/nfg_resolve_comp.h"
#include "video_core/host_shaders/nfg_resolve_layers_comp.h"
#include "video_core/host_shaders/nfg_snap_comp.h"
#include "video_core/host_shaders/nfg_splat_comp.h"
#include "video_core/host_shaders/nfg_static_comp.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_platform.h"
#include "video_core/renderer_vulkan/vk_runtime.h"
#include "video_core/renderer_vulkan/vk_scene_resolution.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/renderer_vulkan/vk_shader_util.h"
#include "video_core/texture_cache/texture_cache.h"

namespace Vulkan {

namespace {

std::atomic<bool> feeding{false}, generating{false};
std::atomic<bool> layers_live{false};
std::atomic<int> view_now{0};

/// The passes that lay effects or the anti-aliased scene over the picture: the interface comes after the last.
constexpr u64 CompositePixel = 0xc828354e, SmaaBlendPixel = 0xacd4a402;
/// The game's brightness: the finished picture, interface included, to 8 bits.
constexpr u64 BrightnessPixel = 0xd4705726;
constexpr u32 GameWidth = 1920, GameHeight = 1080;

enum Rule : int { Static = 1, StaticDepth = 2, BothFar = 4, BothU = 8, OneSpill = 16, Soft = 32 };
constexpr int DefaultRules = Static | StaticDepth | BothFar | BothU | Soft;
/// graphics.state native_fg_view. 1 to 5 are the resolve shader's own.
enum View : int { Sides = 1, Vectors = 2, Edges = 3, NoInterface = 4, Layer = 5, OnlyGenerated = 7, RepeatReal = 8,
    // With the interface as a layer: the real frame's error, the layer's colour, what it lets through, the frame put together
    // from the layers, what the tint lets through.
    LayerError = 9, LayerColor = 10, LayerThrough = 11, LayerFrame = 12, LayerTint = 13 };
/// graphics.state native_fg_layer, BB_NATIVE_FG_LAYER (bbport_live.h).
enum Layers : int { LayersOff = 0, LayersUsed = 1, LayersFilled = 2, LayersCompared = 3, LayersUsedCompared = 4 };
/// The tint is a smooth gradient: a quarter of the picture a side.
constexpr u32 TintWidth = GameWidth / 4, TintHeight = GameHeight / 4;
/// The layers stay ready this many frames after the last one with a scene.
constexpr u64 LayerLinger = 8;
/// A frame whose layer does not hold counts four, one that does takes one back; at the limit (8 in a row, or every
/// second, third or fourth one for some seconds) the interface is cut out of the frame as without layers.
constexpr u32 FaultWeight = 4, FaultLimit = 32;
/// Frames without a fault until the layer is tried again: twice as many each time, until it has held for LayerHolds.
constexpr u32 LayerRest = 120, LayerRestMost = 3840, LayerHolds = 600;
u32 Leak(u32 score, bool fault) {
    return fault ? std::min(score + FaultWeight, FaultLimit) : score - std::min(score, 1u);
}
/// Share of pixels off by more than four codes that makes a frame's layer doubtful.
constexpr double LayerDoubt = 0.001; // (at most 0.0001 was measured when all is right)

int EnvInt(const char* name, int fallback) {
    const char* value = std::getenv(name);
    return value && *value ? std::atoi(value) : fallback;
}

int Choice(const std::atomic<int>& live, int started) {
    const int now = live.load(std::memory_order_relaxed);
    return now < 0 ? started : now;
}

/// Off without a cache of this build's own: its pipelines are not for the release's (BB_CACHE_TAG).
int LayerLevel() {
    static const int started = EnvInt("BB_NATIVE_FG_LAYER", 0);
    static const bool apart = *Storage::DataBase::NameTag() != 0;
    const int chosen = std::clamp(Choice(BbLive::native_fg_layer, started), 0, 4);
    if (chosen == LayersOff || apart) return chosen;
    static bool told = false;
    if (!std::exchange(told, true)) std::printf("Native FG: no layer for the interface without BB_CACHE_TAG\n");
    return LayersOff;
}

enum Why : u32 {
    Made, Paused, NoScene, NoVectors, NoLast, Cut, Gap, NoPicture, PictureChanged, Covered, Unsure, BadFormat, LayerUnknown,
    LayerLate, WhyCount
};
constexpr std::array<const char*, WhyCount> WhyName{
    "generated", "paused by the pacer", "no scene", "no vectors", "no last frame", "cut", "gap",
    "no picture without interface", "picture changed", "interface over the whole picture", "interface not certain", "format",
    "a draw no layer holds", "layer not from the start"};
/// PORT-PAD3: above this share the interface is a fade, a tint or a menu over everything: the generated frame would only
/// repeat the real one. Known some frames late; the picture is still taken apart, to see when it ends.
constexpr double CoveredShare = 0.75;
/// The first interface draw could not be placed, so it may be a tint of the scene, and the interface's share is above this:
/// torn pictures come of it. (With a message box the share is about 0.3, and its draws have places.)
constexpr double UnsureShare = 0.27;
/// The interface brightening a pixel by up to this (of 255) leaves it scene (compose.comp).
/// native_fg_ui=2 and more: 0 and more instead, 2 is paint everywhere.
constexpr int GlassCodes = 24;

// Push constants, as the shaders declare them.
struct OpPush { s32 iw, ih; float thr, zmin; u32 flags; };
struct SplatPush { s32 iw, ih; float t, mvx, mvy; u32 cshift; s32 coff, cmax; u32 ishift, imask; };
struct FillPush { s32 iw, ih, iters; u32 flags, imask; };
struct StaticPush { s32 W, H, iw, ih, hw, hh; float t, mvx, mvy, ratio, kx, ky, sx, sy; u32 flags; };
struct ResolvePush { s32 W, H, iw, ih; float t, mvx, mvy, ratio, tol, feather, ew, eh; u32 flags; };
struct SnapPush { s32 W, H; float c; };
struct BarePush { s32 W, H; u32 swapped; };
struct LayersPush { s32 W, H, each; float c; u32 parts, off, view; };
struct ResolveLayersPush { ResolvePush plain; float curve; u32 parts; };
struct ComposePush { s32 W, H; float c; u32 flags, off; float thr; };
static_assert(sizeof(OpPush) == 20 && sizeof(SplatPush) == 40 && sizeof(FillPush) == 20 &&
              sizeof(StaticPush) == 60 && sizeof(ResolvePush) == 52 && sizeof(ComposePush) == 24);

void Barrier(vk::CommandBuffer cmd) {
    const vk::MemoryBarrier2 barrier{
        .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
        .srcAccessMask = vk::AccessFlagBits2::eMemoryWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
        .dstAccessMask = vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite,
    };
    cmd.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &barrier});
}

enum class Kind { Sampled, Linear, Storage, Buffer };
struct Bind {
    Kind kind;
    vk::ImageView view{};
    vk::Buffer buffer{};
};

} // namespace

struct NativeFg::Impl {
    static constexpr u32 StatSlices = 8, StatWords = 24, LayerStats = 8; // (compose's, then the layers')
    static constexpr u32 TimeSlices = 8, TimeMarks = 16;
    using Clock = std::chrono::steady_clock;

    const Instance& instance;
    Scheduler& scheduler;
    VideoCore::TextureCache& texture_cache;
    Runtime& runtime;
    SceneTargets& scene_targets;
    vk::Device device;

    struct Pass {
        vk::UniqueDescriptorSetLayout set_layout;
        vk::UniquePipelineLayout layout;
        vk::UniquePipeline pipeline;
    };
    struct Picture {
        VideoCore::UniqueImage image;
        vk::UniqueImageView view;
    };
    struct HostBuffer {
        VkBuffer buffer{};
        VmaAllocation allocation{};
        u32* words{};
    };
    /// What is kept of one frame; `*_of`: which frame's it is (0: none).
    struct Slot {
        Picture z, dz, v, e, df; ///< render size: depth, dilated depth and vectors, edge distance, dither region
        Picture pre;             ///< display size: the frame without interface
        Picture bare;            ///< the drawn size (LayerSize), with layers: the picture before the tint, sRGB code, past 1 too
        u64 bare_of = 0;
        bool words_apart = false; ///< and no word of the world in it
        u64 scene_of = 0, pre_of = 0, whole_of = 0, no_vectors_of = 0;
        float curve = 0.0f; ///< `pre` was made with it
        bool cut = true;
    };

    Pass op, splat, fill, statics, resolve, snap, compose, atom, bare, check, resolve_layers;
    vk::UniqueSampler nearest, linear;
    std::array<Slot, 2> slots;
    Picture key, pick;          ///< render size
    Picture layer, gen, s1, sw; ///< display size, the static weights a quarter of it a side
    Picture unused;
    std::array<vk::UniqueImageView, 3> swapped_views; ///< of `over` and `tint`, to read them where red and blue are changed over
    /// The interface's layer, of 1920x1080: a smaller frame fills its corner, and a pass at the full size still fits into it.
    /// The tint over black and over white: smooth, read by its share of the picture, so one size does for all.
    Picture over, tint[2];
    SceneResolution::Size bare_size{};
    HostBuffer stats;
    std::vector<vk::Image> fresh; ///< made and still to be brought to General
    u32 width = 0, height = 0, out_width = 0, out_height = 0;
    bool ready = false, failed = false;
    u64 bytes = 0;

    u64 frame = 2; ///< the frame being collected
    Clock::time_point last_frame{};

    // The picture the interface is drawn into, this frame.
    VideoCore::ImageId picture{};
    u64 picture_uid = 0;
    bool finished = false, dirty = false;
    u32 flat_draws = 0; ///< interface draws before the picture was taken
    bool missed = false; ///< an interface draw came whose picture could not be taken
    double cover = 0.0; ///< the interface's share, of the last frame measured
    float curve = 1.0f; ///< the exponent before the sRGB coding, until it is measured

    // The interface as a layer. `level` and `building` change between frames only.
    struct Laying {
        u64 begun = 0;            ///< the frame whose layer it is
        u32 fills = 0, tints = 0; ///< draws into the layer, tints under it
        bool swapped = false, unknown = false, late = false, tint_now = false, tell = false;
        vk::ImageView world, world_swapped; ///< the world's words, over the picture before the tint; null: none
        vk::ImageView between, between_swapped; ///< the same half-way since the last frame; null: none, `world` stands for it
    } lay;
    WorldLayer::ForGenerator world_now;
    bool refused = false;          ///< a 2D draw came over the scene and no layer was begun with it
    VideoCore::ImageId noted{};    ///< the last full-size half float picture drawn into
    bool noted_swapped = false;
    int level = 0;
    bool building = false;
    u64 last_scene = 0, rest_until = 0;
    u32 faults = 0, doubts = 0, rest = LayerRest, held_run = 0, unknown_told = 0;
    u64 changed = 0; ///< the frame the last rest began with: the layers' numbers of earlier ones are old
    u32 laid_frames = 0, laid_fills = 0, laid_tints = 0, laid_empty = 0, laid_late = 0, laid_unknown = 0, rests = 0;
    u32 checked = 0;
    double off0_sum = 0.0, off1_sum = 0.0, off1_max = 0.0, off4_max = 0.0;
    u32 worst = 0;
    std::array<u8, StatSlices> stat_has{}; ///< 1 compose's numbers, 2 the layers'
    std::array<u64, StatSlices> stat_frame{};
    u64 stat_of = 0;
    u32 stat_slice = 0;

    std::array<u64, StatSlices> stat_tick{};
    u32 stat_next = 0;
    double cover_sum = 0.0, cover_max = 0.0, curve_off = 0.0;
    u32 cover_count = 0;
    u32 grids = 0; ///< tints known by their number alone, since the last line in the log
    bool unsure = false; ///< the draw the picture was taken before has no known place
    u32 words = 0; ///< words drawn with vectors since the last line in the log

    vk::UniqueQueryPool times;
    double period_ms = 0.0;
    u64 times_of = 0;
    u32 time_slice = 0;
    std::array<u64, TimeSlices> time_tick{};
    std::array<u32, TimeSlices> time_mask{};
    std::array<double, TimeMarks> time_sum{};
    std::array<u32, TimeMarks> time_count{};

    std::array<u32, WhyCount> counts{};
    Clock::time_point told{};
    u32 order_told = 0;
    int skip_told = -1;
    std::vector<std::string> order;

    const int rules_started = EnvInt("BB_NATIVE_FG_RULES", DefaultRules);
    const int view_started = EnvInt("BB_NATIVE_FG_VIEW", 0);
    const int interface_started = EnvInt("BB_NATIVE_FG_UI", 1);
    const bool log_order = EnvInt("BB_NATIVE_FG_LOG", 0) != 0;
    const bool timed = EnvInt("BB_NATIVE_FG_TIMES", 0) != 0;

    Impl(const Instance& instance_, Scheduler& scheduler_, VideoCore::TextureCache& texture_cache_,
         Runtime& runtime_, SceneTargets& scene_targets_)
        : instance{instance_}, scheduler{scheduler_}, texture_cache{texture_cache_}, runtime{runtime_},
          scene_targets{scene_targets_}, device{instance_.GetDevice()} {}

    ~Impl() {
        if (stats.buffer) {
            scheduler.Finish();
            vmaDestroyBuffer(instance.GetAllocator(), stats.buffer, stats.allocation);
        }
    }

    // ---- objects ---------------------------------------------------------------------------------

    static vk::DescriptorType Type(Kind kind) {
        return kind == Kind::Storage  ? vk::DescriptorType::eStorageImage
               : kind == Kind::Buffer ? vk::DescriptorType::eStorageBuffer
                                      : vk::DescriptorType::eCombinedImageSampler;
    }

    template <class Code>
    Pass MakePass(const Code& code, std::initializer_list<Kind> kinds, u32 push_size) {
        Pass pass;
        std::array<vk::DescriptorSetLayoutBinding, 19> bindings{};
        u32 n = 0;
        for (const auto kind : kinds) {
            bindings[n] = {.binding = n,
                           .descriptorType = Type(kind),
                           .descriptorCount = 1,
                           .stageFlags = vk::ShaderStageFlagBits::eCompute};
            ++n;
        }
        pass.set_layout = Check(device.createDescriptorSetLayoutUnique({
            .flags = vk::DescriptorSetLayoutCreateFlagBits::ePushDescriptorKHR,
            .bindingCount = n,
            .pBindings = bindings.data(),
        }));
        const vk::PushConstantRange push{vk::ShaderStageFlagBits::eCompute, 0, push_size};
        pass.layout = Check(device.createPipelineLayoutUnique({
            .setLayoutCount = 1,
            .pSetLayouts = &*pass.set_layout,
            .pushConstantRangeCount = push_size ? 1u : 0u,
            .pPushConstantRanges = push_size ? &push : nullptr,
        }));
        const auto module = CompileSPV(code, device);
        pass.pipeline = CreateComputePipeline(device, module, *pass.layout);
        device.destroyShaderModule(module);
        return pass;
    }

    void Make(Picture& p, vk::Format format, u32 w, u32 h, bool drawn = false) {
        p.view.reset();
        p.image = VideoCore::UniqueImage(device, instance.GetAllocator());
        p.image.Create(vk::ImageCreateInfo{
            .imageType = vk::ImageType::e2D,
            .format = format,
            .extent = {w, h, 1},
            .mipLevels = 1,
            .arrayLayers = 1,
            .samples = vk::SampleCountFlagBits::e1,
            .tiling = vk::ImageTiling::eOptimal,
            .usage = (drawn ? vk::ImageUsageFlagBits::eColorAttachment : vk::ImageUsageFlagBits::eStorage) |
                     vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eTransferDst,
            .initialLayout = vk::ImageLayout::eUndefined,
        });
        p.view = Check(device.createImageViewUnique({
            .image = vk::Image(p.image),
            .viewType = vk::ImageViewType::e2D,
            .format = format,
            .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
        }));
        bytes += device.getImageMemoryRequirements(vk::Image(p.image)).size;
        fresh.push_back(vk::Image(p.image));
    }

    /// The new pictures to General.
    void Settle() {
        std::vector<vk::ImageMemoryBarrier2> barriers;
        for (const vk::Image image : fresh) {
            barriers.push_back({.dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
                                .dstAccessMask = vk::AccessFlagBits2::eMemoryRead |
                                                 vk::AccessFlagBits2::eMemoryWrite,
                                .oldLayout = vk::ImageLayout::eUndefined,
                                .newLayout = vk::ImageLayout::eGeneral,
                                .image = image,
                                .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1}});
        }
        fresh.clear();
        scheduler.CommandBuffer().pipelineBarrier2(
            {.imageMemoryBarrierCount = u32(barriers.size()), .pImageMemoryBarriers = barriers.data()});
    }

    /// Once: pipelines, samplers, the statistics, and whether 32-bit image atomics work. Outside a render pass.
    bool Start() {
        if (ready || failed) return ready;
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
        constexpr Kind D = Kind::Sampled, L = Kind::Linear, I = Kind::Storage, B = Kind::Buffer;
        op = MakePass(NFG_OP_COMP, {D, D, I, I, I, I, I}, sizeof(OpPush));
        splat = MakePass(NFG_SPLAT_COMP, {I, I, I, I}, sizeof(SplatPush));
        fill = MakePass(NFG_FILL_COMP, {I, I, I, I, I}, sizeof(FillPush));
        statics = MakePass(NFG_STATIC_COMP, {L, L, I, I, I, I, I, I, I}, sizeof(StaticPush));
        resolve = MakePass(NFG_RESOLVE_COMP, {L, L, I, I, I, L, L, I, I, B, L, I, B, I, I, I, I, I},
                           sizeof(ResolvePush));
        snap = MakePass(NFG_SNAP_COMP, {D, I}, sizeof(SnapPush));
        compose = MakePass(NFG_COMPOSE_COMP, {D, D, I, I, B}, sizeof(ComposePush));
        atom = MakePass(NFG_ATOM_COMP, {I}, 0);
        bare = MakePass(NFG_BARE_COMP, {D, I}, sizeof(BarePush));
        check = MakePass(NFG_LAYERS_COMP, {D, D, D, D, L, L, I, B, D}, sizeof(LayersPush));
        resolve_layers = MakePass(NFG_RESOLVE_LAYERS_COMP, {L, L, I, I, I, L, L, D, I, B, L, L, B, L, I, I, D, I, I},
                                  sizeof(ResolveLayersPush));
        // The statistics, and at the end the atomics test's 64x64 words.
        const VkBufferCreateInfo info{
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .size = (StatSlices * StatWords + 4096) * sizeof(u32),
            .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        };
        const VmaAllocationCreateInfo how{
            .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT,
            .usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
        };
        VmaAllocationInfo made{};
        if (vmaCreateBuffer(instance.GetAllocator(), &info, &how, &stats.buffer, &stats.allocation, &made) !=
            VK_SUCCESS) {
            failed = true;
            std::printf("Native FG: off: no memory for its statistics\n");
            return false;
        }
        stats.words = static_cast<u32*>(made.pMappedData);
        std::memset(stats.words, 0, info.size);
        Make(unused, vk::Format::eR8G8B8A8Unorm, 1, 1);
        if (timed && instance.IsHostQueryResetSupported()) {
            times = Check(device.createQueryPoolUnique(
                {.queryType = vk::QueryType::eTimestamp, .queryCount = TimeSlices * TimeMarks}));
            period_ms = instance.GetPhysicalDevice().getProperties().limits.timestampPeriod * 1e-6;
        }
        if (!AtomicsWork()) {
            failed = true;
            std::printf("Native FG: off: the driver's 32-bit image atomics gave a wrong result\n");
            std::fflush(stdout);
            return false;
        }
        ready = true;
        std::printf("Native FG: ready (image atomics tested; rules %d, interface apart %d, times %d)\n",
                    rules_started, interface_started, int(bool(times)));
        std::fflush(stdout);
        return true;
    }

    /// atom.comp: 32768 atomic maxima on a 64x64 picture against the same ones made here.
    bool AtomicsWork() {
        const auto hash = [](u32 n) {
            n ^= n >> 16;
            n *= 0x7feb352du;
            n ^= n >> 15;
            n *= 0x846ca68bu;
            n ^= n >> 16;
            return n;
        };
        std::array<u32, 4096> want{};
        for (u32 n = 0; n < 32768; ++n) {
            u32& at = want[hash(n) & 4095u];
            at = std::max(at, hash(n ^ 0x9e3779b9u) | 1u);
        }
        Picture test;
        Make(test, vk::Format::eR32Uint, 64, 64);
        Settle();
        const auto cmd = scheduler.CommandBuffer();
        Clear(cmd, test);
        Barrier(cmd);
        Dispatch(cmd, atom, {{Kind::Storage, *test.view}}, nullptr, 0, 128, 1);
        Barrier(cmd);
        const vk::BufferImageCopy region{
            .bufferOffset = StatSlices * StatWords * sizeof(u32),
            .imageSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1},
            .imageExtent = {64, 64, 1},
        };
        cmd.copyImageToBuffer(vk::Image(test.image), vk::ImageLayout::eGeneral, vk::Buffer{stats.buffer}, region);
        ToHost(cmd, vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferWrite);
        scheduler.Finish();
        vmaInvalidateAllocation(instance.GetAllocator(), stats.allocation, 0, VK_WHOLE_SIZE);
        return std::memcmp(stats.words + StatSlices * StatWords, want.data(), sizeof(want)) == 0;
    }

    static void ToHost(vk::CommandBuffer cmd, vk::PipelineStageFlags2 stage, vk::AccessFlags2 access) {
        const vk::MemoryBarrier2 to_host{.srcStageMask = stage,
                                         .srcAccessMask = access,
                                         .dstStageMask = vk::PipelineStageFlagBits2::eHost,
                                         .dstAccessMask = vk::AccessFlagBits2::eHostRead};
        cmd.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &to_host});
    }

    static void Clear(vk::CommandBuffer cmd, const Picture& p) {
        const vk::ImageSubresourceRange range{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
        cmd.clearColorImage(vk::Image(p.image), vk::ImageLayout::eGeneral, vk::ClearColorValue{}, range);
    }

    /// The pictures of the render size. A new size is rare: it waits for the GPU.
    void EnsureRender(u32 w, u32 h) {
        if (w == width && h == height) return;
        scheduler.Finish();
        width = w;
        height = h;
        bytes = 0;
        for (auto& s : slots) {
            Make(s.z, vk::Format::eR32Sfloat, w, h);
            Make(s.dz, vk::Format::eR32Sfloat, w, h);
            Make(s.v, vk::Format::eR16G16Sfloat, w, h);
            Make(s.e, vk::Format::eR8Unorm, w, h);
            Make(s.df, vk::Format::eR8Uint, w, h);
            s.scene_of = s.whole_of = 0;
        }
        Make(key, vk::Format::eR32Uint, w, h);
        Make(pick, vk::Format::eR32G32Uint, w, h);
        Settle();
        std::printf("Native FG: scene %ux%u, %.0f MB\n", w, h, double(bytes) / 1048576.0);
    }

    void EnsureDisplay(u32 w, u32 h) {
        if (w == out_width && h == out_height) return;
        scheduler.Finish();
        out_width = w;
        out_height = h;
        bytes = 0;
        for (auto& s : slots) {
            Make(s.pre, vk::Format::eR8G8B8A8Unorm, w, h);
            s.pre_of = s.whole_of = 0;
        }
        Make(layer, vk::Format::eR8G8B8A8Unorm, w, h);
        Make(gen, vk::Format::eR8G8B8A8Unorm, w, h);
        Make(s1, vk::Format::eR32Sfloat, (w + 3) / 4, (h + 3) / 4);
        Make(sw, vk::Format::eR8Unorm, (w + 3) / 4, (h + 3) / 4);
        Settle();
        std::printf("Native FG: display %ux%u, %.0f MB\n", w, h, double(bytes) / 1048576.0);
    }

    /// What the interface is drawn at: the output's size below 1080p, with an upscaler or without. (Not on a
    /// screen of another shape: the output is then never this size, and there are no layers, as before.)
    static SceneResolution::Size LayerSize() {
        return BbOutput::Shape() == 1.0f ? BbOutput::Drawn() : SceneResolution::Size{};
    }

    void EnsureLayers() {
        const auto size = LayerSize();
        if (over.view && size == bare_size) return;
        scheduler.EndRendering();
        bytes = 0;
        for (auto& s : slots) {
            // Another output: commands recorded so far may still read the old one.
            if (s.bare.view) scheduler.DeferOperation([old = std::make_shared<Picture>(std::move(s.bare))] {});
            Make(s.bare, vk::Format::eR16G16B16A16Sfloat, size.width, size.height);
            s.bare_of = 0;
        }
        bare_size = size;
        if (over.view) {
            Settle();
            std::printf("Native FG: the interface's layers used at %ux%u\n", size.width, size.height);
            return;
        }
        Make(over, vk::Format::eR16G16B16A16Sfloat, GameWidth, GameHeight, true);
        for (auto& t : tint) Make(t, vk::Format::eR16G16B16A16Sfloat, TintWidth, TintHeight, true);
        for (u32 i = 0; const Picture* p : {&over, &tint[0], &tint[1]}) {
            swapped_views[i++] = Check(device.createImageViewUnique({
                .image = vk::Image(p->image),
                .viewType = vk::ImageViewType::e2D,
                .format = vk::Format::eR16G16B16A16Sfloat,
                .components = {.r = vk::ComponentSwizzle::eB, .b = vk::ComponentSwizzle::eR},
                .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
            }));
        }
        Settle();
        std::printf("Native FG: the interface's layers %ux%u, used at %ux%u, tint %ux%u, %.0f MB\n", GameWidth, GameHeight,
                    size.width, size.height, TintWidth, TintHeight, double(bytes) / 1048576.0);
    }

    // ---- recording -------------------------------------------------------------------------------

    void Dispatch(vk::CommandBuffer cmd, const Pass& pass, std::initializer_list<Bind> binds, const void* push,
                  u32 push_size, u32 x, u32 y) const {
        std::array<vk::DescriptorImageInfo, 19> images{};
        std::array<vk::DescriptorBufferInfo, 19> buffers{};
        std::array<vk::WriteDescriptorSet, 19> writes{};
        u32 i = 0;
        for (const auto& bind : binds) {
            writes[i] = {.dstBinding = i, .descriptorCount = 1, .descriptorType = Type(bind.kind)};
            if (bind.kind == Kind::Buffer) {
                buffers[i] = vk::DescriptorBufferInfo{bind.buffer, 0, VK_WHOLE_SIZE};
                writes[i].pBufferInfo = &buffers[i];
            } else {
                images[i] = {.sampler = bind.kind == Kind::Linear    ? *linear
                                        : bind.kind == Kind::Sampled ? *nearest
                                                                     : vk::Sampler{},
                             .imageView = bind.view,
                             .imageLayout = vk::ImageLayout::eGeneral};
                writes[i].pImageInfo = &images[i];
            }
            ++i;
        }
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *pass.pipeline);
        cmd.pushDescriptorSetKHR(vk::PipelineBindPoint::eCompute, *pass.layout, 0, i, writes.data());
        if (push_size) {
            cmd.pushConstants(*pass.layout, vk::ShaderStageFlagBits::eCompute, 0, push_size, push);
        }
        cmd.dispatch(x, y, 1);
    }

    /// BB_NATIVE_FG_TIMES=1. Marks: 0-1 the scene's pass, 2-3 the picture without interface, 4-5 the interface
    /// apart, 5-6 generated, 6-7 copied, 8-9 the picture before the tint and the layer emptied, 12-13 the
    /// layers compared (the tint's pair is a pass of its own size in perf.log). Every one follows a barrier.
    void Mark(vk::CommandBuffer cmd, u32 slice, u32 mark) const {
        if (times) {
            cmd.writeTimestamp2(vk::PipelineStageFlagBits2::eAllCommands, *times, slice * TimeMarks + mark);
        }
    }
    void Marked(std::initializer_list<u32> marks) {
        for (const u32 m : marks) time_mask[time_slice] |= 1u << m;
    }
    /// The first step of a frame: takes the times of the slice it will use (eight frames old) and frees it.
    void OpenTimes() {
        if (!times || times_of == frame) return;
        times_of = frame;
        time_slice = u32(frame % TimeSlices);
        const u32 mask = std::exchange(time_mask[time_slice], 0);
        if (mask) {
            scheduler.Wait(time_tick[time_slice]); // (long done; a slice in use must not be reset)
            std::array<u64, TimeMarks * 2> data{};
            (void)device.getQueryPoolResults(*times, time_slice * TimeMarks, TimeMarks, sizeof(data), data.data(),
                                             2 * sizeof(u64),
                                             vk::QueryResultFlagBits::e64 |
                                                 vk::QueryResultFlagBits::eWithAvailability);
            for (const auto [from, to] : {std::pair{0u, 1u}, {2u, 3u}, {4u, 5u}, {5u, 6u}, {6u, 7u}, {8u, 9u}, {12u, 13u}}) {
                if ((mask >> to & 1) && (mask >> from & 1) && data[2 * to + 1] && data[2 * from + 1]) {
                    time_sum[to] += double(data[2 * to] - data[2 * from]) * period_ms;
                    ++time_count[to];
                }
            }
        }
        device.resetQueryPool(*times, time_slice * TimeMarks, TimeMarks);
    }

    [[nodiscard]] Slot& Now() {
        return slots[frame & 1];
    }
    [[nodiscard]] Slot& Last() {
        return slots[~frame & 1];
    }

    // ---- the steps -------------------------------------------------------------------------------

    void OnScene(const SceneInputs& in) {
        if (Now().scene_of == frame) return; // (one scene a frame)
        if (!in.motion) {
            Now().no_vectors_of = frame;
            return;
        }
        // Below 2^23 texels: the splat key holds the texel's index.
        if (!in.width || !in.height || u64(in.width) * in.height > (1u << 23)) return;
        scheduler.EndRendering();
        if (!Start()) return;
        OpenTimes();
        EnsureRender(in.width, in.height);
        Slot& s = Now();
        s.cut = in.cut;
        s.scene_of = frame;
        const OpPush push{s32(width), s32(height), 1.15f, 1e-4f, 1u | 2u | (in.reversed ? 0u : 4u) | (Figures() ? 8u : 0u)};
        const auto cmd = scheduler.CommandBuffer();
        Barrier(cmd);
        Mark(cmd, time_slice, 0);
        Dispatch(cmd, op,
                 {{Kind::Sampled, in.depth}, {Kind::Sampled, in.motion}, {Kind::Storage, *s.z.view},
                  {Kind::Storage, *s.dz.view}, {Kind::Storage, *s.v.view}, {Kind::Storage, *s.e.view},
                  {Kind::Storage, *s.df.view}},
                 &push, sizeof(push), (width + 15) / 16, (height + 15) / 16);
        Barrier(cmd);
        Mark(cmd, time_slice, 1);
        Marked({0, 1});
    }

    struct Source {
        vk::ImageView view{};
        u32 width = 0, height = 0;
    };
    /// The game's picture as it is now, for a compute pass: the reduced one when the output is below 1080p.
    Source ReadPicture(VideoCore::ImageId id) {
        auto& image = texture_cache.GetImage(id);
        VideoCore::ImageViewInfo info;
        info.format = image.info.pixel_format;
        if (scene_targets.ProxyCurrent(image)) {
            const auto size = scene_targets.ProxySize(image);
            return {scene_targets.Read(id, info).view, size.width, size.height};
        }
        const vk::ImageView view = *image.FindView(info).image_view;
        runtime.Transit(&image, vk::ImageLayout::eGeneral, vk::PipelineStageFlagBits2::eComputeShader,
                        vk::AccessFlagBits2::eShaderRead);
        runtime.FlushBarriers();
        return {view, image.info.size.width, image.info.size.height};
    }

    void NoteOrder(const Scene::Draw& draw, VideoCore::ImageId color, bool interface, const BbUi2D::Box& box) {
        char line[192];
        std::snprintf(line, sizeof(line), "vs %08llx ps %08llx target %u format %u %ux%u%s%s n %u%s box %.0f %.0f %.0f %.0f",
                      (unsigned long long)draw.vs_hash, (unsigned long long)draw.ps_hash, color.index,
                      draw.color_format, draw.width, draw.height, draw.depth_id ? " depth" : "",
                      interface ? " 2D" : "", draw.elements, draw.blend ? " blend" : "", box.left, box.top,
                      box.right, box.bottom);
        if (order.empty() || order.back() != line) order.emplace_back(line);
    }

    /// A draw after the scene, for the layers.
    void Lay(const Scene::Draw& draw, VideoCore::ImageId color, bool interface, LayerDraw kind, bool swapped) {
        if (kind == LayerDraw::Nothing) return;
        if (draw.color_format != u32(vk::Format::eR16G16B16A16Sfloat) || draw.width != GameWidth ||
            draw.height != GameHeight) {
            return;
        }
        if (draw.ps_hash == CompositePixel || draw.ps_hash == SmaaBlendPixel) {
            lay = {}; // what was taken before is not the whole scene
            refused = false;
            return;
        }
        Slot& s = Now();
        if (lay.begun != frame) {
            if (!interface) return;
            refused = true; // (until it has begun)
            if (s.scene_of != frame || !over.view) return;
            Begin(color, swapped);
            if (lay.begun != frame) return;
            refused = false;
        }
        if (color != picture) kind = LayerDraw::Other;
        if (kind == LayerDraw::Tint && lay.fills == 0) {
            ++lay.tints;
            lay.tint_now = true;
        } else if (kind == LayerDraw::Fills) {
            ++lay.fills;
        } else if (kind == LayerDraw::Late) {
            lay.late = true;
            lay.tell = unknown_told < 40;
        } else {
            lay.unknown = true;
            lay.tell = unknown_told < 40;
        }
    }

    /// Before the first draw over the finished scene.
    void Begin(VideoCore::ImageId color, bool swapped) {
        scheduler.EndRendering();
        OpenTimes();
        const Source from = ReadPicture(color);
        if (from.width != bare_size.width || from.height != bare_size.height) return;
        lay = {.begun = frame, .swapped = swapped, .world = world_now.layer, .world_swapped = world_now.swapped,
               .between = world_now.between, .between_swapped = world_now.between_swapped};
        picture = color;
        picture_uid = texture_cache.GetImage(color).image_uid;
        Slot& s = Now();
        s.bare_of = frame;
        s.words_apart = world_now.apart;
        Marked({8, 9});
        scheduler.Record([this, view = from.view, to = *s.bare.view, slice = time_slice, swapped, size = bare_size](vk::CommandBuffer cmd) {
            Barrier(cmd);
            Mark(cmd, slice, 8);
            const BarePush push{s32(size.width), s32(size.height), swapped ? 1u : 0u};
            Dispatch(cmd, bare, {{Kind::Sampled, view}, {Kind::Storage, to}}, &push, sizeof(push),
                     (size.width + 15) / 16, (size.height + 15) / 16);
            const vk::ImageSubresourceRange range{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
            cmd.clearColorImage(vk::Image(over.image), vk::ImageLayout::eGeneral,
                                vk::ClearColorValue{std::array{0.0f, 0.0f, 0.0f, 1.0f}}, range);
            Barrier(cmd);
            Mark(cmd, slice, 9);
        });
    }

    /// The frame is finished and no 2D draw came over its scene: the picture is all scene, the layers stay empty.
    void BeginEmpty() {
        if (lay.begun == frame || refused || Now().scene_of != frame || !over.view || !noted ||
            texture_cache.GetImage(noted).info.pixel_format != vk::Format::eR16G16B16A16Sfloat) {
            return;
        }
        Begin(noted, noted_swapped);
        if (lay.begun == frame) ++laid_empty;
    }

    [[nodiscard]] u32 Parts() const {
        return (lay.tints ? 1u : 0u) | (lay.fills ? 2u : 0u) | (lay.world ? 4u : 0u);
    }

    /// Between two frames: whether the next one's interface goes into the layer.
    void NextLayers() {
        if (Now().scene_of == frame) last_scene = frame;
        if (building && lay.begun == frame) {
            ++laid_frames;
            laid_fills += lay.fills;
            laid_tints += lay.tints;
            laid_late += lay.late;
            laid_unknown += lay.unknown;
            const bool fault = lay.unknown || lay.late;
            faults = Leak(faults, fault);
            held_run = fault ? 0 : held_run + 1;
            if (held_run >= LayerHolds) rest = LayerRest;
            if (faults >= FaultLimit || doubts >= FaultLimit) {
                std::printf("Native FG: the interface is cut out of the frame for %u frames: %s\n", rest,
                            faults >= FaultLimit ? "draws that no layer holds or that came too late for it"
                                                 : "its layer did not give the real frame");
                rest_until = frame + rest;
                rest = std::min(2 * rest, LayerRestMost);
                faults = doubts = held_run = 0;
                changed = frame;
                ++rests;
            }
        }
        lay = {};
        level = LayerLevel();
        building = level != LayersOff && ready && !failed && SceneResolution::Size{out_width, out_height} == LayerSize() &&
                   last_scene && frame - last_scene < LayerLinger && frame >= rest_until;
        if (building) EnsureLayers();
        layers_live.store(building, std::memory_order_relaxed);
    }

    [[nodiscard]] bool UsesLayers() const {
        return building && (level == LayersUsed || level == LayersUsedCompared);
    }

    /// The layers against the real frame: whole, or every 8th pixel a side; that alone gives the display curve.
    void Compare(vk::ImageView real) {
        const Slot& s = Now();
        const u32 slice = OpenStats(2);
        scheduler.EndRendering();
        const bool whole = level >= LayersCompared;
        const LayersPush push{s32(out_width), s32(out_height), whole ? 1 : 8, curve, Parts(), slice * StatWords + LayerStats, 0};
        const u32 step = whole ? 16 : 128;
        const vk::ImageView with = ReadPicture(picture).view;
        Marked({12, 13});
        scheduler.Record([this, real, with, under = *s.bare.view, push, mark = time_slice, swapped = lay.swapped, world = WorldView(), x = (out_width + step - 1) / step,
                          y = (out_height + step - 1) / step](vk::CommandBuffer cmd) {
            Barrier(cmd);
            Mark(cmd, mark, 12);
            DispatchCheck(cmd, real, with, under, push, swapped, world, x, y);
            Barrier(cmd);
            ToHost(cmd, vk::PipelineStageFlagBits2::eComputeShader, vk::AccessFlagBits2::eShaderStorageWrite);
            Mark(cmd, mark, 13);
        });
    }
    /// To read them with red and blue in their places: 0 the layer, 1 the tint over black, 2 over white.
    [[nodiscard]] vk::ImageView LayerView(bool swapped, u32 which) const {
        return swapped ? *swapped_views[which] : which == 0 ? *over.view : *tint[which - 1].view;
    }
    /// The world's words, or any picture in their place when there are none (`parts` says so).
    [[nodiscard]] vk::ImageView WorldView() const {
        return !lay.world ? *over.view : lay.swapped ? lay.world_swapped : lay.world;
    }
    /// The same for the generated frame.
    [[nodiscard]] vk::ImageView WorldBetweenView() const {
        return !lay.world || !lay.between ? WorldView() : lay.swapped ? lay.between_swapped : lay.between;
    }
    void DispatchCheck(vk::CommandBuffer cmd, vk::ImageView real, vk::ImageView with, vk::ImageView under,
                       const LayersPush& push, bool swapped, vk::ImageView world, u32 x, u32 y) const {
        Dispatch(cmd, check,
                 {{Kind::Sampled, real}, {Kind::Sampled, with}, {Kind::Sampled, under},
                  {Kind::Sampled, LayerView(swapped, 0)}, {Kind::Linear, LayerView(swapped, 1)},
                  {Kind::Linear, LayerView(swapped, 2)}, {Kind::Storage, *gen.view},
                  {Kind::Buffer, {}, vk::Buffer{stats.buffer}}, {Kind::Sampled, world}},
                 &push, sizeof(push), x, y);
    }

    void NoteWrite(u64 address) {
        if (lay.begun == frame && !finished && picture && texture_cache.GetImage(picture).info.guest_address == address) {
            if (!lay.unknown && unknown_told < 40) {
                ++unknown_told;
                std::printf("Native FG: no layer holds a compute pass into the picture\n");
            }
            lay.unknown = true;
        }
    }

    void OnDraw(const Scene::Draw& draw, VideoCore::ImageId color, bool after_scene, bool interface,
                const BbUi2D::Box& box, LayerDraw kind, bool swapped) {
        lay.tint_now = false; // (the last tint was not drawn)
        if (!after_scene || !color) return;
        if (finished) {
            // Something is drawn into the picture after the brightness pass read it: not this frame's any more.
            dirty |= color == picture;
            return;
        }
        if (log_order && order_told < 3) NoteOrder(draw, color, interface, box);
        if (draw.ps_hash == BrightnessPixel) {
            if (building) BeginEmpty();
            finished = true;
            return;
        }
        if (building) {
            Lay(draw, color, interface, kind, swapped);
            if (UsesLayers()) return;
        } else if (kind == LayerDraw::Other && frame < rest_until && color == picture) {
            rest_until = std::max(rest_until, frame + LayerRest);
        }
        if (Choice(BbLive::native_fg_ui, interface_started) == 0) return;
        if (!ready || out_width == 0) {
            missed |= interface;
            return;
        }
        if (draw.color_format != u32(vk::Format::eR16G16B16A16Sfloat) || draw.width != GameWidth ||
            draw.height != GameHeight) {
            missed |= interface;
            return;
        }
        Slot& s = Now();
        if (draw.ps_hash == CompositePixel || draw.ps_hash == SmaaBlendPixel) {
            s.pre_of = 0; // what was taken before is not the whole scene
            missed = false;
            flat_draws = 0;
            return;
        }
        if (!interface || s.pre_of == frame) return;
        // The game tints the whole scene with a blended rectangle before its interface: part of the scene. Taken
        // before it, most of the picture would count as interface and stand still between real frames.
        const int skip = BbLive::native_fg_skip.load(std::memory_order_relaxed);
        const bool tint = draw.blend && BbUi2D::SpansWidth(box) && BbUi2D::SpansHeight(box);
        if (skip >= 0 ? int(flat_draws++) < skip : tint) return;
        missed = true;
        if (s.scene_of != frame) return;
        unsure = !box.Known();
        scheduler.EndRendering();
        OpenTimes();
        const Source from = ReadPicture(color);
        if (from.width != out_width || from.height != out_height) {
            static bool said = false;
            if (!std::exchange(said, true)) {
                std::printf("Native FG: the game's picture is %ux%u, the frame %ux%u: the interface cannot be "
                            "told apart\n",
                            from.width, from.height, out_width, out_height);
            }
            return;
        }
        missed = false;
        picture = color;
        picture_uid = texture_cache.GetImage(color).image_uid;
        s.pre_of = frame;
        s.curve = curve;
        const SnapPush push{s32(out_width), s32(out_height), s.curve};
        const bool mark = (time_mask[time_slice] & 4u) == 0; // (taken again after a composite: timed once)
        if (mark) Marked({2, 3});
        scheduler.Record([this, view = from.view, to = *s.pre.view, push, slice = time_slice, mark,
                          x = (out_width + 15) / 16, y = (out_height + 15) / 16](vk::CommandBuffer cmd) {
            Barrier(cmd);
            if (mark) Mark(cmd, slice, 2);
            Dispatch(cmd, snap, {{Kind::Sampled, view}, {Kind::Storage, to}}, &push, sizeof(push), x, y);
            Barrier(cmd);
            if (mark) Mark(cmd, slice, 3);
        });
    }

    bool Generate(vk::Image real, vk::ImageView real_view, vk::Format format, u32 w, u32 h, vk::Image to,
                  bool& recorded) {
        const auto now = Clock::now();
        const bool gap = now - last_frame > std::chrono::milliseconds(100);
        last_frame = now;
        const Why why = Step(real, real_view, format, w, h, to, gap, recorded);
        ++counts[why];
        time_tick[time_slice] = scheduler.CurrentTick();
        Tell(now);
        if (!order.empty() && ++order_told <= 3) {
            std::printf("Native FG: draws after the scene, frame %llu:\n", (unsigned long long)frame);
            for (const auto& line : order) std::printf("  %s\n", line.c_str());
        }
        order.clear();
        NextLayers();
        ++frame;
        finished = dirty = missed = refused = false;
        noted = {};
        flat_draws = 0;
        if (const int skip = BbLive::native_fg_skip.load(std::memory_order_relaxed); skip != skip_told) {
            skip_told = skip;
            order_told = 0; // (the list again, by hand)
        }
        picture = {};
        return why == Made;
    }

    Why Step(vk::Image real, vk::ImageView real_view, vk::Format format, u32 w, u32 h, vk::Image to, bool gap,
             bool& recorded) {
        if (!feeding.load(std::memory_order_relaxed)) return Paused;
        if (format != vk::Format::eR8G8B8A8Unorm) return BadFormat;
        Slot &c = Now(), &a = Last();
        if (c.no_vectors_of == frame) return NoVectors;
        if (c.scene_of != frame || !ready) return NoScene;
        if (w != out_width || h != out_height) {
            scheduler.EndRendering();
            EnsureDisplay(w, h); // (this frame has no picture without interface yet)
        }
        const bool laid = building && lay.begun == frame && picture &&
                          texture_cache.GetImage(picture).image_uid == picture_uid;
        const Why held = !laid            ? NoPicture
                         : lay.unknown    ? LayerUnknown
                         : lay.late       ? LayerLate
                         : dirty || !finished ? PictureChanged
                                          : Made;
        if (held == Made && level != LayersFilled) {
            Compare(real_view);
            recorded = true;
        }
        if (UsesLayers()) {
            if (held != Made) return held;
            if (a.scene_of != frame - 1 || a.bare_of != frame - 1 || a.words_apart != c.words_apart) return NoLast;
            if (c.cut) return Cut;
            if (gap) return Gap;
            if (!generating.load(std::memory_order_relaxed)) return Paused;
            recorded = true;
            Between(real, real_view, to, true);
            return Made;
        }
        bool apart = Choice(BbLive::native_fg_ui, interface_started) != 0;
        if (apart && c.pre_of != frame && finished && !missed) {
            apart = false; // nothing of an interface was drawn: the frame is the picture
        } else if (apart) {
            if (dirty) return PictureChanged;
            if (c.pre_of != frame || !picture || texture_cache.GetImage(picture).image_uid != picture_uid) {
                return NoPicture;
            }
        }
        Compose(real_view, apart);
        c.whole_of = frame;
        recorded = true;
        if (a.scene_of != frame - 1 || a.whole_of != frame - 1) return NoLast;
        if (c.cut) return Cut;
        if (gap) return Gap;
        if (apart && cover > CoveredShare) return Covered;
        if (apart && unsure && cover > UnsureShare) return Unsure;
        if (!generating.load(std::memory_order_relaxed)) return Paused;
        Between(real, real_view, to, false);
        return Made;
    }

    /// This frame's words of the statistics, emptied; those they held are read first.
    u32 OpenStats(u8 has) {
        if (stat_of != frame) {
            stat_of = frame;
            ReadStats();
            stat_slice = std::exchange(stat_next, (stat_next + 1) % StatSlices);
            stat_has[stat_slice] = 0;
            stat_frame[stat_slice] = frame;
            std::memset(stats.words + stat_slice * StatWords, 0, StatWords * sizeof(u32));
            vmaFlushAllocation(instance.GetAllocator(), stats.allocation, stat_slice * StatWords * sizeof(u32),
                               StatWords * sizeof(u32));
        }
        stat_has[stat_slice] |= has;
        stat_tick[stat_slice] = scheduler.CurrentTick();
        return stat_slice;
    }

    void Compose(vk::ImageView real, bool apart) {
        const Slot& s = Now();
        OpenTimes();
        const u32 slice = OpenStats(1);
        scheduler.EndRendering();
        const int ui = Choice(BbLive::native_fg_ui, interface_started);
        const vk::ImageView with = apart ? ReadPicture(picture).view : *unused.view;
        const ComposePush push{s32(out_width), s32(out_height), s.curve, apart ? 1u : 0u, slice * StatWords,
                               float(ui > 1 ? ui - 2 : GlassCodes) / 255.0f};
        Marked({4, 5});
        scheduler.Record([this, real, with, pre = *s.pre.view, push, mark = time_slice,
                          x = (out_width + 15) / 16, y = (out_height + 15) / 16](vk::CommandBuffer cmd) {
            Barrier(cmd);
            Mark(cmd, mark, 4);
            Dispatch(cmd, compose,
                     {{Kind::Sampled, real}, {Kind::Sampled, with}, {Kind::Storage, pre},
                      {Kind::Storage, *layer.view}, {Kind::Buffer, {}, vk::Buffer{stats.buffer}}},
                     &push, sizeof(push), x, y);
            Barrier(cmd);
            ToHost(cmd, vk::PipelineStageFlagBits2::eComputeShader, vk::AccessFlagBits2::eShaderStorageWrite);
            Mark(cmd, mark, 5);
        });
    }

    void Between(vk::Image real, vk::ImageView real_view, vk::Image to, bool layers) {
        const u32 now = u32(frame & 1);
        const int rules = Choice(BbLive::native_fg_rules, rules_started);
        const int view = Choice(BbLive::native_fg_view, view_started);
        const bool look = view >= LayerError && view <= LayerTint && building && lay.begun == frame;
        view_now.store(look ? int(OnlyGenerated) : view, std::memory_order_relaxed);
        const vk::ImageView with = look ? ReadPicture(picture).view : vk::ImageView{};
        const u32 parts = Parts();
        Marked({6, 7});
        if (layers) Marked({5});
        scheduler.Record([this, now, rules, view, real, real_view, with, look, layers, parts, swapped = lay.swapped, world = WorldView(), half_way = WorldBetweenView(), shape = curve, to,
                          mark = time_slice](vk::CommandBuffer cmd) {
            const Slot &a = slots[now ^ 1], &c = slots[now];
            const vk::ImageView before = layers ? *a.bare.view : *a.pre.view, after = layers ? *c.bare.view : *c.pre.view;
            const float t = 0.5f, ratio = 1.05f;
            if (layers) Mark(cmd, mark, 5);
            const s32 iw = s32(width), ih = s32(height), W = s32(out_width), H = s32(out_height);
            const u32 rx = (width + 15) / 16, ry = (height + 15) / 16;
            const bool repeat = view == RepeatReal, figures = Figures(), statics_on = !repeat && (rules & Static) && !figures;
            if (!repeat) {
                // The splat key: the depth's code above, the texel's index below (vka_fgmv.c key_lay).
                u32 index_bits = 20;
                while (index_bits < 23 && ((width * height - 1) >> index_bits)) ++index_bits;
                const u32 depth_bits = 32 - index_bits, coarser = 12 - depth_bits;
                Clear(cmd, key);
                Barrier(cmd);
                const SplatPush sp{iw, ih, t, 1.0f, 1.0f, 16 + coarser, s32(12288u >> coarser),
                                   s32((1u << depth_bits) - 1), index_bits, (1u << index_bits) - 1};
                Dispatch(cmd, splat,
                         {{Kind::Storage, *c.dz.view}, {Kind::Storage, *c.v.view}, {Kind::Storage, *key.view},
                          {Kind::Storage, *c.df.view}},
                         &sp, sizeof(sp), rx, ry);
                Barrier(cmd);
                const FillPush fp{iw, ih, 6, 1u, sp.imask};
                Dispatch(cmd, fill,
                         {{Kind::Storage, *key.view}, {Kind::Storage, *c.dz.view}, {Kind::Storage, *c.v.view},
                          {Kind::Storage, *pick.view}, {Kind::Storage, *pick.view}},
                         &fp, sizeof(fp), rx, ry);
                Barrier(cmd);
            }
            if (statics_on) {
                const s32 hw = (W + 3) / 4, hh = (H + 3) / 4;
                StaticPush st{W, H, iw, ih, hw, hh, t, 1.0f, 1.0f, ratio, float(iw) / float(W),
                              float(ih) / float(H), float(W) / float(iw), float(H) / float(ih),
                              1u | 4u | (rules & StaticDepth ? 2u : 0u)};
                const auto pass = [&](u32 x, u32 y) {
                    Dispatch(cmd, statics,
                             {{Kind::Linear, before}, {Kind::Linear, after},
                              {Kind::Storage, *pick.view}, {Kind::Storage, *a.z.view},
                              {Kind::Storage, *c.z.view}, {Kind::Storage, *a.dz.view},
                              {Kind::Storage, *c.dz.view}, {Kind::Storage, *sw.view},
                              {Kind::Storage, *s1.view}},
                             &st, sizeof(st), x, y);
                    Barrier(cmd);
                };
                pass(u32(hw + 13) / 14, u32(hh + 13) / 14);
                st.flags |= 16u;
                pass(u32(hw + 15) / 16, u32(hh + 15) / 16);
            }
            const u32 shown = view >= Sides && view <= Layer ? u32(view) : 0u;
            const bool spill = (rules & BothU) && (rules & OneSpill);
            const ResolvePush rp{W, H, iw, ih, t, 1.0f, 1.0f, ratio, 40.0f, 0.0f, 0.0f, 0.0f,
                                 1u | (repeat ? 2u : 0u) | (rules & Soft ? 8u : 0u) | shown << 8 | 0x10000u |
                                     (statics_on ? 0x20000u : 0u) | (rules & BothFar ? 0x40000u : 0u) |
                                     0x100000u | (rules & BothU ? 0x400000u : 0u) | (spill ? 0x1800000u : 0u) | (figures ? 0x2000000u : 0u)};
            const vk::Buffer words{stats.buffer}; // (bound, never read: the cut decision, the interface's flow)
            if (layers) {
                const ResolveLayersPush push{rp, shape, parts};
                Dispatch(cmd, resolve_layers,
                         {{Kind::Linear, before}, {Kind::Linear, after}, {Kind::Storage, *pick.view},
                          {Kind::Storage, *a.z.view}, {Kind::Storage, *c.z.view}, {Kind::Linear, *a.e.view},
                          {Kind::Linear, *c.e.view}, {Kind::Sampled, LayerView(swapped, 0)}, {Kind::Storage, *gen.view},
                          {Kind::Buffer, {}, words}, {Kind::Linear, *sw.view}, {Kind::Linear, LayerView(swapped, 1)},
                          {Kind::Buffer, {}, words}, {Kind::Linear, LayerView(swapped, 2)}, {Kind::Storage, *a.dz.view},
                          {Kind::Storage, *c.dz.view}, {Kind::Sampled, half_way}, {Kind::Storage, *a.df.view}, {Kind::Storage, *c.df.view}},
                         &push, sizeof(push), u32(W + 15) / 16, u32(H + 15) / 16);
            } else {
            Dispatch(cmd, resolve,
                     {{Kind::Linear, before}, {Kind::Linear, after}, {Kind::Storage, *pick.view},
                      {Kind::Storage, *a.z.view}, {Kind::Storage, *c.z.view}, {Kind::Linear, *a.e.view},
                      {Kind::Linear, *c.e.view}, {Kind::Storage, *layer.view}, {Kind::Storage, *gen.view},
                      {Kind::Buffer, {}, words}, {Kind::Linear, *sw.view}, {Kind::Storage, *unused.view},
                      {Kind::Buffer, {}, words}, {Kind::Storage, *unused.view}, {Kind::Storage, *a.dz.view},
                      {Kind::Storage, *c.dz.view}, {Kind::Storage, *a.df.view}, {Kind::Storage, *c.df.view}},
                     &rp, sizeof(rp), u32(W + 15) / 16, u32(H + 15) / 16);
            }
            Barrier(cmd);
            if (look) {
                const LayersPush push{W, H, 1, shape, parts, 0, u32(view)};
                DispatchCheck(cmd, real_view, with, *c.bare.view, push, swapped, world, u32(W + 15) / 16, u32(H + 15) / 16);
                Barrier(cmd);
            }
            Mark(cmd, mark, 6);
            // Into the presentation frame: it has no storage use, so a copy.
            const vk::ImageMemoryBarrier2 take{
                .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
                .srcAccessMask = vk::AccessFlagBits2::eMemoryWrite,
                .dstStageMask = vk::PipelineStageFlagBits2::eTransfer,
                .dstAccessMask = vk::AccessFlagBits2::eTransferWrite,
                .oldLayout = vk::ImageLayout::eUndefined,
                .newLayout = vk::ImageLayout::eGeneral,
                .image = to,
                .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1}};
            cmd.pipelineBarrier2({.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &take});
            const vk::ImageSubresourceLayers whole{vk::ImageAspectFlagBits::eColor, 0, 0, 1};
            const vk::ImageCopy region{
                .srcSubresource = whole, .dstSubresource = whole, .extent = {out_width, out_height, 1}};
            cmd.copyImage(vk::Image(gen.image), vk::ImageLayout::eGeneral, to, vk::ImageLayout::eGeneral, region);
            if (view == OnlyGenerated || look) {
                cmd.copyImage(vk::Image(gen.image), vk::ImageLayout::eGeneral, real, vk::ImageLayout::eGeneral,
                              region);
            }
            Barrier(cmd);
            Mark(cmd, mark, 7);
        });
    }

    void TakeCurve(float measured) {
        // The first measure, or the player changed the brightness; else one curve holds.
        if (measured > 0.1f && measured < 2.0f && std::abs(measured - curve) > 0.004f) {
            std::printf("Native FG: display curve %.4f (was %.4f, off by %.2f of 255)\n", double(measured), double(curve),
                        curve_off);
            curve = measured;
            doubts = 0;
        }
    }

    /// layers.comp's numbers.
    void ReadLayerStats(const u32* st, u64 of) {
        if (!st[0]) return;
        const double all = st[0], off1 = st[2] / all, off4 = st[3] / all;
        ++checked;
        off0_sum += st[1] / all;
        off1_sum += off1;
        off1_max = std::max(off1_max, off1);
        off4_max = std::max(off4_max, off4);
        worst = std::max(worst, st[4]);
        cover_sum += st[5] / all;
        cover_max = std::max(cover_max, st[5] / all);
        ++cover_count;
        if (of > changed) doubts = Leak(doubts, off4 > LayerDoubt);
        if (st[9] > 200 && st[7] > 0) {
            curve_off = double(st[8]) / 4.0 / st[9];
            TakeCurve(float(double(st[6]) / double(st[7])));
        }
    }

    /// Compose's numbers of a frame the GPU has finished: the interface's share and the display curve.
    void ReadStats() {
        const u32 slice = stat_next; // the oldest: written over next
        if (!stat_tick[slice]) return;
        scheduler.Wait(stat_tick[slice]); // (eight frames old: done)
        vmaInvalidateAllocation(instance.GetAllocator(), stats.allocation, slice * StatWords * sizeof(u32),
                                StatWords * sizeof(u32));
        const u32* st = stats.words + slice * StatWords;
        if (stat_has[slice] & 2) ReadLayerStats(st + LayerStats, stat_frame[slice]);
        if (!(stat_has[slice] & 1)) {
            stat_tick[slice] = 0;
            return;
        }
        cover = double(st[0]) / double(out_width) / double(out_height);
        cover_sum += cover;
        cover_max = std::max(cover_max, cover);
        ++cover_count;
        if (st[5] > 200 && st[3] > 0) {
            const float measured = float(double(st[2]) / double(st[3]));
            curve_off = double(st[4]) / 4.0 / st[5];
            TakeCurve(measured);
        }
        stat_tick[slice] = 0;
    }

    void Tell(Clock::time_point now) {
        if (now - told < std::chrono::seconds(5)) return;
        const double seconds = std::chrono::duration<double>(now - told).count();
        if (std::exchange(told, now) != Clock::time_point{}) {
            u32 all = 0;
            for (const u32 n : counts) all += n;
            std::printf("Native FG: %.1f s: %u real frames, %u generated", seconds, all, counts[Made]);
            for (u32 i = 1; i < WhyCount; ++i) {
                if (counts[i]) std::printf(", %u %s", counts[i], WhyName[i]);
            }
            if (cover_count) {
                std::printf("; interface %.1f %% of the picture (most %.1f), curve %.3f off by %.2f",
                            100.0 * cover_sum / cover_count, 100.0 * cover_max, double(curve), curve_off);
            }
            if (words) std::printf("; %u words drawn with vectors", words);
            if (grids) std::printf("; %u tints known by their number", grids);
            std::printf("\n");
            if (laid_frames || rests) {
                std::printf("Native FG layers (%d): %u frames, %.1f draws and %.1f tints each", level, laid_frames,
                            laid_frames ? double(laid_fills) / laid_frames : 0.0,
                            laid_frames ? double(laid_tints) / laid_frames : 0.0);
                if (checked) {
                    std::printf("; %u compared: off %.3f %%, by more than 1 of 255 %.4f %% (most %.4f), more than 4 at most "
                                "%.4f %%; the largest %u at %u,%u",
                                checked, 100.0 * off0_sum / checked, 100.0 * off1_sum / checked, 100.0 * off1_max,
                                100.0 * off4_max, worst >> 22, worst >> 11 & 2047, worst & 2047);
                }
                if (laid_empty) std::printf("; %u without interface", laid_empty);
                if (laid_unknown || laid_late) std::printf("; %u with an unknown draw, %u with a late one", laid_unknown, laid_late);
                std::printf(rests ? "; %u times set aside\n" : "\n", rests);
            }
            if (times) {
                const auto ms = [&](u32 m) { return time_count[m] ? time_sum[m] / time_count[m] : 0.0; };
                std::printf("Native FG GPU ms: scene %.2f, picture %.2f, interface %.2f, generate %.2f, copy "
                            "%.2f, layer begun %.2f, compared %.2f, sum %.2f\n",
                            ms(1), ms(3), ms(5), ms(6), ms(7), ms(9), ms(13),
                            ms(1) + ms(3) + ms(5) + ms(6) + ms(7) + ms(9) + ms(13));
            }
            std::fflush(stdout);
        }
        counts = {};
        time_sum = {};
        time_count = {};
        cover_sum = cover_max = 0.0;
        cover_count = 0;
        words = grids = 0;
        laid_frames = laid_fills = laid_tints = laid_empty = laid_late = laid_unknown = rests = checked = worst = 0;
        off0_sum = off1_sum = off1_max = off4_max = 0.0;
    }
};

bool NativeFg::Wanted() noexcept {
    static const int started = EnvInt("BB_NATIVE_FG", 0);
    return Choice(BbLive::native_fg, started) > 0;
}

bool NativeFg::Figures() noexcept {
    static const int started = EnvInt("BB_NATIVE_FG_FIGURE", 0);
    return Wanted() && Choice(BbLive::native_fg_figure, started) > 0;
}

u32 NativeFg::FramesCap() noexcept {
    static const int cap = std::clamp(EnvInt("BB_NATIVE_FG_FRAMES", 3), 0, 8);
    return u32(cap);
}

int NativeFg::Drain() noexcept {
    static const int started = EnvInt("BB_NATIVE_FG_DRAIN", -1);
    const int live = BbLive::native_fg_drain.load(std::memory_order_relaxed);
    const int chosen = live == -1 ? started : live;
    return chosen == -1 ? (BbInput::On() ? 2 : 0) : chosen;
}

/// The view that ran for a frame is chosen once for all of its steps: Generate reads it, then the presenter.
bool NativeFg::WritesReal() noexcept {
    return view_now.load(std::memory_order_relaxed) == OnlyGenerated;
}

void NativeFg::Publish(bool feed, bool generate) noexcept {
    feeding.store(feed, std::memory_order_relaxed);
    generating.store(generate, std::memory_order_relaxed);
}

NativeFg::NativeFg(const Instance& instance, Scheduler& scheduler, VideoCore::TextureCache& texture_cache,
                   Runtime& runtime, SceneTargets& scene_targets)
    : impl{std::make_unique<Impl>(instance, scheduler, texture_cache, runtime, scene_targets)} {}

NativeFg::~NativeFg() = default;

void NativeFg::OnScene(const SceneInputs& in) {
    if (Wanted() && feeding.load(std::memory_order_relaxed)) impl->OnScene(in);
}

void NativeFg::NoteGrid() noexcept {
    ++impl->grids;
}

void NativeFg::NoteWord() noexcept {
    ++impl->words;
}

bool NativeFg::WantsBox() const noexcept {
    return !impl->finished && (impl->Now().pre_of != impl->frame || (impl->log_order && impl->order_told < 3));
}

void NativeFg::OnDraw(const Scene::Draw& draw, VideoCore::ImageId color, bool after_scene, bool interface,
                      const BbUi2D::Box& box, LayerDraw layer, bool swapped) {
    if (Wanted() && feeding.load(std::memory_order_relaxed)) impl->OnDraw(draw, color, after_scene, interface, box, layer, swapped);
}

void NativeFg::NotePicture(VideoCore::ImageId id, bool swapped) noexcept {
    impl->noted = id;
    impl->noted_swapped = swapped;
}

void NativeFg::SetWorld(const WorldLayer::ForGenerator& world) noexcept {
    impl->world_now = world;
}

bool NativeFg::TakesLayers() noexcept {
    return LayerLevel() != LayersOff;
}

void NativeFg::NoteWrite(u64 address) {
    if (Wanted()) impl->NoteWrite(address);
}

bool NativeFg::LayersLive() noexcept {
    return layers_live.load(std::memory_order_relaxed) && Wanted();
}

void NativeFg::AttachLayer(RenderState& state) {
    // (Drawn while there is no scene, or none that is fed: the layer is emptied before the next one's interface.)
    constexpr u32 slot = Shader::InterfaceLayer::Output;
    auto& attachment = state.color_attachments[slot];
    attachment = {};
    attachment.image_view = *impl->over.view;
    attachment.image_layout = vk::ImageLayout::eGeneral;
    state.num_color_attachments = std::max<u16>(state.num_color_attachments, slot + 1);
    state.width = std::min<u16>(state.width, GameWidth);
    state.height = std::min<u16>(state.height, GameHeight);
}

bool NativeFg::TakeTint() noexcept {
    return std::exchange(impl->lay.tint_now, false);
}

RenderState NativeFg::TintTarget(bool white) const {
    RenderState state{};
    auto& attachment = state.color_attachments[0];
    attachment.image_view = *impl->tint[white].view;
    attachment.image_layout = vk::ImageLayout::eGeneral;
    attachment.clear_value.fill(white ? 0x3f800000u : 0u);
    attachment.is_clear = impl->lay.tints == 1;
    state.width = TintWidth;
    state.height = TintHeight;
    state.num_layers = 1;
    state.num_color_attachments = 1;
    return state;
}

bool NativeFg::TakeUnknown() noexcept {
    if (!std::exchange(impl->lay.tell, false)) return false;
    ++impl->unknown_told;
    return true;
}

bool NativeFg::Generate(vk::Image real, vk::ImageView real_view, vk::Format format, u32 width, u32 height,
                        vk::Image to, bool& recorded) {
    return impl->Generate(real, real_view, format, width, height, to, recorded);
}

} // namespace Vulkan

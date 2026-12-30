// SPDX-License-Identifier: GPL-2.0-or-later

#include "bbport_live.h"
#include "video_core/renderer_vulkan/vk_hidden_cull.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <xxhash.h>

#include "bbport_cpu.h"
#include "common/thread.h"

#include "bbport_title.h"
#include "video_core/buffer_cache/buffer.h"
#include "video_core/host_shaders/hidden_reduce_comp.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_runtime.h"
#include "video_core/renderer_vulkan/vk_scene_resolution.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/renderer_vulkan/vk_semaphore.h"
#include "video_core/renderer_vulkan/vk_shader_util.h"
#include "video_core/texture_cache/texture_cache.h"

namespace Vulkan {

namespace {
constexpr float BoxGrow = 0.02f;
constexpr u32 OldestPicture = 3;          ///< frames (the fourth slot is being written)
constexpr double RunsBudget = 500.0;      ///< us a frame on the drawing thread for the run tests
constexpr u64 SlotBytes = u64(480) * 270 * 8;

/// Since `from` (BbCpu::Cycles(): the clock call costs more than what is timed here).
double Micros(u64 from) {
    static const double per_cycle = 1000.0 / double(BbCpu::MicrosToCycles(1000));
    return double(BbCpu::Cycles() - from) * per_cycle;
}

float EnvFloat(const char* name, float fallback) {
    const char* value = std::getenv(name);
    return value && *value ? std::strtof(value, nullptr) : fallback;
}
} // namespace

bool HiddenCull::On() {
    const int live = BbLive::hidden_cull.load(std::memory_order_relaxed);
    return live < 0 ? Enabled() : live == 1 && !title_is_bloodborne();
}

bool HiddenCull::Possible() {
    const char* live = std::getenv("BB_GRAPHICS_STATE_FILE");
    return Enabled() || (live && *live && !title_is_bloodborne());
}

bool HiddenCull::Enabled() {
    static const bool on = [] {
        const char* env = std::getenv("BB_HIDDEN_CULL");
        return env && env[0] == '1' && !title_is_bloodborne();
    }();
    return on;
}

HiddenCull::HiddenCull(const Instance& instance_, Scheduler& scheduler_, Runtime& runtime_,
                       VideoCore::TextureCache& texture_cache_, SceneTargets& scene_targets_)
    : instance{instance_}, scheduler{scheduler_}, runtime{runtime_}, texture_cache{texture_cache_},
      scene_targets{scene_targets_}, moving{EnvFloat("BB_HIDDEN_CULL_MOVE", 15.0f)},
      layer{EnvFloat("BB_HIDDEN_CULL_LAYER", 0.0f)}, jump{EnvFloat("BB_HIDDEN_CULL_JUMP", 100.0f)},
      recheck{u32(std::max(1.0f, EnvFloat("BB_HIDDEN_CULL_RECHECK", 64.0f)))} {
    buffer = std::make_unique<VideoCore::Buffer>(instance, 0, SlotBytes * Slots,
                                                 VideoCore::MemoryType::HostCached,
                                                 "Hidden cull depth pictures");
    CreatePipeline();
    std::printf("HiddenCull: on; things move up to %g a frame, one layer asked when the eye moves: %g (0: not), "
                "a jump is over %g a frame, unchanged boxes looked up again every %u frames\n",
                moving, layer, jump, recheck);
    cache.reserve(4096);
    worker = std::jthread([this](std::stop_token stop) { Work(stop); });
}

HiddenCull::~HiddenCull() {
    worker.request_stop();
    wake.notify_all();
}

void HiddenCull::Work(std::stop_token stop) {
    Common::SetCurrentThreadName("bb:hidden");
    std::vector<float> read;
    for (;;) {
        u32 at;
        {
            std::unique_lock lock{mutex};
            if (!wake.wait(lock, stop, [this] { return !queue.empty(); })) {
                return;
            }
            at = queue.front();
            queue.erase(queue.begin());
        }
        Slot& slot = slots[at];
        // The chip's part: waited for here, never by the drawing thread.
        bool done = false;
        while (!stop.stop_requested() && !(done = scheduler.GetWorkSemaphore()->WaitFor(slot.tick, 50'000'000))) {
        }
        if (!done) {
            return;
        }
        const auto start = std::chrono::steady_clock::now();
        const u64 bytes = u64((slot.view.width + 7) / 8) * ((slot.view.height + 7) / 8) * 8;
        buffer->Invalidate(SlotBytes * at, bytes);
        read.resize(bytes / 4);
        std::memcpy(read.data(), buffer->mapped_data.data() + SlotBytes * at, bytes);
        slot.pyramid.Build(read.data(), slot.view, slot.lens);
        build_us.fetch_add(u64(std::chrono::duration<double, std::micro>(
                               std::chrono::steady_clock::now() - start).count()),
                           std::memory_order_relaxed);
        built_count.fetch_add(1, std::memory_order_relaxed);
        slot.built.store(slot.serial, std::memory_order_release);
        newest.store(slot.serial, std::memory_order_release);
        slot.busy.store(false, std::memory_order_release);
    }
}

void HiddenCull::CreatePipeline() {
    const auto device = instance.GetDevice();
    const std::array<vk::DescriptorSetLayoutBinding, 2> bindings{{
        {.binding = 0, .descriptorType = vk::DescriptorType::eSampledImage, .descriptorCount = 1,
         .stageFlags = vk::ShaderStageFlagBits::eCompute},
        {.binding = 1, .descriptorType = vk::DescriptorType::eStorageBuffer, .descriptorCount = 1,
         .stageFlags = vk::ShaderStageFlagBits::eCompute},
    }};
    set_layout = Check<"create hidden cull set layout">(device.createDescriptorSetLayoutUnique({
        .flags = vk::DescriptorSetLayoutCreateFlagBits::ePushDescriptorKHR,
        .bindingCount = 2,
        .pBindings = bindings.data(),
    }));
    const vk::PushConstantRange range{.stageFlags = vk::ShaderStageFlagBits::eCompute, .size = 8};
    pipeline_layout = Check<"create hidden cull layout">(device.createPipelineLayoutUnique({
        .setLayoutCount = 1,
        .pSetLayouts = &*set_layout,
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &range,
    }));
    const auto module = CompileSPV(HIDDEN_REDUCE_COMP, device);
    pipeline = CreateComputePipeline(device, module, *pipeline_layout);
    device.destroyShaderModule(module);
}

void HiddenCull::GBufferDone() {
    if (!pending) {
        return;
    }
    pending = false;
    if (!confirmed || view.width < 64 || (view.width + 7) / 8 * ((view.height + 7) / 8) > MostBlocks) {
        return;
    }
    const u32 at = frame % Slots;
    Slot& slot = slots[at];
    // Again in the same submission writes over the earlier one; otherwise the slot has to be idle.
    const bool again = slot.frame == frame && slot.tick == scheduler.CurrentTick() && slot.serial != 0;
    if (!again && (slot.busy.load(std::memory_order_acquire) || (slot.serial && !scheduler.IsFree(slot.tick)))) {
        return;
    }
    auto& image = texture_cache.GetImage(depth);
    if (image.image_uid != target) {
        return;
    }
    vk::ImageView sample;
    vk::ImageLayout layout = vk::ImageLayout::eGeneral;
    scheduler.EndRendering();
    if (scene_targets.Reduced()) {
        if (!scene_targets.EligibleScene(image)) {
            return;
        }
        VideoCore::ImageViewInfo info;
        info.format = image.info.pixel_format;
        sample = scene_targets.Read(depth, info).view;
    } else {
        runtime.Transit(&image, layout, vk::PipelineStageFlagBits2::eComputeShader,
                        vk::AccessFlagBits2::eShaderRead);
        runtime.FlushBarriers();
        if (viewed != image.image_uid) {
            if (depth_view) {
                scheduler.DeferOperation([old = std::move(depth_view)]() mutable { old.reset(); });
            }
            depth_view = Check<"create hidden cull depth view">(instance.GetDevice().createImageViewUnique(
                {.image = image.GetImage(),
                 .viewType = vk::ImageViewType::e2D,
                 .format = image.backing->image.image_ci.format,
                 .subresourceRange = {vk::ImageAspectFlagBits::eDepth, 0, 1, 0, 1}}));
            viewed = image.image_uid;
        }
        sample = *depth_view;
    }
    if (!again) {
        slot.camera = camera;
        slot.view = view;
        slot.lens = lens;
        slot.target = target;
        slot.tick = scheduler.CurrentTick();
        slot.frame = frame;
        slot.serial = ++serial;
        slot.busy.store(true, std::memory_order_release);
    }
    const std::array<u32, 2> size{view.width, view.height};
    scheduler.Record([pipeline = *pipeline, layout_of = *pipeline_layout, sample, layout,
                      out = buffer->Handle(), offset = SlotBytes * at, size](vk::CommandBuffer cmdbuf) {
        const vk::MemoryBarrier2 before{
            .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .srcAccessMask = vk::AccessFlagBits2::eMemoryWrite,
            .dstStageMask = vk::PipelineStageFlagBits2::eComputeShader,
            .dstAccessMask = vk::AccessFlagBits2::eShaderRead | vk::AccessFlagBits2::eShaderWrite,
        };
        cmdbuf.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &before});
        cmdbuf.bindPipeline(vk::PipelineBindPoint::eCompute, pipeline);
        const vk::DescriptorImageInfo image_info{{}, sample, layout};
        const vk::DescriptorBufferInfo buffer_info{out, offset, SlotBytes};
        const std::array<vk::WriteDescriptorSet, 2> writes{{
            {.dstBinding = 0, .descriptorCount = 1, .descriptorType = vk::DescriptorType::eSampledImage,
             .pImageInfo = &image_info},
            {.dstBinding = 1, .descriptorCount = 1, .descriptorType = vk::DescriptorType::eStorageBuffer,
             .pBufferInfo = &buffer_info},
        }};
        cmdbuf.pushDescriptorSetKHR(vk::PipelineBindPoint::eCompute, layout_of, 0, writes);
        cmdbuf.pushConstants(layout_of, vk::ShaderStageFlagBits::eCompute, 0, 8, size.data());
        cmdbuf.dispatch((size[0] + 63) / 64, (size[1] + 63) / 64, 1);
        const vk::MemoryBarrier2 after{
            .srcStageMask = vk::PipelineStageFlagBits2::eComputeShader,
            .srcAccessMask = vk::AccessFlagBits2::eShaderWrite,
            .dstStageMask = vk::PipelineStageFlagBits2::eHost | vk::PipelineStageFlagBits2::eAllCommands,
            .dstAccessMask = vk::AccessFlagBits2::eHostRead | vk::AccessFlagBits2::eMemoryRead |
                             vk::AccessFlagBits2::eMemoryWrite,
        };
        cmdbuf.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &after});
    });
    if (!again) {
        {
            std::scoped_lock lock{mutex};
            queue.push_back(at);
        }
        wake.notify_one();
    }
}

void HiddenCull::TakePicture() {
    // The newest built picture; nothing is waited for.
    const u64 built = newest.load(std::memory_order_acquire);
    if (built == looked_at) {
        return;
    }
    looked_at = built;
    Slot* best = nullptr;
    for (Slot& slot : slots) {
        if (slot.serial && slot.frame != frame && frame - slot.frame <= OldestPicture && slot.target == target &&
            slot.built.load(std::memory_order_acquire) == slot.serial && (!best || slot.frame > best->frame)) {
            best = &slot;
        }
    }
    if (!best || best == picture || !best->view.Same(view)) {
        return;
    }
    const u32 age = frame - best->frame;
    double d = 0;
    for (int k = 0; k < 3; ++k) {
        d += (lens.eye[k] - best->lens.eye[k]) * (lens.eye[k] - best->lens.eye[k]);
    }
    d = std::sqrt(d);
    if (d > double(jump) * age || std::fabs(lens.focal - best->lens.focal) > 0.02 * best->lens.focal) {
        ++counters.jumped;
        picture = nullptr;
        return;
    }
    counters.newer += picture != nullptr;
    picture = best;
    since.eye = d < 0.5 ? 0.0f : float(d);
    since.moving = moving * float(age);
    since.layer = layer;
    since.still = since.eye == 0.0f;
    for (int r = 0; r < 4; ++r) {
        for (int k = 0; k < 4; ++k) {
            since.still &= std::fabs(camera[r][k] - best->camera[r][k]) <= 1e-4 * (1.0 + std::fabs(camera[r][k]));
        }
    }
    ++counters.pictures;
    counters.age += age;
    counters.moved += d;
}

void HiddenCull::NewFrame(u32 now) {
    // A picture not taken by now is not: this frame's draws have begun to write the depth again.
    pending = false;
    counters.no_picture += frame != ~0u && confirmed && !picture;
    frame = now;
    confirmed = false;
    guesses.clear();
    picture = nullptr;
    looked_at = 0;
    runs_valid = false;
    ++counters.frames;
    // What moves leaves an entry behind at every place it was: gone soon, so the table stays small.
    if (frame % 32 == 0) {
        for (auto it = cache.begin(); it != cache.end();) {
            it = frame - it->second.seen > 16 ? cache.erase(it) : std::next(it);
        }
    }
    Report();
}

void HiddenCull::Report() {
    static auto last = std::chrono::steady_clock::now();
    const auto time = std::chrono::steady_clock::now();
    if (time - last < std::chrono::seconds(5)) {
        return;
    }
    last = time;
    const double f = double(counters.frames), p = double(std::max<u64>(counters.pictures, 1));
    const u64 built = built_count.exchange(0), spent = build_us.exchange(0);
    std::printf("HiddenCull, a frame: %.0f draws tested, %.0f left out (%.2f M indices, %.2f M more in runs); "
                "kept: past the picture %.0f, too near %.0f, margin %.0f, layer %.0f, shown %.0f; picture %.2f "
                "old (newer mid-frame %.2f), eye moved %.1f since, widest margin %.0f px; drawing thread %.0f us "
                "(constants %.0f, the rest of the draw's setup %.0f, test %.0f of which boxes %.0f and judging %.0f; "
                "%.1f boxes looked up); pyramid %.0f us on its thread; not tested: unproven program %.0f, no box "
                "%.0f, state %.0f, other view %.0f, no camera yet %.0f; frames without a picture %.2f, after a "
                "jump %.2f\n",
                counters.tested / f, counters.left / f, counters.left_indices / f / 1e6,
                counters.run_indices / f / 1e6, counters.why[u32(BbHidden::Why::Outside)] / f,
                counters.why[u32(BbHidden::Why::TooNear)] / f, counters.why[u32(BbHidden::Why::Margin)] / f,
                counters.why[u32(BbHidden::Why::Layer)] / f, counters.why[u32(BbHidden::Why::Shown)] / f,
                counters.age / p, counters.newer / f, counters.moved / p, counters.widest, counters.all_us / f,
                counters.constants_us / f,
                (counters.all_us - counters.constants_us - counters.test_us) / f, counters.test_us / f,
                counters.box_us / f, counters.judge_us / f, counters.looked / f, built ? double(spent) / built : 0.0, counters.unproven / f,
                counters.no_box / f, counters.state / f, counters.other_camera / f, counters.no_camera / f,
                counters.no_picture / f, counters.jumped / f);
    std::fflush(stdout);
    counters = {};
}

HiddenCull::Verdict HiddenCull::Test(const Draw& draw, u32 now) {
    struct Timed {
        double& into;
        u64 from = BbCpu::Cycles();
        ~Timed() {
            into += Micros(from);
        }
    } timed{counters.test_us};
    if (now != frame) {
        NewFrame(now);
    }
    runs_valid = false;
    if (!draw.world) {
        ++counters.state;
        return Verdict::Draw;
    }
    const u64 names[3] = {draw.indices, draw.vertices, u64(draw.count) ^ (draw.target << 32)};
    const u64 copy = XXH3_64bits_withSeed(draw.world, 16 * sizeof(float), XXH3_64bits(names, sizeof(names)));
    // The frame's camera: two draws of different meshes that agree on it.
    if (!confirmed && draw.proven && draw.testable) {
        BbHidden::Double world;
        if (BbHidden::World(draw.world, world)) {
            for (const Guess& guess : guesses) {
                if (guess.indices != draw.indices && guess.target == draw.target && guess.view.Same(draw.view) &&
                    BbHidden::Matches(guess.camera, world, draw.matrix) &&
                    BbHidden::Invert(guess.camera, inverse) && BbHidden::LensOf(guess.camera, guess.view, lens)) {
                    confirmed = true;
                    camera = guess.camera;
                    target = guess.target;
                    view = guess.view;
                    depth = draw.depth;
                    break;
                }
            }
            BbHidden::Double mine;
            if (!confirmed && guesses.size() < 8 && BbHidden::Camera(draw.matrix, world, mine) &&
                BbHidden::PlainCamera(mine)) {
                guesses.push_back({mine, draw.indices, draw.target, draw.view});
            }
        }
    }
    if (confirmed && draw.target == target) {
        pending = true;
        TakePicture(); // a newer one may be built while the frame's draws go by
    }
    const auto leave = [&] {
        ++counters.left;
        counters.left_indices += draw.count;
        return Verdict::Leave;
    };
    // All passes of one copy of a mesh alike, the outline hull (no proof of its own, or pushed out)
    // with its body. A hull with a box of its own follows its body only into being drawn: it
    // reaches farther than the body and may show where that does not.
    // Both entries are made first: an insert moves the others.
    const u64 own = draw.pushed ? copy ^ 0x5ca1ab1e5ca1ab1eull : copy;
    cache.try_emplace(copy);
    cache.try_emplace(own);
    Cached& body = cache.find(copy).value();
    body.seen = frame;
    if (body.decided == frame) {
        const bool follows = !draw.proven ? draw.hull
                             : draw.pushed ? body.verdict == Verdict::Draw
                                           : std::memcmp(&body.matrix, &draw.matrix, sizeof(draw.matrix)) == 0;
        if (follows) {
            return draw.testable && body.verdict == Verdict::Leave ? leave() : Verdict::Draw;
        }
    }
    if (!draw.proven) {
        ++counters.unproven;
        return Verdict::Draw;
    }
    if (!confirmed) {
        ++counters.no_camera;
        return Verdict::Draw;
    }
    if (draw.target != target || !draw.view.Same(view)) {
        ++counters.other_camera;
        return Verdict::Draw;
    }
    if (!draw.testable) {
        ++counters.state;
        return Verdict::Draw;
    }
    Cached& mesh = cache.find(own).value();
    mesh.seen = frame;
    // Where it stands, worked out once: a still mesh's matrix is the camera times this every frame.
    if (!mesh.has_stands || !BbHidden::Matches(camera, mesh.stands, draw.matrix)) {
        BbHidden::Double world;
        mesh.has_stands = BbHidden::World(draw.world, world) &&
                          BbHidden::Stands(inverse, world, draw.matrix, mesh.stands);
        if (!mesh.has_stands) {
            ++counters.other_camera;
            return Verdict::Draw;
        }
    }
    // Its box: looked up (under the mesh cache's lock) when new or written near, and now and then for what
    // the chip writes, which raises no write fault; a mesh without one is asked again sooner.
    const bool due = mesh.has_box ? (mesh.stale && mesh.stale->load(std::memory_order_acquire)) ||
                                        frame - mesh.boxed_frame >= recheck
                                  : mesh.boxed_frame == 0 || frame - mesh.boxed_frame >= 16;
    if (due) {
        const u64 before = BbCpu::Cycles();
        const auto box = draw.box(draw.context, &mesh.stale);
        counters.box_us += Micros(before);
        ++counters.looked;
        mesh.has_box = box.has_value();
        if (box) {
            mesh.box = *box;
        }
        // Spread over the frames.
        mesh.boxed_frame = frame - u32(copy % 16);
    }
    if (!mesh.has_box) {
        ++counters.no_box;
        return Verdict::Draw;
    }
    if (!picture) {
        return Verdict::Draw;
    }
    ++counters.tested;
    float margin = 0;
    const BbHidden::Double matrix = BbHidden::Multiply(picture->camera, mesh.stands);
    const u64 judged = BbCpu::Cycles();
    const BbHidden::Why why = BbHidden::JudgeInView(picture->pyramid, picture->view, picture->lens, matrix,
                                                    draw.matrix, mesh.box.low, mesh.box.high, BoxGrow, since,
                                                    &margin);
    counters.judge_us += Micros(judged);
    ++counters.why[u32(why)];
    body.decided = frame;
    body.matrix = draw.matrix;
    body.verdict = why == BbHidden::Why::Hidden ? Verdict::Leave : Verdict::Draw;
    if (why == BbHidden::Why::Hidden) {
        counters.widest = std::max(counters.widest, double(margin));
        return leave();
    }
    runs_matrix = matrix;
    runs_valid = true;
    return Verdict::Draw;
}

bool HiddenCull::TestsRuns() const {
    // bbport BB_HIDDEN_CULL_RUNS=1 (off): on the Thor the runs added nothing (gaps under 1024 triangles are
    // drawn anyway) and made the cluster lists be worked out again for every large draw.
    static const bool on = [] {
        const char* env = std::getenv("BB_HIDDEN_CULL_RUNS");
        return env && env[0] == '1';
    }();
    return on && runs_valid;
}

void HiddenCull::Runs(const BbCluster::Runs& runs, std::vector<uint8_t>& visible) {
    if (!runs_valid || !picture || counters.all_us > RunsBudget * double(counters.frames + 1)) {
        return;
    }
    const u64 start = BbCpu::Cycles();
    for (u32 run = 0; run < runs.count; ++run) {
        if (!visible[run]) {
            continue;
        }
        const std::array<float, 3> low{runs.cx[run] - runs.ex[run], runs.cy[run] - runs.ey[run],
                                       runs.cz[run] - runs.ez[run]};
        const std::array<float, 3> high{runs.cx[run] + runs.ex[run], runs.cy[run] + runs.ey[run],
                                        runs.cz[run] + runs.ez[run]};
        if (BbHidden::Judge(picture->pyramid, picture->view, picture->lens, runs_matrix, low, high, 0.0f,
                            since) == BbHidden::Why::Hidden) {
            visible[run] = 0;
        }
    }
    counters.all_us += Micros(start);
}

} // namespace Vulkan

// SPDX-FileCopyrightText: Copyright 2024-2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <dlfcn.h>
#include <map>
#include <mutex>
#include <set>
#include <unordered_set>
#include <xxhash.h>
#include "bbport_smaa_size.h"
#include "bbport_output.h"
#include "bbport_live.h"
#include "video_core/bb_odd.h"
#include "video_core/buffer_cache/bb_write_log.h"
#include "video_core/buffer_cache/vram_pressure.h"
#include "video_core/renderer_vulkan/bb_effects.h"
#include "video_core/renderer_vulkan/bb_skip_ps.h"
#include "video_core/renderer_vulkan/fill_shader.h"
#include "video_core/renderer_vulkan/ui_composition.h"
#include "bbport_title.h"
#include "bbport_timeline.h"
#include "bbport_sections.h"
#include "game_profile.h"
#include "bbport_ce_stats.h"
#include "bbport_toggles.h"
#include "bbport_fault.h"
#include "bbport_write_log.h"
#include "bbport_free_check.h"
#include "bbport_guest_memory.h"
#include "bbport_uma.h"
#include "video_core/renderer_vulkan/vk_frame_capture.h"
#include "common/hash.h"
#include "common/debug.h"
#include "core/debug_state.h"
#include "core/emulator_settings.h"
#include "core/memory.h"
#include "shader_recompiler/runtime_info.h"
#include "video_core/amdgpu/liverpool.h"
#include "video_core/amdgpu/pm4_cmds.h"
#include "video_core/buffer_cache/buffer.h"
#include "video_core/buffer_cache/buffer_cache.h"
#include "video_core/buffer_cache/page_generation.h"
#include "video_core/renderer_vulkan/liverpool_to_vk.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include <vulkan/vulkan_format_traits.hpp>
#include "video_core/renderer_vulkan/vk_pass_load.h"
#include "video_core/renderer_vulkan/vk_pipe_stats.h"
#include "video_core/renderer_vulkan/vk_pipeline_cache.h"
#include "video_core/renderer_vulkan/vk_fill_color.h"
#include "video_core/renderer_vulkan/vk_hang_stress.h"
#include "video_core/renderer_vulkan/vk_occlusion_stats.h"
#include "video_core/renderer_vulkan/vk_pass_probe.h"
#include "video_core/renderer_vulkan/vk_rasterizer.h"
#include "video_core/renderer_vulkan/vk_soft_census.h"
#include "video_core/renderer_vulkan/vk_soft_half.h"
#include "video_core/renderer_vulkan/vk_hidden_cull.h"
#include "video_core/renderer_vulkan/vk_nan_scan.h"
#include "bbport_title.h"
#include "video_core/renderer_vulkan/upscale/metaphor_scene.h"
#include "video_core/renderer_vulkan/vk_shader_v2.h"
#include "video_core/renderer_vulkan/vk_geom_stats.h"
#include "video_core/renderer_vulkan/vk_gpu_profiler.h"
#include "video_core/renderer_vulkan/vk_mesh_lod.h"
#include "video_core/renderer_vulkan/vk_picture_check.h"
#include "video_core/renderer_vulkan/vk_vs_position.h"
#include "bbport_threads.h"
#include "video_core/renderer_vulkan/vk_runtime.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/renderer_vulkan/vk_shader_hle.h"
#include "video_core/renderer_vulkan/vk_copy_filter.h"
#include "video_core/renderer_vulkan/vk_gpu_labels.h"
#include "video_core/renderer_vulkan/vk_indirect_guard.h"
#include "video_core/renderer_vulkan/vk_occlusion.h"
#include "video_core/renderer_vulkan/vk_timestamps.h"
#include "video_core/texture_cache/bb_button_legend.h"
#include "video_core/texture_cache/image_view.h"
#include "video_core/texture_cache/texture_cache.h"

namespace Vulkan {

static Shader::PushData MakeUserData(const AmdGpu::Regs& regs) {
    // TODO(roamic): Add support for multiple viewports and geometry shaders when ViewportIndex
    // is encountered and implemented in the recompiler.
    Shader::PushData push_data{};
    push_data.xoffset = regs.viewport_control.xoffset_enable ? regs.viewports[0].xoffset : 0.f;
    push_data.xscale = regs.viewport_control.xscale_enable ? regs.viewports[0].xscale : 1.f;
    push_data.yoffset = regs.viewport_control.yoffset_enable ? regs.viewports[0].yoffset : 0.f;
    push_data.yscale = regs.viewport_control.yscale_enable ? regs.viewports[0].yscale : 1.f;
    return push_data;
}

Rasterizer::Rasterizer(const Instance& instance_, Scheduler& scheduler_, Runtime& runtime_,
                       AmdGpu::Liverpool* liverpool_)
    : instance{instance_}, scheduler{scheduler_}, runtime{runtime_}, page_manager{this},
      buffer_cache{instance, scheduler, runtime, liverpool_, texture_cache, page_manager},
      texture_cache{instance, scheduler, runtime, liverpool_, buffer_cache, page_manager},
      liverpool{liverpool_}, memory{Core::Memory::Instance()},
      pipeline_cache{instance, scheduler, liverpool, buffer_cache.GetSparsePageShift()},
      host_markers_enabled{EmulatorSettings.IsVkHostMarkersEnabled()},
      guest_markers_enabled{EmulatorSettings.IsVkGuestMarkersEnabled()} {
    // Before the rasterizer is bound: Liverpool enqueues buffers only once it sees it.
    draw_prep = std::make_unique<DrawPreparation>(pipeline_cache);
    scene_targets = std::make_unique<SceneTargets>(instance, scheduler, runtime, texture_cache);
    // Object motion first: it fixes the buffer addresses the motion shader variants embed.
    object_motion = std::make_unique<ObjectMotion>(instance, scheduler);
    if (MeshLod::On() && !title_is_bloodborne()) {
        mesh_lod = std::make_unique<MeshLod>(instance, page_manager, buffer_cache, *memory);
    }
    picture_check = std::make_unique<PictureCheck>(buffer_cache, texture_cache);
    camera_motion = std::make_unique<CameraMotion>(instance, scheduler, texture_cache, runtime);
    camera_motion->SetObjectMotion(object_motion.get());
    upscaler = std::make_unique<TemporalUpscaler>(instance, scheduler, texture_cache, runtime,
                                                  *camera_motion, *scene_targets);
    // Another title: upscaling by its own passes (upscale/title_scene.h); Bloodborne's path
    // above stays off for it.
    if (!title_is_bloodborne()) {
        title_upscaler = std::make_unique<TitleUpscaler>(
            instance, scheduler, texture_cache, runtime, *scene_targets,
            std::make_unique<Scene::MetaphorScene>());
        title_upscaler->SetObjectMotion(object_motion.get());
        native_fg = std::make_unique<NativeFg>(instance, scheduler, texture_cache, runtime, *scene_targets);
        title_upscaler->SetNativeFg(native_fg.get()); // PORT-PAD3
        world_layer = std::make_unique<WorldLayer>(instance, scheduler, texture_cache, runtime, *scene_targets, *title_upscaler);
    }
    scheduler.EnableTimeline();
    submit_pace = SubmitPace::Pace{SubmitPace::Settings::From(
        std::getenv("BB_SUBMIT_EVERY"), std::getenv("BB_SUBMIT_HUNGRY"), std::getenv("BB_SUBMIT_WORK"),
        !title_is_bloodborne())};
    soft_census = SoftCensus::Create(instance, scheduler, texture_cache);
    soft_half = SoftHalf::Create(instance, scheduler, texture_cache);
    if (HiddenCull::Possible()) {
        hidden_cull = std::make_unique<HiddenCull>(instance, scheduler, runtime, texture_cache, *scene_targets);
    }
    if (soft_half) {
        scheduler.SetRunEndHook([](void* half) { static_cast<SoftHalf*>(half)->Compose(); },
                                soft_half.get());
    }
    if (!EmulatorSettings.IsNullGPU()) {
        liverpool->BindRasterizer(this);
    }
    BbGuestMemory::Install(instance); // bbport: before the runtime maps direct memory
    memory->SetRasterizer(this);

    GpuProfiler::Init(instance, scheduler);
    if (DrawPipeWanted()) {
        constant_ring = std::make_unique<ConstantRing>(instance, scheduler);
        draw_pipe = std::make_unique<DrawPipe>(&RunDrawPacket, this);
        // bbport: stage B does not go idle with signals held back by a hoist window
        // (Scheduler::ReleaseHeldSignals): the guest may be waiting for them.
        draw_pipe->SetIdleHook([](void* scheduler) {
            static_cast<Scheduler*>(scheduler)->ReleaseHeldSignals();
        }, &scheduler);
    }
    // bbport: this thread joins the texture binding helper before it changes image state.
    runtime.SetImageAccessHook(&JoinBindHelper, this);
    // bbport: a program not whole in the CPU's view (a copy into place by the GPU): what the GPU
    // wrote there, read back on the GPU command thread (as Liverpool::SyncForCpuRead).
    pipeline_cache.program_memory_sync = [this](VAddr address, u64 size) {
        DrainDrawPipe();
        Finish();
        ReadMemory(address, size, true);
    };
    scheduler.SetSubmitCallback([this](Vulkan::SubmitInfo& info) {
        runtime.FlushBarriers();
        buffer_cache.SubmitPendingArenaBinds(info);
    });
    // After the buffer cache: its probes decide whether guest memory is used in place.
    ReportLabelPath();
    VideoCore::VramPressure::SetReclaim(&ReclaimMemory, this);
    if ((nan_scan = NanScan::Create(instance, scheduler))) {
        scheduler.SetPassEndHook(
            [](void* scan) { static_cast<NanScan*>(scan)->OnPassEnd(); }, nan_scan.get());
    }
}

Rasterizer::~Rasterizer() {
    scheduler.SetPassEndHook(nullptr, nullptr);
    scheduler.SetRunEndHook(nullptr, nullptr);
    VideoCore::VramPressure::SetReclaim(nullptr, nullptr);
}

bool Rasterizer::ReclaimMemory(void* rasterizer) {
    auto& self = *static_cast<Rasterizer*>(rasterizer);
    // Pending operations run on the thread that records (as PublishSignals): the draw recording
    // thread, or the GPU command thread while that one is idle.
    if (!(DrawPipe::OnStageB() || (self.OnStageA() && self.DrawPipeIdle()))) {
        return false;
    }
    return self.scheduler.ReclaimFinished();
}

bool Rasterizer::HonestLabels() {
    static const bool on = [] {
        const char* env = std::getenv("BB_HONEST_LABELS");
        const bool enabled = (env && env[0] == '1') || VideoCore::GuestInPlace();
        if (enabled) {
            std::printf("GPU: fences written when the GPU has finished the work before them "
                        "(BB_HONEST_LABELS=1)\n");
        }
        return enabled;
    }();
    return on;
}

void Rasterizer::PublishSignals() {
    // Only the recording thread, or the GPU command thread while it is idle (drained), touches
    // them; other threads (a guest thread reading back) leave them to those.
    const bool on_b = DrawPipe::OnStageB();
    if (!(on_b || (OnStageA() && DrawPipeIdle()))) {
        return;
    }
    // Fences of the packets before this one (stage B), or of all (stage A, drained).
    const u64 upto = draw_pipe ? (on_b ? draw_pipe->Consumed() : draw_pipe->Head()) : 0;
    if (local_signals.empty()) {
        signals_published_upto.store(upto, std::memory_order_release);
        return;
    }
    bool was_empty;
    {
        std::scoped_lock lk{gpu_signals_mutex};
        if (!gpu_signal_thread.joinable()) {
            gpu_signal_thread =
                std::jthread([this](std::stop_token token) { GpuSignalLoop(token); });
        }
        was_empty = gpu_signals.empty();
        for (auto& pending : local_signals) {
            gpu_signals.push_back(std::move(pending));
        }
    }
    local_signals.clear();
    local_signal_count.store(0, std::memory_order_release);
    signals_published_upto.store(upto, std::memory_order_release);
    if (was_empty) {
        gpu_signals_cv.notify_one();
    }
}

void Rasterizer::SignalAfterGpu(std::function<void()> signal, VAddr label, u64 value) {
    if (DrawPipe::OnStageB()) {
        // Kept here until the end of the guest submission or the next flush (in tick order).
        local_signals.push_back({scheduler.CurrentTick(), std::move(signal), label, value});
        local_signal_count.store(u32(local_signals.size()), std::memory_order_release);
        return;
    }
    if (OnStageA() && DrawPipeIdle()) {
        PublishSignals(); // the recording thread's come first (it is idle)
    }
    bool was_empty;
    {
        std::scoped_lock lk{gpu_signals_mutex};
        if (!gpu_signal_thread.joinable()) {
            gpu_signal_thread =
                std::jthread([this](std::stop_token token) { GpuSignalLoop(token); });
        }
        was_empty = gpu_signals.empty();
        gpu_signals.push_back({scheduler.CurrentTick(), std::move(signal), label, value});
    }
    // The signal thread waits on the condition only with nothing queued (else it waits for the
    // GPU and takes the rest when it gets back): no notify per fence (~60 a frame).
    if (was_empty) {
        gpu_signals_cv.notify_one();
    }
}

void Rasterizer::RequestSignalFlush() {
    if (signal_flush_requested.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    static constexpr u8 none = 0;
    RunInOrder(
        [](Rasterizer& self, const u8*) {
            self.signal_flush_requested.store(false, std::memory_order_release);
            self.PublishSignals();
            if (self.HasUnsubmittedSignals()) {
                self.Flush();
            }
        },
        &none, 0, BbToggle::PipelinedTasks, false);
}

bool Rasterizer::SignalsPublished(u64 position) const {
    return !draw_pipe || !HonestLabels() ||
           signals_published_upto.load(std::memory_order_acquire) >= position;
}

bool Rasterizer::HasUnsubmittedSignals() {
    if (local_signal_count.load(std::memory_order_acquire) != 0) {
        return true; // for the current tick, held by the recording thread
    }
    std::scoped_lock lk{gpu_signals_mutex};
    return !gpu_signals.empty() && gpu_signals.back().tick >= scheduler.CurrentTick();
}

bool Rasterizer::WriteGuestMemory(VAddr address, const void* data, u32 size) {
    const BbWriteLog::Scope writer{"write data"};
    if (!VideoCore::GuestInPlace() || size == 0 || (address | size) % 4 != 0) {
        return false;
    }
    const auto [buffer, offset] = buffer_cache.ObtainBuffer(address, size, true);
    if (!buffer_cache.IsInPlace(address, size)) {
        return false;
    }
    runtime.UpdateBuffer(buffer, offset, {static_cast<const u8*>(data), size});
    return true;
}

bool Rasterizer::WriteDataOnGpu(VAddr address, const void* data, u32 size) {
    static const bool enabled = [] {
        const char* env = std::getenv("BB_GPU_COMMAND_WRITES");
        return !env || env[0] != '0';
    }();
    if (!enabled || !VideoCore::GuestInPlace() || size == 0 || (address | size) % 4 != 0) {
        return false;
    }
    // bbport BB_LAYER_MEMORY: a range whole in a mirror is written there too (asked first: the
    // target demotes it otherwise).
    const auto mirror = buffer_cache.CommandWriteMirror(address, size);
    const auto target = buffer_cache.CommandWriteTarget(address, size);
    if (!target) {
        return false;
    }
    if (mirror) {
        runtime.UpdateBuffer(mirror->first, mirror->second, {static_cast<const u8*>(data), size});
    }
    runtime.UpdateBuffer(target->first, target->second, {static_cast<const u8*>(data), size});
    if (size <= sizeof(u64) && HonestLabels()) {
        u64 value = 0;
        std::memcpy(&value, data, size);
        SignalAfterGpu([] {}, address, value);
    }
    return true;
}

bool Rasterizer::OcclusionTranslated() {
    // BB_OCCLUSION_QUERIES=1 (opt-in): Vulkan occlusion queries. Else the counters stay the fixed
    // sequence written when decoded (everything visible, as in the 0.3 model). With an upscaler
    // the scene is drawn smaller and jittered: a light's sub-pixel test shape passed samples in
    // one frame and none in the next, and its glow flashed grey over the whole frame (a lamp in
    // the cathedral at 640x360). Counting has to become stable against that first.
    // The PM4 self-test (BB_PM4_SELFTEST=1) checks them, so it turns them on.
    static const bool enabled = [] {
        const char* env = std::getenv("BB_OCCLUSION_QUERIES");
        const char* selftest = std::getenv("BB_PM4_SELFTEST");
        return (env && env[0] == '1') || (selftest && selftest[0] == '1');
    }();
    // Experiment bit 4 of BB_TOGGLE_FILE: the fixed sequence while the game runs (A/B).
    return enabled && VideoCore::GuestInPlace() && !BbToggle::Experiment(4);
}

bool Rasterizer::DrawHasNoEffect(const GraphicsPipeline* pipeline, const RenderState& state) {
    // bbport: the game draws rect lists with colour and depth off (no target at all) and no pixel
    // shader. They change nothing, and on the stock Adreno driver (512.676) such a draw never
    // finishes: the GPU stops in that render pass. Not recording them is the same everywhere.
    if (pipeline->GetStages()[u32(Shader::SwStage::Fragment)] || OcclusionTranslated()) {
        return false;
    }
    const auto& ds = state.depth_stencil_attachment;
    if (ds.has_depth || ds.has_stencil) {
        return false;
    }
    for (u32 i = 0; i < state.num_color_attachments; ++i) {
        if (state.color_attachments[i].image_view) {
            return false;
        }
    }
    for (const auto* info : pipeline->GetStages()) {
        if (!info) {
            continue;
        }
        for (const auto& buffer : info->buffers) {
            if (buffer.is_written) {
                return false;
            }
        }
        for (const auto& image : info->images) {
            if (image.is_written || image.is_atomic) {
                return false;
            }
        }
    }
    return true;
}

bool Rasterizer::OcclusionEvent(VAddr address, u32 pairs) {
    if (!OcclusionTranslated() || pairs == 0) {
        return false;
    }
    if (!occlusion) {
        occlusion = std::make_unique<OcclusionQueries>(instance, scheduler, buffer_cache);
    }
    occlusion->Event(address, pairs);
    return true;
}

u64 Rasterizer::OcclusionEvents() const {
    return occlusion ? occlusion->Events() : 0;
}

bool Rasterizer::OnOcclusionPageAccess(VAddr addr, u64 rip, bool write, bool gpu_thread) {
    return occlusion && occlusion->OnAccess(addr, rip, write, gpu_thread);
}

bool Rasterizer::OnVramDataAccess(VAddr addr, bool assume_locks) {
    if (!assume_locks) {
        DrainDrawPipe(); // as ReadMemory: the recording thread idle while the copy back runs
    }
    return buffer_cache.LayerReadTrapHit(addr, assume_locks);
}

bool Rasterizer::WriteTimestampOnGpu(VAddr address, bool end_of_pipe) {
    // BB_GPU_TIMESTAMPS=0: written by the CPU (EOP: once the GPU is done; COPY_DATA: when decoded).
    static const bool enabled = [] {
        const char* env = std::getenv("BB_GPU_TIMESTAMPS");
        return !(env && env[0] == '0');
    }();
    if (!enabled || !VideoCore::GuestInPlace() || address % 8 != 0) {
        return false;
    }
    if (!timestamps) {
        timestamps = std::make_unique<GpuTimestamps>(instance, scheduler, buffer_cache);
    }
    return timestamps->Write(address, end_of_pipe);
}

bool Rasterizer::GpuLabelsRequested() {
    // bbport: off by default (upstream 0.8, 2858a1c): no measured gain from GPU-written labels, and
    // they are the suspected cause of the heap corruption in upstream #32.
    static const bool requested = [] {
        const char* env = std::getenv("BB_GPU_LABELS");
        return env && env[0] && env[0] != '0';
    }();
    return requested;
}

bool Rasterizer::PortableGpuLabels() const {
    static const bool forced = [] {
        const char* env = std::getenv("BB_GPU_LABELS_PORTABLE");
        return env && env[0] != '0';
    }();
    return forced || !instance.IsBufferMarkerSupported();
}

void Rasterizer::ReportLabelPath() const {
    if (!HonestLabels()) {
        // Copy mode (BB_UMA too): neither path below waits for the GPU.
        std::printf("GPU: end-of-pipe labels are written by the CPU as the work before them is "
                    "recorded (no guest memory in place: BB_GPU_LABELS has no effect)\n");
    } else if (GpuLabelsRequested() && VideoCore::GuestInPlace() && !BbFreeCheck::Enabled()) {
        std::printf("GPU: end-of-pipe labels are written by the GPU (BB_GPU_LABELS=1; %s)\n",
                    PortableGpuLabels() ? "portable Vulkan updates" : "AMD buffer markers");
    } else {
        std::printf("GPU: end-of-pipe labels are written by a CPU thread after the GPU "
                    "(BB_GPU_LABELS=1: by the GPU, with guest memory in place)\n");
    }
}

bool Rasterizer::WriteLabelOnGpu(VAddr address, u64 value, u32 num_bytes) {
    if (!GpuLabelsRequested() || !VideoCore::GuestInPlace() || !HonestLabels() ||
        BbFreeCheck::Enabled() || (num_bytes != 4 && num_bytes != 8) ||
        address % num_bytes != 0) {
        return false;
    }
    const auto target = buffer_cache.GuestChunkSource(address, num_bytes);
    if (!target) {
        return false;
    }
    const bool marker = !PortableGpuLabels();
    if (occlusion) {
        occlusion->WriteBeforeLabel(); // the occlusion results before it (stream order)
    }
    if (!marker) {
        // Core Vulkan transfer commands are forbidden inside a render pass. Preserve command
        // order by ending it here, then restart rendering normally at the next draw.
        scheduler.EndRendering();
        runtime.FlushBarriers();
    }
    // The 64-bit label as two 32-bit end-of-pipe writes, the high half first: whoever sees the
    // new low half (the guest polls that) sees the new high half too.
    scheduler.Record([buffer = target->first->Handle(), offset = target->second, value,
                      num_bytes, marker](vk::CommandBuffer cmdbuf) {
        if (!marker) {
            RecordPortableGpuLabel(cmdbuf, buffer, offset, value, num_bytes);
            return;
        }
        if (num_bytes == 8) {
            cmdbuf.writeBufferMarkerAMD(vk::PipelineStageFlagBits::eBottomOfPipe, buffer,
                                        offset + 4, static_cast<u32>(value >> 32));
        }
        cmdbuf.writeBufferMarkerAMD(vk::PipelineStageFlagBits::eBottomOfPipe, buffer, offset,
                                    static_cast<u32>(value));
    });
    if (!marker) {
        runtime.AccessBuffer(target->first, target->second, num_bytes,
                             vk::PipelineStageFlagBits2::eTransfer,
                             vk::AccessFlagBits2::eTransferWrite);
    } else {
        // Written inside the render pass: a copy over it must stay behind it.
        scheduler.NoteDrawBuffer(target->first, target->second, num_bytes, true);
    }
    // A VRAM copy of these bytes gets them too, at its next binding (as for CPU-written labels).
    buffer_cache.NoteLateCommandWrite(address, &value, num_bytes);
    BbStats::gpu_labels.fetch_add(1, std::memory_order_relaxed);
    // In stream order for WAIT_REG_MEM, and the submission policy (HasUnsubmittedSignals).
    SignalAfterGpu([] {}, address, value);
    return true;
}

bool Rasterizer::PipeSignals() const {
    static const bool enabled = [] {
        const char* env = std::getenv("BB_PIPE_SIGNALS");
        return !env || env[0] != '0';
    }();
    return enabled && HonestLabels() && UseDrawPipe() && OnStageA();
}

void Rasterizer::SubmitForSignals() {
    if (!HonestLabels()) {
        return;
    }
    if (PipeSignals()) {
        // Decided (and submitted) on the recording thread after this submission's draws and
        // fences: here they may not even be recorded yet.
        static constexpr u8 none = 0;
        RunInOrder([](Rasterizer& self, const u8*) { self.SubmitForSignalsNow(); }, &none, 0,
                   BbToggle::PipelinedTasks, false);
        return;
    }
    SubmitForSignalsNow();
}

void Rasterizer::SubmitForSignalsNow() {
    PublishSignals(); // the end of a guest submission
    static const auto interval = std::chrono::microseconds([] {
        const char* env = std::getenv("BB_HONEST_FLUSH_US");
        return env ? std::strtoll(env, nullptr, 10) : 2000ll;
    }());
    if (!HasUnsubmittedSignals()) {
        return;
    }
    // Batched (one submission per BB_HONEST_FLUSH_US) while the GPU still has work; at once when it
    // has finished everything submitted: holding the work back then only leaves it idle. Not at
    // once while draws are queued for this thread (BB_HONEST_IDLE_BACKLOG bytes, default 64 KiB):
    // it is then what the GPU waits for, and a submission costs it ~65 us (heavy scenes: 13 a
    // frame; 95 -> 100 FPS with half as many).
    static const bool idle_flush = [] {
        const char* env = std::getenv("BB_HONEST_IDLE_FLUSH");
        return !env || env[0] != '0';
    }();
    static const u64 idle_backlog = [] {
        const char* env = std::getenv("BB_HONEST_IDLE_BACKLOG");
        return env ? std::strtoull(env, nullptr, 10) : u64(64 * 1024);
    }();
    const bool gpu_idle =
        idle_flush &&
        (!draw_pipe || !DrawPipe::OnStageB() || draw_pipe->Backlog() < idle_backlog) &&
        scheduler.IsFree(scheduler.CurrentTick() - 1);
    const auto since_flush = std::chrono::nanoseconds(
        std::chrono::steady_clock::now().time_since_epoch().count() -
        last_flush_ns.load(std::memory_order_relaxed));
    if (!gpu_idle && since_flush < interval) {
        return;
    }
    if (gpu_idle) {
        BbStats::idle_flushes.fetch_add(1, std::memory_order_relaxed);
    }
    Flush();
}

bool Rasterizer::PendingSignalValue(VAddr address, u64& value) {
    std::scoped_lock lk{gpu_signals_mutex};
    for (auto it = gpu_signals.rbegin(); it != gpu_signals.rend(); ++it) {
        if (it->label == address) {
            value = it->value;
            return true;
        }
    }
    return false;
}

void Rasterizer::GpuSignalLoop(std::stop_token token) {
    Common::SetCurrentThreadName("bb:GpuSignals");
    auto* semaphore = scheduler.GetWorkSemaphore();
    const vk::Semaphore handle = semaphore->Handle();
    while (!token.stop_requested()) {
        u64 tick = 0;
        {
            std::unique_lock lk{gpu_signals_mutex};
            if (!gpu_signals_cv.wait(lk, token, [this] { return !gpu_signals.empty(); })) {
                return;
            }
            tick = gpu_signals.front().tick;
        }
        // Bounded waits: the tick may not be submitted yet (the GPU command thread submits it
        // when it runs out of work), and a stop request must be seen.
        const vk::SemaphoreWaitInfo wait_info = {
            .semaphoreCount = 1,
            .pSemaphores = &handle,
            .pValues = &tick,
        };
        // bbport: a lost device ends the wait with a report (it spun here forever: the game froze
        // with its sound playing, Steam Deck); 10 s without progress prints what is stuck once.
        const auto wait_start = std::chrono::steady_clock::now();
        bool watched = false;
        while (!token.stop_requested()) {
            const vk::Result result = instance.GetDevice().waitSemaphores(&wait_info, 5'000'000);
            if (result == vk::Result::eSuccess) {
                break;
            }
            if (result == vk::Result::eErrorDeviceLost) {
                Breadcrumbs::ReportDeviceLost("waiting for the GPU");
                ASSERT_MSG(false, "Device lost while waiting for the GPU");
            }
            if (!watched && std::chrono::steady_clock::now() - wait_start > std::chrono::seconds(10)) {
                watched = true;
                GpuWatchdog(tick);
            }
        }
        semaphore->Refresh();
        BbTimeline::Note(BbTimeline::GpuDone, semaphore->KnownGpuTick());
        while (true) {
            std::function<void()> signal;
            {
                std::scoped_lock lk{gpu_signals_mutex};
                if (gpu_signals.empty() || !semaphore->IsFree(gpu_signals.front().tick)) {
                    break;
                }
                signal = std::move(gpu_signals.front().signal);
                // Kept queued while it runs: PendingSignalValue still sees the fence.
            }
            signal();
            std::scoped_lock lk{gpu_signals_mutex};
            gpu_signals.pop_front();
        }
    }
}

void Rasterizer::GpuWatchdog(u64 tick) {
    auto* semaphore = scheduler.GetWorkSemaphore();
    semaphore->Refresh();
    const u64 done = semaphore->KnownGpuTick(), recording = scheduler.CurrentTick();
    if (tick < recording) {
        std::printf("GPU watchdog: submission %llu not finished after 10 s (the GPU finished %llu, "
                    "recording %llu): the GPU is stuck\n",
                    (unsigned long long)tick, (unsigned long long)done, (unsigned long long)recording);
        buffer_cache.ReportArenaBinds();
        Breadcrumbs::ReportStuck("submitted work not finished in 10 s");
    } else {
        std::printf("GPU watchdog: waited 10 s for submission %llu, not submitted yet (the GPU finished "
                    "%llu, recording %llu, draw pipe backlog %llu bytes): the port's threads are "
                    "waiting for each other\n",
                    (unsigned long long)tick, (unsigned long long)done, (unsigned long long)recording,
                    (unsigned long long)(draw_pipe ? draw_pipe->Backlog() : 0));
    }
    std::fflush(stdout);
}

// (Not inline: vk_legend_prompt.cpp calls it too.)
const AmdGpu::Regs& Rasterizer::Regs() const {
    return stage_regs ? *stage_regs : liverpool->regs;
}

inline AmdGpu::CbDbExtent Rasterizer::CbExtent(u32 index) const {
    return stage_regs ? pipe_cb_extent[index] : liverpool->last_cb_extent[index];
}

inline const AmdGpu::ComputeProgram& Rasterizer::CsRegs() const {
    return stage_cs ? *stage_cs : liverpool->GetCsRegs();
}

inline AmdGpu::CbDbExtent Rasterizer::DbExtent() const {
    return stage_regs ? pipe_db_extent : liverpool->last_db_extent;
}

namespace {
/// magic_enum::enum_contains, from a table: it scans every enumerator (per texture per draw).
bool IsKnownFormat(AmdGpu::DataFormat data_fmt, AmdGpu::NumberFormat num_fmt) {
    static const auto tables = [] {
        std::pair<std::array<bool, 256>, std::array<bool, 256>> t{};
        for (const auto value : magic_enum::enum_values<AmdGpu::DataFormat>()) {
            if (static_cast<u32>(value) < 256) {
                t.first[static_cast<u32>(value)] = true;
            }
        }
        for (const auto value : magic_enum::enum_values<AmdGpu::NumberFormat>()) {
            if (static_cast<u32>(value) < 256) {
                t.second[static_cast<u32>(value)] = true;
            }
        }
        return t;
    }();
    const u32 d = static_cast<u32>(data_fmt), n = static_cast<u32>(num_fmt);
    return d < 256 && n < 256 && tables.first[d] && tables.second[n];
}
} // namespace

bool Rasterizer::FilterDraw() {
    const auto& regs = Regs();
    if (regs.color_control.mode == AmdGpu::ColorControl::OperationMode::EliminateFastClear) {
        // Clears the render target if FCE is launched before any draws
        EliminateFastClear();
        return false;
    }
    if (regs.color_control.mode == AmdGpu::ColorControl::OperationMode::FmaskDecompress) {
        // TODO: check for a valid MRT1 to promote the draw to the resolve pass.
        LOG_TRACE(Render_Vulkan, "FMask decompression pass skipped");
        ScopedMarkerInsert("FmaskDecompress");
        return false;
    }
    if (regs.color_control.mode == AmdGpu::ColorControl::OperationMode::Resolve) {
        LOG_TRACE(Render_Vulkan, "Resolve pass");
        Resolve();
        return false;
    }
    if (regs.primitive_type == AmdGpu::PrimitiveType::None) {
        LOG_TRACE(Render_Vulkan, "Primitive type 'None' skipped");
        ScopedMarkerInsert("PrimitiveTypeNone");
        return false;
    }

    const bool cb_disabled =
        regs.color_control.mode == AmdGpu::ColorControl::OperationMode::Disable;
    const auto depth_copy =
        regs.depth_render_override.force_z_dirty && regs.depth_render_override.force_z_valid &&
        regs.depth_buffer.DepthValid() && regs.depth_buffer.DepthWriteValid() &&
        regs.depth_buffer.DepthAddress() != regs.depth_buffer.DepthWriteAddress();
    const auto stencil_copy =
        regs.depth_render_override.force_stencil_dirty &&
        regs.depth_render_override.force_stencil_valid && regs.depth_buffer.StencilValid() &&
        regs.depth_buffer.StencilWriteValid() &&
        regs.depth_buffer.StencilAddress() != regs.depth_buffer.StencilWriteAddress();
    if (cb_disabled && (depth_copy || stencil_copy)) {
        // Games may disable color buffer and enable force depth/stencil dirty and valid to
        // do a copy from one depth-stencil surface to another, without a pixel shader.
        // We need to detect this case and perform the copy, otherwise it will have no effect.
        LOG_TRACE(Render_Vulkan, "Performing depth-stencil override copy");
        DepthStencilCopy(depth_copy, stencil_copy);
        return false;
    }

    return true;
}

template <typename... Parts>
VideoCore::ImageId Rasterizer::FindTargetMemoized(VideoCore::TextureCache::ImageDesc& desc,
                                                  LastTarget& last, auto&& make_desc,
                                                  const Parts&... parts) {
    static_assert((sizeof(Parts) + ...) <= 256, "target memo key too large");
    std::array<u8, 256> key{};
    u32 key_size = 0;
    const auto append = [&](const auto& part) {
        std::memcpy(key.data() + key_size, &part, sizeof(part));
        key_size += sizeof(part);
    };
    (append(parts), ...);
    const u64 generation = texture_cache.RegistryGeneration();
    const bool memo_enabled = !BbToggle::Disabled(BbToggle::TextureBindingMemo);
    if (memo_enabled && last.generation == generation && last.key_size == key_size &&
        std::memcmp(last.key.data(), key.data(), key_size) == 0) {
        texture_cache.MarkFound(last.image_id);
        return last.image_id;
    }
    const auto remember = [&](VideoCore::ImageId image_id) {
        last.key = key;
        last.key_size = key_size;
        last.generation = generation;
        last.image_id = image_id;
    };
    u64 hash = 0xCBF29CE484222325ull;
    for (u32 i = 0; i < key_size; i += 8) {
        u64 word;
        std::memcpy(&word, key.data() + i, 8);
        hash = (hash ^ word) * 0x100000001B3ull;
        hash ^= hash >> 29;
    }
    auto& memo = target_memo[hash % target_memo.size()];
    if (memo.generation == generation && memo.key_size == key_size &&
        std::memcmp(memo.key.data(), key.data(), key_size) == 0 && memo_enabled) {
        desc = memo.desc;
        texture_cache.MarkFound(memo.image_id);
        remember(memo.image_id);
        return memo.image_id;
    }
    make_desc();
    const VideoCore::ImageId image_id = texture_cache.FindImage(desc);
    if (generation == texture_cache.RegistryGeneration()) {
        memo.key = key;
        memo.key_size = key_size;
        memo.generation = generation;
        memo.image_id = image_id;
        memo.desc = desc;
        remember(image_id);
    } else {
        last.generation = ~0ULL;
    }
    return image_id;
}

// PORT-PAD3: a word in the scene with the attachment for vectors (PipelineCache::WordsMotion) is still a draw into the
// game's one target, nothing of the G-buffer.
static bool WordWithVectors(const GraphicsPipelineKey& key) {
    return key.motion_vectors == 1 && key.blend_controls[Shader::MotionVectors::Output].enable;
}
/// An interface draw that fills Native FG's layer as well.
static bool WithLayer(const GraphicsPipelineKey& key) {
    return key.motion_vectors == Shader::InterfaceLayer::Kind;
}
/// A word or a bubble of the world that goes into its layer.
static bool IntoWorld(const GraphicsPipelineKey& key) {
    return key.motion_vectors == WorldLayer::Kind;
}
static u32 GameTargets(const GraphicsPipelineKey& key) {
    return WordWithVectors(key) || WithLayer(key) ? 1u : u32(key.num_color_attachments);
}

bool Rasterizer::RasterScaling() const {
    // bbport: one upscaler decides. Bloodborne's says yes whenever the targets are reduced and
    // its own pass has not run, which for another title is always: every pass after the title's
    // upscale (tone mapping, the interface) was drawn reduced and blown up at the end.
    return title_upscaler ? title_upscaler->RasterScaling() : upscaler->RasterScaling();
}

// The tint drawn over black and over white says all of it: what it adds, and what it leaves of the picture (per colour).
static bool TintHolds(const AmdGpu::Regs& regs, const Shader::Info* vs, const Shader::Info* ps) {
    using Blend = AmdGpu::BlendControl;
    using Factor = Blend::BlendFactor;
    const auto& blend = regs.blend_control[0];
    const auto either = [](Factor f, std::initializer_list<Factor> known) { return std::ranges::find(known, f) != known.end(); };
    return PipelineCache::TintGrid(regs, vs, ps) && blend.enable && !regs.color_buffers[0].info.blend_bypass &&
           (regs.color_target_mask.GetMask(0) & 7) == 7 && !regs.IsClipDisabled() && !regs.depth_control.stencil_enable &&
           !regs.depth_control.depth_enable && blend.color_func == Blend::BlendFunc::Add &&
           either(blend.color_src_factor, {Factor::Zero, Factor::One, Factor::SrcAlpha, Factor::OneMinusSrcAlpha,
                                           Factor::DstColor, Factor::OneMinusDstColor}) &&
           either(blend.color_dst_factor, {Factor::Zero, Factor::One, Factor::SrcAlpha, Factor::OneMinusSrcAlpha,
                                           Factor::SrcColor, Factor::OneMinusSrcColor});
}

/// A 2D draw that takes the picture it is drawn into, or another of its size and format (a copy): the scene would come
/// into the layer with it, where the layers' check cannot see it.
static bool TakesPicture(const AmdGpu::Regs& regs, const Shader::Info* ps) {
    if (!ps) return false;
    for (const auto& image : ps->images) {
        const auto sharp = image.GetSharp(*ps);
        if (sharp.Address() && (sharp.Address() == regs.color_buffers[0].Address() ||
                                (u32(sharp.width) + 1 == 1920 && u32(sharp.height) + 1 == 1080 &&
                                 sharp.GetDataFmt() == AmdGpu::DataFormat::Format16_16_16_16))) {
            return true;
        }
    }
    return false;
}

void Rasterizer::TitleDraw(const GraphicsPipeline* pipeline, u32 elements, u32 instances, bool is_indexed,
                           u32 index_offset) {
    const auto& regs = Regs();
    const auto& key = pipeline->GetGraphicsKey();
    const auto color = cb_descs[0].first;
    const auto depth = db_desc.first;
    Scene::Draw draw;
    draw.vs_hash = pipeline->GetStage(Shader::SwStage::Vertex).pgm_hash;
    const Shader::Info* ps =
        key.mrt_mask ? &pipeline->GetStage(Shader::SwStage::Fragment) : nullptr;
    draw.ps_hash = ps ? ps->pgm_hash : 0;
    draw.color_targets = WordWithVectors(key) || WithLayer(key) ? 1u : u32(std::popcount(key.mrt_mask)); // PORT-PAD3
    draw.elements = elements;
    draw.instances = instances;
    if (color) {
        const auto& image = texture_cache.GetImage(color);
        draw.color_id = u64(color.index) + 1;
        draw.color_format = u32(image.info.pixel_format);
        draw.width = image.info.size.width;
        draw.height = image.info.size.height;
    }
    if (depth) {
        const auto& image = texture_cache.GetImage(depth);
        draw.depth_id = u64(depth.index) + 1;
        draw.width = image.info.size.width;
        draw.height = image.info.size.height;
    }
    draw.depth_write = regs.depth_control.depth_write_enable;
    draw.blend = regs.blend_control[0].enable && !regs.color_buffers[0].info.blend_bypass;
    const auto& viewport = regs.viewports[0];
    draw.depth_mapping = {viewport.zscale, viewport.zoffset,
                          regs.clipper_control.clip_space ==
                                  AmdGpu::ClipSpace::MinusWToW
                              ? -1.0f
                              : 0.0f};
    draw.viewport_x_sign = viewport.xscale < 0.0f ? -1.0f : 1.0f;
    draw.viewport_y_sign = viewport.yscale < 0.0f ? -1.0f : 1.0f;
    // PORT-PAD3: an upscaler that needs no vectors (SGSR 1, where there is one) makes them for the frame generation.
    [](auto& upscaler) {
        if constexpr (requires { upscaler.WantMotion(true); }) upscaler.WantMotion(NativeFg::Wanted());
    }(*title_upscaler);
    // (The key's own: a register left over by an earlier pass need not be a target.)
    const bool swapped = (key.mrt_mask & 1) && key.color_buffers[0].swizzle.r == AmdGpu::CompSwizzle::Blue;
    if (NativeFg::Wanted() && (key.mrt_mask & 1) && draw.width == 1920 && draw.height == 1080 &&
        draw.color_format == u32(vk::Format::eR16G16B16A16Sfloat)) { // PORT-PAD3
        native_fg->NotePicture(color, swapped);
    }
    if (world_layer) world_layer->Before(draw, color, depth, IntoWorld(key) ? key.num_samples : 0); // PORT-PAD3
    title_upscaler->OnDraw(draw, ps, color, depth);
    if (NativeFg::Wanted() && title_upscaler->SceneDone()) { // PORT-PAD3
        const bool flat = Draws2D(pipeline);
        BbUi2D::Box box;
        if (flat && index_offset != ~0u && native_fg->WantsBox() &&
            !UiBounds(pipeline, is_indexed, index_offset, box)) {
            box = {};
            // The field's tint is a grid whose vertices cannot be read here once the GPU has written them (after some
            // area changes): known by its number, as in UiSqueeze.
            if (ps && ps->images.empty() && BbUi2D::Gradient(true, elements)) {
                box = {0.0f, 0.0f, 1920.0f, 1080.0f};
                native_fg->NoteGrid();
            }
        }
        using Kind = NativeFg::LayerDraw;
        const auto* vs = &pipeline->GetStage(Shader::SwStage::Vertex);
        const Kind kind = !key.mrt_mask                                ? Kind::Nothing
                          : flat && NativeFg::LayersLive() && TakesPicture(regs, ps) ? Kind::Other
                          : WithLayer(key)                               ? Kind::Fills
                          : !flat                                      ? Kind::Other
                          : TintHolds(regs, vs, ps)                    ? Kind::Tint
                          : !PipelineCache::TintGrid(regs, vs, ps) && PipelineCache::LayerBlend(regs, ps) ? Kind::Late
                                                                       : Kind::Other;
        if (world_layer) native_fg->SetWorld(world_layer->Taken());
        native_fg->OnDraw(draw, color, true, flat, box, kind,
                          swapped);
        if (native_fg->TakeUnknown()) {
            const auto& blend = regs.blend_control[0];
            std::printf("Native FG: %s the draw vs %08llx ps %08llx n %u 2D %d: write %x blend %u color %u %u %u "
                        "alpha %u %u %u separate %u rop %x\n",
                        kind == Kind::Late ? "too late for a layer:" : "no layer holds",
                        (unsigned long long)draw.vs_hash, (unsigned long long)draw.ps_hash, elements, int(flat),
                        regs.color_target_mask.GetMask(0), u32(blend.enable), u32(blend.color_src_factor),
                        u32(blend.color_func), u32(blend.color_dst_factor), u32(blend.alpha_src_factor),
                        u32(blend.alpha_func), u32(blend.alpha_dst_factor), u32(blend.separate_alpha_blend),
                        u32(regs.color_control.rop3));
        }
    }
    if (world_layer) world_layer->After(draw, key.mrt_mask && key.write_masks[0]); // (Native FG has its picture)
}

void Rasterizer::DrawWordBetween(const GraphicsPipeline* pipeline, bool is_indexed, u32 elements, u32 instances,
                                 u32 first_vertex, u32 first_instance) {
    // BindBuffers has set a descriptor for each buffer of each stage, in this order.
    const auto& vs = pipeline->GetStage(Shader::SwStage::Vertex);
    u32 at = 0;
    for (const auto* stage : pipeline->GetStages()) {
        if (!stage) continue;
        if (stage->sw_stage == Shader::SwStage::Vertex) break;
        at += u32(stage->buffers.size());
    }
    alignas(16) std::array<u32, 256> words;
    u32 size = 0;
    if (at < buffer_infos.size() && !vs.buffers.empty() && !vs.buffers[0].IsSpecial() && !vs.buffers[0].is_written) {
        if (const RingBinding* ring = num_ring_stages ? FindRingBinding(vs, 0) : nullptr) {
            size = ring->size;
            if (size >= 128 && size <= sizeof(words)) std::memcpy(words.data(), constant_ring->Data(ring->offset), size);
        } else {
            const auto sharp = vs.buffers[0].GetSharp(vs);
            size = sharp.GetSize();
            if (size >= 128 && size <= sizeof(words) && size % 4 == 0 &&
                !ReadGuestWords(this, sharp.base_address, words.data(), size / 4)) {
                size = 0;
            }
        }
    }
    const bool readable = size >= 128 && size <= sizeof(words) && size % 4 == 0;
    const auto* ps = pipeline->GetStages()[u32(Shader::SwStage::Fragment)];
    world_layer->Move(vs.pgm_hash, ps ? ps->pgm_hash : 0, Regs().num_indices,
                      readable ? reinterpret_cast<float*>(words.data()) : nullptr, readable ? size / 4 : 0);
    vk::DescriptorBufferInfo game{};
    const auto offsets = push_data.buf_offsets;
    if (readable) {
        auto& stream = buffer_cache.GetStreamBuffer();
        const u64 offset = stream.Copy(words.data(), size, std::max<u64>(instance.StorageMinAlignment(), instance.UniformMinAlignment()));
        game = std::exchange(buffer_infos[at], vk::DescriptorBufferInfo{stream.Handle(), offset, size});
        push_data.AddOffset(at, 0);
    }
    world_row = 1;
    UpdateDynamicState(pipeline, is_indexed);
    pipeline->BindResources(set_writes, push_data, {image_infos.data(), image_infos.size()},
                            {buffer_infos.data(), buffer_infos.size()});
    scheduler.Record([=, handle = pipeline->Handle()](vk::CommandBuffer cmdbuf) {
        cmdbuf.bindPipeline(vk::PipelineBindPoint::eGraphics, handle);
        if (is_indexed) {
            cmdbuf.drawIndexed(elements, instances, 0, s32(first_vertex), first_instance);
        } else {
            cmdbuf.draw(elements, instances, first_vertex, first_instance);
        }
    });
    if (readable) {
        buffer_infos[at] = game;
        push_data.buf_offsets = offsets;
    }
}

void Rasterizer::PrepareRenderState(const GraphicsPipeline* pipeline) {
    BB_SECTION(PrepareRenderState);
    // Prefetch render targets to handle overlaps with bound textures (e.g. mipgen)
    const auto& key = pipeline->GetGraphicsKey();
    const auto& regs = Regs();
    if (regs.color_control.degamma_enable) {
        LOG_WARNING(Render_Vulkan, "Color buffers require gamma correction");
    }

    const bool skip_cb_binding =
        regs.color_control.mode == AmdGpu::ColorControl::OperationMode::Disable;
    for (s32 cb = 0; cb < std::bit_width(key.mrt_mask); ++cb) {
        auto& [image_id, desc] = cb_descs[cb];
        const auto& col_buf = regs.color_buffers[cb];
        const u32 target_mask = regs.color_target_mask.GetMask(cb);
        if (skip_cb_binding || !col_buf || !target_mask || (key.mrt_mask & (1 << cb)) == 0) {
            image_id = {};
            continue;
        }
        const auto& hint = CbExtent(cb);
        const u32 tag = 1;
        image_id = bound_images.emplace_back(FindTargetMemoized(
            desc, last_targets[cb], [&] { std::construct_at(&desc, col_buf, hint); }, tag,
            col_buf, hint));
        auto& image = texture_cache.GetImage(image_id);
        image.binding.is_target = 1u;
    }

    if ((regs.depth_control.depth_enable && regs.depth_buffer.DepthValid()) ||
        (regs.depth_control.stencil_enable && regs.depth_buffer.StencilValid())) {
        const auto htile_address = regs.depth_htile_data_base.GetAddress();
        const auto& hint = DbExtent();
        auto& [image_id, desc] = db_desc;
        const u32 tag = 2;
        image_id = bound_images.emplace_back(FindTargetMemoized(
            desc, last_targets[AmdGpu::NUM_COLOR_BUFFERS],
            [&] {
                std::construct_at(&desc, regs.depth_buffer, regs.depth_view, regs.depth_control,
                                  htile_address, hint);
            },
            tag, regs.depth_buffer, regs.depth_view, regs.depth_control, htile_address, hint));
        auto& image = texture_cache.GetImage(image_id);
        image.binding.is_target = 1u;
    } else {
        db_desc.first = {};
    }
    // bbport: the G-buffer pass (5+ color targets) holds the scene depth, and its constants the
    // main camera (shadow passes bind the same layout with the light's camera).
    gbuffer_draw = camera_motion->Enabled() && std::popcount(key.mrt_mask) >= 5 && db_desc.first;
    if (gbuffer_draw) {
        const auto& vp = regs.viewports[0];
        camera_motion->OnGBufferPass(db_desc.first, vp.xscale < 0.0f ? -1.0f : 1.0f,
                                     vp.yscale < 0.0f ? -1.0f : 1.0f);
    }
    if (upscaler->Enabled() && cb_descs[0].first) {
        upscaler->OnColorTarget(cb_descs[0].first);
    }
    // bbport: scene color: a full-size RGBA16F target drawn with the scene depth.
    if (upscaler->Enabled() && db_desc.first && db_desc.first == camera_motion->Depth() &&
        cb_descs[0].first && std::popcount(key.mrt_mask) <= 2) {
        const auto& color = texture_cache.GetImage(cb_descs[0].first);
        const auto& depth = texture_cache.GetImage(db_desc.first);
        if (color.info.pixel_format == vk::Format::eR16G16B16A16Sfloat &&
            color.info.size.width == depth.info.size.width &&
            color.info.size.height == depth.info.size.height) {
            upscaler->OnSceneColor(cb_descs[0].first);
            // Blended geometry without depth writes (not full-screen passes): transparents and
            // effects start. Blended layers writing depth (decals, wet/blood ground) are
            // surfaces and stay in the history.
            if (regs.blend_control[0].enable && !regs.color_buffers[0].info.blend_bypass &&
                !regs.depth_control.depth_write_enable &&
                (regs.num_indices > 6 || regs.num_instances.NumInstances() > 1)) {
                upscaler->OnBlendedSceneDraw();
            } else if (regs.num_indices <= 6 && regs.num_instances.NumInstances() <= 1) {
                // A full-screen pass over the scene (the fog composite): the transparents are in.
                upscaler->OnSceneComposite();
            }
        }
    }
}

static std::pair<u32, u32> GetDrawOffsets(
    const AmdGpu::Regs& regs, const Shader::Info& info,
    const std::optional<Shader::Gcn::FetchShaderData>& fetch_shader) {
    u32 vertex_offset = regs.index_offset;
    u32 instance_offset = 0;
    if (fetch_shader) {
        if (vertex_offset == 0 && fetch_shader->vertex_offset_sgpr != -1) {
            vertex_offset = info.UserData()[fetch_shader->vertex_offset_sgpr];
        }
        if (fetch_shader->instance_offset_sgpr != -1) {
            instance_offset = info.UserData()[fetch_shader->instance_offset_sgpr];
        }
    }
    return {vertex_offset, instance_offset};
}

void Rasterizer::EliminateFastClear() {
    auto& col_buf = Regs().color_buffers[0];
    if (!col_buf || !col_buf.info.fast_clear) {
        return;
    }
    VideoCore::TextureCache::ImageDesc desc(col_buf, CbExtent(0));
    const auto image_id = texture_cache.FindImage(desc);
    const auto& image_view = texture_cache.FindRenderTarget(image_id, desc);
    if (!texture_cache.IsMetaCleared(col_buf.CmaskAddress(), col_buf.view.slice_start)) {
        return;
    }
    for (u32 slice = col_buf.view.slice_start; slice <= col_buf.view.slice_max; ++slice) {
        texture_cache.TouchMeta(col_buf.CmaskAddress(), slice, false);
    }
    auto& image = texture_cache.GetImage(image_id);
    const auto clear_value = LiverpoolToVK::ColorBufferClearValue(col_buf);

    ScopeMarkerBegin(fmt::format("EliminateFastClear:MRT={:#x}:M={:#x}", col_buf.Address(),
                                 col_buf.CmaskAddress()));
    runtime.ClearImage(&image, desc.view_info.range, clear_value);
    ScopeMarkerEnd();
}

// bbport: two-stage draw pipeline (vk_draw_pipe.h). Packet layout, 8-byte aligned parts:
// DrawPacket, u16 block indices, u32 block words (RegDirty::BlockWords each), then per stage a
// PacketStage with its user data and flattened user data, then (verification) the full file.
namespace {
enum class PacketKind : u32 { Draw, Task, Dispatch, Special, Indirect, IndirectDispatch };
struct TaskPacket {
    PacketKind kind;
    u32 size;
    Rasterizer::OrderedTask task;
};
struct DrawPacket {
    PacketKind kind;
    const Pipeline* pipeline;
    const PreparedDraw* prepared;
    u32 index_offset;
    u8 is_indexed;
    u8 regs_reset;
    u16 num_blocks;
    u32 num_stages;
    u32 verify;
    std::array<AmdGpu::CbDbExtent, AmdGpu::NUM_COLOR_BUFFERS> cb_extent;
    AmdGpu::CbDbExtent db_extent;
    u32 num_vsharps; ///< V#s of the vertex streams, after the indirect arguments
    u32 pad;
    u64 ring_end; ///< constant ring position after this packet's copies
};
struct PacketStage {
    const Shader::Info* info;
    VAddr pgm_base;
    u32 ud_size;
    u32 flat_size;
    u32 num_ring;
    u32 pad;
};
constexpr u32 AlignPacket(u32 size) {
    return (size + 7) & ~7u;
}
u32 VerifyInterval() {
    static const u32 interval = [] {
        const char* env = std::getenv("BB_PIPE_VERIFY");
        return env ? static_cast<u32>(std::strtoul(env, nullptr, 10)) : 0u;
    }();
    return interval;
}
} // namespace

bool Rasterizer::DrawPipeWanted() {
    const char* env = std::getenv("BB_DRAW_PIPE");
    if (env && env[0]) {
        return env[0] == '1';
    }
    // Stage B spins while draws flow. Measured ahead with 16 threads (+19%) and with 4 cores /
    // 8 threads (taskset, Steam Deck-like: +18%).
    return BbThreads::Available() >= 8;
}

bool Rasterizer::UseDrawPipe() const {
    return draw_pipe && !host_markers_enabled && !BbToggle::Disabled(BbToggle::DrawPipeline);
}

bool Rasterizer::OnStageA() const {
    return std::this_thread::get_id() == liverpool->GetGpuCommandProcessorThread();
}

namespace {
/// Stage A: cycles waited per drain site (BB_FRAME_STATS), keyed by function name and line.
std::unordered_map<const char*, std::unordered_map<u32, u64>> drain_sites;
} // namespace

void Rasterizer::DrainDrawPipe(u32 reason, u32 line, const char* function) {
    if (!draw_pipe || !OnStageA()) {
        return;
    }
    static const bool stats = std::getenv("BB_FRAME_STATS") != nullptr;
    if (!stats) {
        draw_pipe->Drain(reason);
        return;
    }
    const u64 before = draw_pipe->drain_cycles;
    draw_pipe->Drain(reason);
    if (const u64 waited = draw_pipe->drain_cycles - before) {
        drain_sites[function][line] += waited;
    }
}

bool Rasterizer::IsGpuSideThread() const {
    return OnStageA() || DrawPipe::OnStageB();
}

bool Rasterizer::IsGpuSideThreadId(u32 tid) const {
    // The userfaultfd thread handles the fault while the faulting thread waits: without locks
    // only if that thread owns the caches. The GPU command thread does not while the draw
    // recording thread may be running, so its faults take the locked path of guest threads.
    if (draw_pipe) {
        return tid == draw_pipe->StageBThreadId();
    }
    return tid == liverpool->GetGpuCommandProcessorThreadId();
}

void Rasterizer::NotePendingGpuWrite(VAddr address, u64 size) {
    if (!draw_pipe || !size) {
        return;
    }
    // Numbered by packet (a position, the packet's start, counted as reached once the packet
    // before it had run, while this one was not recorded yet), in hashed granules: a lookup per
    // constant binding instead of a scan of the writes (a list scan was ~5% of this thread).
    pending_write_table.Note(address, size, draw_pipe->NextPacket());
}

void Rasterizer::NotePendingRead(VAddr address, u64 size) {
    if (draw_pipe && size && OnStageA()) {
        pending_reads.Note(address, size, draw_pipe->NextPacket());
        NoteFaultRead(address, size);
    }
}

void Rasterizer::WaitForPendingReads(VAddr address, u64 size) {
    static const bool enabled = [] {
        const char* env = std::getenv("BB_CONSTRAM_PIPE");
        return !env || env[0] != '0';
    }();
    if (!draw_pipe || !OnStageA()) {
        return;
    }
    if (!enabled || !UseDrawPipe() || size == 0) {
        DrainDrawPipe(DrawPipe::ReasonConstRam);
        return;
    }
    const u64 packet = std::max(untracked_reads_packet, pending_reads.Newest(address, size));
    if (draw_pipe->ReachedPacket(packet)) {
        ++constram_waits_skipped;
        return;
    }
    draw_pipe->WaitForPacket(packet, DrawPipe::ReasonConstRam);
}

void Rasterizer::NoteCommandWriteInOrder(VAddr addr, const void* data, u64 size) {
    static const bool enabled = [] {
        const char* env = std::getenv("BB_CONSTRAM_PIPE");
        return !env || env[0] != '0';
    }();
    if (VideoCore::WriteTracking() || !IsMapped(addr, size)) {
        return;
    }
    if (!enabled || !UseDrawPipe() || !OnStageA() || size > 1_MB) {
        NoteCommandWrite(addr, data, size, false);
        return;
    }
    // The caches belong to the recording thread while it has packets: it updates them in order
    // (later packets see the new bytes there; the memory already holds them for this thread).
    struct Header {
        VAddr addr;
        u64 size;
    };
    thread_local std::vector<u8> payload;
    payload.resize(sizeof(Header) + size);
    const Header header{addr, size};
    std::memcpy(payload.data(), &header, sizeof(header));
    std::memcpy(payload.data() + sizeof(header), data, size);
    RunInOrder(
        [](Rasterizer& self, const u8* bytes) {
            Header write;
            std::memcpy(&write, bytes, sizeof(write));
            self.NoteCommandWrite(write.addr, bytes + sizeof(write), write.size, true);
        },
        payload.data(), static_cast<u32>(payload.size()), BbToggle::PipelinedTasks, false);
}

bool Rasterizer::PendingWriteOverlaps(VAddr address, u64 size) {
    if (!draw_pipe || size == 0) {
        return false;
    }
    const u64 packet = pending_write_table.Newest(address, size);
    return packet != 0 && !draw_pipe->ReachedPacket(packet);
}

void Rasterizer::CollectRingBindings(const Shader::Info& stage, const PreparedDraw* prepared,
                           boost::container::static_vector<RingBinding, Shader::NUM_BUFFERS>& out) {
    const PreparedStage* prepared_stage = nullptr;
    if (prepared && !BbToggle::Disabled(BbToggle::PreparedResources)) {
        for (u32 i = 0; i < prepared->num_stages; ++i) {
            const auto& candidate = prepared->stages[i];
            if (&candidate.program->info == &stage &&
                candidate.num_buffers == stage.buffers.size()) {
                prepared_stage = &candidate;
                break;
            }
        }
    }
    const u64 alignment = std::max<u64>(instance.StorageMinAlignment(),
                                        instance.UniformMinAlignment());
    const auto copy = [&](u32 index, const void* source, VAddr address, u64 size) {
        const auto offset = constant_ring->Allocate(size, alignment);
        if (!offset) {
            return false;
        }
        u8* dst = constant_ring->Data(*offset);
        if (source) {
            std::memcpy(dst, source, size);
        } else {
            memory->CopySparseMemory(address, dst, size);
        }
        constant_ring->Flush(*offset, size);
        out.push_back({index, static_cast<u32>(size), *offset, address});
        return true;
    };
    // Compute stages may run as HLE copy shaders, which read their buffers on the recording
    // thread whether or not they were copied here.
    const bool hle_candidate = stage.sw_stage == Shader::SwStage::Compute;
    // BB_CONSTANTS_IN_PLACE: nothing is copied here; the recording thread binds the game's memory
    // (or copies what is not in place, a read noted below).
    const bool constants_in_place = VideoCore::ConstantsInPlace();
    for (u32 index = 0; index < stage.buffers.size(); ++index) {
        const auto& desc = stage.buffers[index];
        if (desc.IsSpecial()) {
            if (desc.buffer_type == Shader::BufferType::Flatbuf &&
                !stage.flattened_ud_buf.empty()) {
                copy(index, stage.flattened_ud_buf.data(), 0,
                     stage.flattened_ud_buf.size() * sizeof(u32));
            }
            continue;
        }
        const auto vsharp = prepared_stage ? prepared_stage->buffer_sharps[index]
                                           : desc.GetSharp(stage);
        const VAddr address = vsharp.base_address;
        if (address == 0 || vsharp.GetSize() == 0) {
            continue;
        }
        const u64 size = memory->ClampRangeSize(address, vsharp.GetSize());
        if (desc.is_written) {
            NotePendingGpuWrite(address, size);
            continue;
        }
        if (BbCeStats::Enabled()) {
            BbCeStats::Check(size <= VideoCore::BufferCache::STREAM_THRESHOLD
                                 ? BbCeStats::RingConstants
                                 : BbCeStats::LargeBuffer,
                             address, size);
        }
        // The stream path of BufferCache::ObtainBuffer, taken here: small, read-only, not
        // written by the GPU (now or by work still queued for the recording thread). What is not
        // copied is read on the recording thread: a CPU write over these bytes on this thread
        // waits for the packet (WaitForPendingReads).
        if (size == 0 || size > VideoCore::BufferCache::STREAM_THRESHOLD || constants_in_place ||
            buffer_cache.IsRegionGpuModified(address, size) || PendingWriteOverlaps(address, size) ||
            VideoCore::BufferCache::LayerMirrored(address, size) ||
            !copy(index, nullptr, address, size) || hle_candidate) {
            NotePendingRead(address, size);
        }
    }
}

void Rasterizer::PostDraw(const Pipeline* pipeline, const PreparedDraw* used_prepared,
                          bool is_indexed, u32 index_offset, const AmdGpu::ComputeProgram* cs,
                          const IndirectDraw* indirect) {
    auto& dirty = liverpool->pipe_dirty;
    if (!pipe_synced) {
        // Stage B has not run yet: its register copy starts as this one.
        pipe_regs = liverpool->regs;
        dirty.Clear();
        pipe_synced = true;
        pipeline_cache.ForgetSelection(); // BB_PIPELINE_MEMO: blocks dropped unseen
    }
    std::array<u16, AmdGpu::RegDirty::NumBlocks> blocks;
    u32 num_blocks = 0;
    dirty.blocks.ForEach([&](size_t block) { blocks[num_blocks++] = static_cast<u16>(block); });
    const auto stages =
        pipeline ? pipeline->GetStages() : std::span<const Shader::Info* const>{};
    // Constants: copied here into the ring, the recording thread only binds them.
    thread_local std::array<boost::container::static_vector<RingBinding, Shader::NUM_BUFFERS>,
                            Shader::MaxStageTypes>
        rings;
    u32 num_stages = 0;
    u32 size = sizeof(DrawPacket) + AlignPacket(num_blocks * sizeof(u16)) +
               num_blocks * AmdGpu::RegDirty::BlockWords * sizeof(u32);
    for (const auto* stage : stages) {
        if (stage) {
            auto& ring = rings[num_stages];
            if (BbCeStats::Enabled()) {
                const auto ud = stage->UserData();
                for (size_t i = 0; i + 1 < ud.size(); ++i) {
                    const u64 value = u64(ud[i]) | u64(ud[i + 1]) << 32;
                    if (value >= 0x100000000ull && value < (1ull << 40)) {
                        BbCeStats::Check(BbCeStats::UserDataPointer, value, 64);
                    }
                }
                BbCeStats::Get().checks[BbCeStats::DmaStage]++;
                BbCeStats::Get().hits[0][BbCeStats::DmaStage] += stage->uses_dma ? 1 : 0;
            }
            // bbport BB_WATCH=addr,size (diagnostics): what the translator reads from that range on
            // the CPU: user data pointing into it, constants copied from it; printed every 2 s.
            static const std::pair<u64, u64> watch = [] {
                const char* env = std::getenv("BB_WATCH");
                if (!env) {
                    return std::pair<u64, u64>{0, 0};
                }
                char* end = nullptr;
                const u64 addr = std::strtoull(env, &end, 0);
                const u64 len = end && *end == ',' ? std::strtoull(end + 1, nullptr, 0) : 0;
                return std::pair<u64, u64>{addr, len};
            }();
            if (watch.second) {
                static u64 ud_hits = 0, ud_checks = 0, ring_hits = 0, vs_hits = 0;
                static u64 code_hits = 0;
                if (stage->ProgramBase() >= watch.first && stage->ProgramBase() < watch.first + watch.second) {
                    ++code_hits;
                }
                static u64 last_hash = 0;
                static auto report = std::chrono::steady_clock::now();
                const auto ud = stage->UserData();
                ++ud_checks;
                for (size_t i = 0; i + 1 < ud.size(); ++i) {
                    const u64 value = (u64(ud[i]) | u64(ud[i + 1]) << 32) & 0xFFFFFFFFFFFFull;
                    if (value >= watch.first && value < watch.first + watch.second) {
                        ++ud_hits;
                        last_hash = stage->pgm_hash;
                    }
                }
                for (u32 index = 0; index < stage->buffers.size(); ++index) {
                    const auto& desc = stage->buffers[index];
                    if (desc.IsSpecial()) {
                        continue;
                    }
                    const auto vsharp = desc.GetSharp(*stage);
                    if (vsharp.base_address < watch.first + watch.second &&
                        watch.first < vsharp.base_address + vsharp.GetSize()) {
                        ++(vsharp.GetSize() <= VideoCore::BufferCache::STREAM_THRESHOLD ? ring_hits
                                                                                      : vs_hits);
                        last_hash = stage->pgm_hash;
                    }
                }
                if (std::chrono::steady_clock::now() - report > std::chrono::seconds(2)) {
                    report = std::chrono::steady_clock::now();
                    std::printf("Watch %#llx+%#llx: user data pointers into it %llu of %llu stages, "
                                "small buffers over it %llu, large %llu, shader code in it %llu (last shader %016llx)\n",
                                (unsigned long long)watch.first, (unsigned long long)watch.second,
                                (unsigned long long)ud_hits, (unsigned long long)ud_checks,
                                (unsigned long long)ring_hits, (unsigned long long)vs_hits,
                                (unsigned long long)code_hits,
                                (unsigned long long)last_hash);
                    ud_hits = ud_checks = ring_hits = vs_hits = code_hits = 0;
                }
            }
            ring.clear();
            if (constant_ring && !BbToggle::Disabled(BbToggle::ConstantRing)) {
                CollectRingBindings(*stage, used_prepared, ring);
            } else {
                untracked_reads_packet = draw_pipe->NextPacket(); // bindings not listed
                fault_unknown_packet = untracked_reads_packet;
            }
            if (fault_tracking) {
                NoteFaultStageReads(*stage);
            }
            ++num_stages;
            size += sizeof(PacketStage) +
                    AlignPacket(u32(stage->user_data.size() + stage->flattened_ud_buf.size()) *
                                sizeof(u32)) +
                    u32(ring.size() * sizeof(RingBinding));
        }
    }
    if (cs) {
        size += AlignPacket(sizeof(AmdGpu::ComputeProgram));
        if (Game::BufferCopyShader() != 0 && !stages.empty() && stages[0] &&
            stages[0]->pgm_hash == Game::BufferCopyShader() && CopyFilter::On()) {
            // BB_COPY_SKIP_SAME: its copies are checked on the filter thread, in packet order.
            thread_local std::vector<CopyEntry> entries;
            entries.clear();
            if (CopyShaderEntries(*stages[0], cs->dim_x, entries)) {
                CopyFilter::Get().Post(draw_pipe->NextPacket(), entries);
            }
        }
    }
    if (indirect) {
        size += AlignPacket(sizeof(IndirectDraw));
        // The arguments are read on the recording thread.
        const u64 args_size = u64(std::max(indirect->stride, 4u)) * std::max(indirect->max_count, 1u);
        if (args_size <= 16_MB) {
            NotePendingRead(indirect->args, args_size);
        } else {
            untracked_reads_packet = draw_pipe->NextPacket();
            fault_unknown_packet = untracked_reads_packet;
        }
        if (indirect->count) {
            NotePendingRead(indirect->count, sizeof(u32));
        }
    }
    // bbport: the V#s of the vertex streams, read here from the tables the user data points to:
    // those tables are what the game's constant engine dumps (a ring of ~25 pages rewritten
    // ~14000 times a second). Read on the recording thread instead, a later dump had often
    // replaced them by then: depth of field drew its passes with another draw's vertices (a
    // flipped copy of the scene, streaks and blocks in the sky; issue #44). The streams' data and
    // the index buffer are still read there: a DumpConstRam over them waits for this packet.
    thread_local boost::container::static_vector<AmdGpu::Buffer, Shader::NUM_BUFFERS> vsharps;
    vsharps.clear();
    if (fault_tracking) {
        if (!pipeline) {
            fault_unknown_packet = draw_pipe->NextPacket(); // FilterDraw: not listed
        } else if (!pipeline->IsCompute()) {
            NoteFaultTargets();
        }
    }
    if (pipeline && !pipeline->IsCompute()) {
        const auto* graphics = static_cast<const GraphicsPipeline*>(pipeline);
        if (const auto& fetch = graphics->GetFetchShader();
            fetch && fetch->attributes.size() > vsharps.capacity()) {
            fault_unknown_packet = draw_pipe->NextPacket(); // streams not listed
        }
        if (const auto& fetch = graphics->GetFetchShader();
            fetch && fetch->attributes.size() <= vsharps.capacity()) {
            const auto& vs = graphics->GetStage(Shader::SwStage::Vertex);
            for (const auto& attrib : fetch->attributes) {
                const auto buffer = attrib.GetSharp(vs);
                vsharps.push_back(buffer);
                if (buffer.base_address != 0 && buffer.GetSize() > 0) {
                    if (BbCeStats::Enabled()) {
                        BbCeStats::Check(BbCeStats::Vertex, buffer.base_address, buffer.GetSize());
                    }
                    NotePendingRead(buffer.base_address, buffer.GetSize());
                }
            }
        }
        if (is_indexed) {
            const auto& regs = liverpool->regs;
            const u32 index_size =
                regs.index_buffer_type.index_type == AmdGpu::IndexType::Index16 ? 2 : 4;
            const VAddr index_address =
                regs.index_base_address.Address<VAddr>() + u64(index_offset) * index_size;
            const u64 index_bytes = u64(regs.num_indices) * index_size;
            if (BbCeStats::Enabled()) {
                BbCeStats::Check(BbCeStats::Index, index_address, index_bytes);
            }
            NotePendingRead(index_address, index_bytes);
        }
    }
    size += AlignPacket(u32(vsharps.size() * sizeof(AmdGpu::Buffer)));
    const u32 interval = VerifyInterval();
    const bool verify = interval && (draw_pipe->packets % interval) == 0;
    if (verify) {
        size += sizeof(AmdGpu::Regs);
    }

    u8* out = draw_pipe->Begin(size);
    u8* const start = out;
    auto& packet = *reinterpret_cast<DrawPacket*>(out);
    packet.kind = cs         ? (indirect ? PacketKind::IndirectDispatch : PacketKind::Dispatch)
                  : indirect ? PacketKind::Indirect
                  : pipeline ? PacketKind::Draw
                             : PacketKind::Special;
    packet.pipeline = pipeline;
    packet.prepared = used_prepared;
    packet.index_offset = index_offset;
    packet.is_indexed = is_indexed;
    packet.regs_reset = dirty.reset;
    packet.num_blocks = static_cast<u16>(num_blocks);
    packet.num_stages = num_stages;
    packet.verify = verify;
    packet.cb_extent = liverpool->last_cb_extent;
    packet.db_extent = liverpool->last_db_extent;
    packet.ring_end = constant_ring ? constant_ring->Position() : 0;
    packet.num_vsharps = static_cast<u32>(vsharps.size());
    out += sizeof(DrawPacket);
    std::memcpy(out, blocks.data(), num_blocks * sizeof(u16));
    out += AlignPacket(num_blocks * sizeof(u16));
    for (u32 i = 0; i < num_blocks; ++i) {
        std::memcpy(out,
                    liverpool->regs.reg_array.data() + blocks[i] * AmdGpu::RegDirty::BlockWords,
                    AmdGpu::RegDirty::BlockWords * sizeof(u32));
        out += AmdGpu::RegDirty::BlockWords * sizeof(u32);
    }
    u32 stage_index = 0;
    for (const auto* stage : stages) {
        if (!stage) {
            continue;
        }
        const auto& ring = rings[stage_index++];
        auto& header = *reinterpret_cast<PacketStage*>(out);
        header = {stage,
                  stage->pgm_base,
                  static_cast<u32>(stage->user_data.size()),
                  static_cast<u32>(stage->flattened_ud_buf.size()),
                  static_cast<u32>(ring.size()),
                  0};
        out += sizeof(PacketStage);
        std::memcpy(out, ring.data(), ring.size() * sizeof(RingBinding));
        out += ring.size() * sizeof(RingBinding);
        std::memcpy(out, stage->user_data.data(), stage->user_data.size_bytes());
        std::memcpy(out + stage->user_data.size_bytes(), stage->flattened_ud_buf.data(),
                    stage->flattened_ud_buf.size() * sizeof(u32));
        out += AlignPacket(u32(stage->user_data.size() + stage->flattened_ud_buf.size()) *
                           sizeof(u32));
    }
    if (cs) {
        std::memcpy(out, cs, sizeof(AmdGpu::ComputeProgram));
        out += AlignPacket(sizeof(AmdGpu::ComputeProgram));
    }
    if (indirect) {
        std::memcpy(out, indirect, sizeof(IndirectDraw));
        out += AlignPacket(sizeof(IndirectDraw));
    }
    std::memcpy(out, vsharps.data(), vsharps.size() * sizeof(AmdGpu::Buffer));
    out += AlignPacket(u32(vsharps.size() * sizeof(AmdGpu::Buffer)));
    if (verify) {
        std::memcpy(out, &liverpool->regs, sizeof(AmdGpu::Regs));
        out += sizeof(AmdGpu::Regs);
    }
    pipeline_cache.NoteRegsSent(dirty); // BB_PIPELINE_MEMO
    dirty.Clear();
    draw_pipe->Commit(static_cast<u32>(out - start));
    PrintPipeStats();
}

void Rasterizer::RetireSubmission() {
    if (!draw_pipe || !OnStageA()) {
        return;
    }
    while (!pipe_keepalive.empty() && draw_pipe->Reached(pipe_keepalive.front().first)) {
        pipe_keepalive.pop_front();
    }
    if (!draw_pipe->Idle()) {
        pipe_keepalive.emplace_back(draw_pipe->Head(), draw_prep->KeepCurrent());
    }
}

bool Rasterizer::RunInOrder(OrderedTask task, const void* data, u32 size, u64 toggle,
                            bool reads_guest_memory) {
    if (!UseDrawPipe() || BbToggle::Disabled(toggle)) {
        DrainDrawPipe(DrawPipe::ReasonRasterizer);
        task(*this, static_cast<const u8*>(data));
        return false;
    }
    if (reads_guest_memory) {
        untracked_reads_packet = draw_pipe->NextPacket();
        fault_unknown_packet = untracked_reads_packet;
    }
    const u32 total = sizeof(TaskPacket) + AlignPacket(size);
    u8* out = draw_pipe->Begin(total);
    *reinterpret_cast<TaskPacket*>(out) = {PacketKind::Task, size, task};
    std::memcpy(out + sizeof(TaskPacket), data, size);
    draw_pipe->Commit(total);
    return true;
}

namespace {
// BB_SECTIONS: ordered tasks by function (cycles, count), stage B only.
constexpr std::size_t TaskKinds = 16;
std::array<void*, TaskKinds> task_kinds{};
std::array<u64, TaskKinds> task_cycles{}, task_counts{};
} // namespace

void Rasterizer::RunDrawPacket(void* context, const u8* data, u32 size) {
    BB_SECTION(Packet);
    auto& self = *static_cast<Rasterizer*>(context);
    if (*reinterpret_cast<const PacketKind*>(data) == PacketKind::Task) {
        BB_SECTION(Task);
        self.buffer_cache.NewPacket();
        const auto& task = *reinterpret_cast<const TaskPacket*>(data);
        if (BbSections::Enabled()) {
            const u64 t0 = BbCpu::Cycles();
            task.task(self, data + sizeof(TaskPacket));
            void* fn = reinterpret_cast<void*>(task.task);
            for (std::size_t k = 0; k < TaskKinds; ++k) {
                if (task_kinds[k] == fn || !task_kinds[k]) {
                    task_kinds[k] = fn;
                    task_cycles[k] += BbCpu::Cycles() - t0;
                    ++task_counts[k];
                    break;
                }
            }
            return;
        }
        task.task(self, data + sizeof(TaskPacket));
        return;
    }
    const auto& packet = *reinterpret_cast<const DrawPacket*>(data);
    const u8* in = data + sizeof(DrawPacket);
    const auto* blocks = reinterpret_cast<const u16*>(in);
    in += AlignPacket(packet.num_blocks * sizeof(u16));
    auto& regs = self.pipe_regs;
    if (packet.regs_reset) {
        regs.SetDefaults();
    }
    for (u32 i = 0; i < packet.num_blocks; ++i) {
        std::memcpy(regs.reg_array.data() + blocks[i] * AmdGpu::RegDirty::BlockWords, in,
                    AmdGpu::RegDirty::BlockWords * sizeof(u32));
        in += AmdGpu::RegDirty::BlockWords * sizeof(u32);
    }
    ASSERT(packet.num_stages <= Shader::Info::MaxUdSnapshots);
    for (u32 i = 0; i < packet.num_stages; ++i) {
        const auto& stage = *reinterpret_cast<const PacketStage*>(in);
        in += sizeof(PacketStage);
        self.ring_stages[i] = {stage.info, reinterpret_cast<const RingBinding*>(in),
                               stage.num_ring};
        in += stage.num_ring * sizeof(RingBinding);
        const auto* words = reinterpret_cast<const u32*>(in);
        Shader::Info::ud_snapshots[i] = {stage.info, words, stage.ud_size, words + stage.ud_size,
                                         stage.flat_size, stage.pgm_base};
        in += AlignPacket((stage.ud_size + stage.flat_size) * sizeof(u32));
    }
    Shader::Info::num_ud_snapshots = packet.num_stages;
    self.num_ring_stages = packet.num_stages;
    const AmdGpu::ComputeProgram* cs = nullptr;
    if (packet.kind == PacketKind::Dispatch || packet.kind == PacketKind::IndirectDispatch) {
        cs = reinterpret_cast<const AmdGpu::ComputeProgram*>(in);
        in += AlignPacket(sizeof(AmdGpu::ComputeProgram));
    }
    const IndirectDraw* indirect = nullptr;
    if (packet.kind == PacketKind::Indirect || packet.kind == PacketKind::IndirectDispatch) {
        indirect = reinterpret_cast<const IndirectDraw*>(in);
        in += AlignPacket(sizeof(IndirectDraw));
    }
    self.packet_vsharps = {reinterpret_cast<const AmdGpu::Buffer*>(in), packet.num_vsharps};
    in += AlignPacket(u32(packet.num_vsharps * sizeof(AmdGpu::Buffer)));
    if (packet.verify) {
        // The resource tables the GPU thread walked must read the same now: else a write
        // still queued here (WriteData, DMA) changed them after that thread read them.
        static u32 flat_reports = 0;
        for (u32 i = 0; i < packet.num_stages && flat_reports < 32; ++i) {
            const auto& snapshot = Shader::Info::ud_snapshots[i];
            const auto& srt = snapshot.info->srt_info;
            // Stages the pipeline selection did not refresh (no user data) keep their tables.
            if (!srt.walker_func || snapshot.flat_size == 0 || snapshot.user_data_size == 0) {
                continue;
            }
            std::vector<u32> flat(snapshot.flat_size);
            std::memcpy(flat.data(), snapshot.user_data,
                        std::min(snapshot.user_data_size, snapshot.flat_size) * sizeof(u32));
            // Pointers in the tables may be stale by now: a fault only skips the check.
            sigjmp_buf recover;
            if (sigsetjmp(recover, 0)) {
                runtime_fault_recover = nullptr;
                continue;
            }
            runtime_fault_recover = &recover;
            srt.walker_func(snapshot.user_data, flat.data());
            runtime_fault_recover = nullptr;
            if (std::memcmp(flat.data(), snapshot.flat, snapshot.flat_size * sizeof(u32)) != 0) {
                u32 first = 0, count = 0;
                for (u32 w = 0; w < snapshot.flat_size; ++w) {
                    if (flat[w] != snapshot.flat[w]) {
                        first = count++ ? first : w;
                    }
                }
                std::printf("Draw pipe: resource tables of shader %016llx changed after the GPU "
                            "thread read them (%u of %u words, first %u: %#x -> %#x, user data "
                            "%u words)\n",
                            static_cast<unsigned long long>(snapshot.info->pgm_hash), count,
                            snapshot.flat_size, first, snapshot.flat[first], flat[first],
                            snapshot.user_data_size);
                ++flat_reports;
            }
        }
        const auto* live = reinterpret_cast<const AmdGpu::Regs*>(in);
        in += sizeof(AmdGpu::Regs);
        static u32 reports = 0;
        for (u32 block = 0; block < AmdGpu::RegDirty::NumBlocks && reports < 32; ++block) {
            const u32 at = block * AmdGpu::RegDirty::BlockWords;
            if (std::memcmp(regs.reg_array.data() + at, live->reg_array.data() + at,
                            AmdGpu::RegDirty::BlockWords * sizeof(u32)) != 0) {
                for (u32 w = at; w < at + AmdGpu::RegDirty::BlockWords; ++w) {
                    if (regs.reg_array[w] != live->reg_array[w]) {
                        std::printf("Draw pipe: register copy differs at word %#x (%#x vs %#x)\n",
                                    w, regs.reg_array[w], live->reg_array[w]);
                        ++reports;
                        break;
                    }
                }
            }
        }
    }
    ASSERT(static_cast<u32>(in - data) == size);
    stage_regs = &regs;
    self.pipe_cb_extent = packet.cb_extent;
    self.pipe_db_extent = packet.db_extent;
    if (packet.kind == PacketKind::Special) {
        // A draw FilterDraw handles (fast clear elimination, resolve, depth copy, skip).
        FrameCapture::Poll();
        self.scheduler.PopPendingOperations();
        self.FilterDraw();
    } else if (cs) {
        stage_cs = cs;
        const auto* pipeline = static_cast<const ComputePipeline*>(packet.pipeline);
        if (indirect) {
            self.DispatchIndirectRecord(pipeline, indirect->args, indirect->stride);
        } else {
            self.DispatchRecord(pipeline);
        }
        stage_cs = nullptr;
    } else if (indirect) {
        self.DrawIndirectRecord(static_cast<const GraphicsPipeline*>(packet.pipeline),
                                packet.is_indexed, *indirect);
    } else {
        self.DrawRecord(static_cast<const GraphicsPipeline*>(packet.pipeline), packet.prepared,
                        packet.is_indexed, packet.index_offset);
    }
    Shader::Info::num_ud_snapshots = 0;
    self.num_ring_stages = 0;
    self.packet_vsharps = {};
    if (self.constant_ring) {
        self.constant_ring->Stamp(packet.ring_end);
    }
}

void Rasterizer::PrintPipeStats() {
    static const bool stats = std::getenv("BB_FRAME_STATS") != nullptr;
    if (!stats || (draw_pipe->packets & 1023) != 0) {
        return;
    }
    static auto window = std::chrono::steady_clock::now();
    static u64 last_packets = 0, last_drains = 0, last_drain_cycles = 0, last_busy = 0;
    static u64 last_tsc = BbCpu::Cycles();
    const auto now = std::chrono::steady_clock::now();
    const double seconds = std::chrono::duration<double>(now - window).count();
    if (seconds < 5.0) {
        return;
    }
    const u64 tsc = BbCpu::Cycles();
    const double cycles = double(tsc - last_tsc);
    const u64 busy = draw_pipe->busy_cycles.load(std::memory_order_relaxed);
    std::printf("Draw pipe: %.0f draws/s pipelined, %.0f drains/s that waited, stage A waited "
                "%.1f%%, stage B busy %.1f%%\n",
                (draw_pipe->packets - last_packets) / seconds,
                (draw_pipe->drains - last_drains) / seconds,
                100.0 * (draw_pipe->drain_cycles - last_drain_cycles) / cycles,
                100.0 * (busy - last_busy) / cycles);
    std::printf("  drains by reason/s:");
    for (u32 r = 0; r < DrawPipe::NumReasons; ++r) {
        if (const u64 n = draw_pipe->drains_by_reason[r]) {
            static constexpr const char* names[] = {"ConstRam", "commands", "compute",
                                                    "submission end", "draw", "rasterizer"};
            const double share = 100.0 * draw_pipe->cycles_by_reason[r] / cycles;
            draw_pipe->cycles_by_reason[r] = 0;
            if (r < 256) {
                std::printf(" %s=%.0f (%.1f%%)",
                            magic_enum::enum_name(AmdGpu::PM4ItOpcode(r)).data(), n / seconds,
                            share);
            } else {
                std::printf(" %s=%.0f (%.1f%%)", names[r - 256], n / seconds, share);
            }
        }
    }
    if (constram_waits_skipped) {
        std::printf(" ConstRam not waited=%.0f", constram_waits_skipped / seconds);
        constram_waits_skipped = 0;
    }
    if (BbSections::Enabled()) {
        static std::array<u64, BbSections::Count> last_sections{};
        const double packets = double(draw_pipe->packets - last_packets);
        const double tsc_hz = cycles / seconds;
        std::printf("\n  stage B us per packet:");
        for (u32 s = 0; s < BbSections::Count; ++s) {
            const u64 now_cycles = BbSections::cycles[s].load(std::memory_order_relaxed);
            if (packets > 0) {
                std::printf(" %s %.2f", BbSections::Names[s],
                            1e6 * double(now_cycles - last_sections[s]) / tsc_hz / packets);
            }
            last_sections[s] = now_cycles;
        }
        // Racy reads of stage B's counters: diagnostics only.
        std::printf("\n  stage B tasks (us per frame-second, count/s):");
        static std::array<u64, TaskKinds> last_task_cycles{}, last_task_counts{};
        for (std::size_t k = 0; k < TaskKinds && task_kinds[k]; ++k) {
            Dl_info info{};
            dladdr(task_kinds[k], &info);
            char name[32];
            std::snprintf(name, sizeof(name), "+0x%llx",
                          (unsigned long long)(reinterpret_cast<u64>(task_kinds[k]) -
                                               reinterpret_cast<u64>(info.dli_fbase)));
            const u64 c = task_cycles[k], n = task_counts[k];
            std::printf(" [%s %.0f us/s %.0f/s]", name,
                        1e6 * double(c - last_task_cycles[k]) / tsc_hz / seconds,
                        double(n - last_task_counts[k]) / seconds);
            last_task_cycles[k] = c;
            last_task_counts[k] = n;
        }
    }
    std::printf("\n  stage A waits over 0.5%%:");
    for (const auto& [function, lines] : drain_sites) {
        for (const auto& [line, waited] : lines) {
            if (waited * 200 > cycles) {
                std::printf(" %s:%u %.1f%%", function, line, 100.0 * waited / cycles);
            }
        }
    }
    std::printf("\n");
    drain_sites.clear();
    draw_pipe->drains_by_reason = {};
    window = now;
    last_tsc = tsc;
    last_packets = draw_pipe->packets;
    last_drains = draw_pipe->drains;
    last_drain_cycles = draw_pipe->drain_cycles;
    last_busy = busy;
}

bool Rasterizer::FilterDrawPasses() const {
    // FilterDraw's checks without its side effects: false when it would skip the draw or run
    // a pass of its own (fast clear elimination, resolve, depth/stencil copy).
    const auto& regs = Regs();
    using Mode = AmdGpu::ColorControl::OperationMode;
    const auto mode = regs.color_control.mode;
    if (mode == Mode::EliminateFastClear || mode == Mode::FmaskDecompress ||
        mode == Mode::Resolve || regs.primitive_type == AmdGpu::PrimitiveType::None) {
        return false;
    }
    const bool depth_copy =
        regs.depth_render_override.force_z_dirty && regs.depth_render_override.force_z_valid &&
        regs.depth_buffer.DepthValid() && regs.depth_buffer.DepthWriteValid() &&
        regs.depth_buffer.DepthAddress() != regs.depth_buffer.DepthWriteAddress();
    const bool stencil_copy =
        regs.depth_render_override.force_stencil_dirty &&
        regs.depth_render_override.force_stencil_valid && regs.depth_buffer.StencilValid() &&
        regs.depth_buffer.StencilWriteValid() &&
        regs.depth_buffer.StencilAddress() != regs.depth_buffer.StencilWriteAddress();
    return !(mode == Mode::Disable && (depth_copy || stencil_copy));
}

void Rasterizer::Draw(bool is_indexed, u32 index_offset, const PreparedDraw* prepared) {
    RENDERER_TRACE;
    BbStats::draws.fetch_add(1, std::memory_order_relaxed);

    // bbport: with the draw pipeline this thread only selects the pipeline and hands the draw
    // to the recording thread (DrawRecord there); draws FilterDraw handles itself run here.
    const bool pipelined = UseDrawPipe();
    if (pipelined && !FilterDrawPasses() &&
        !BbToggle::Disabled(BbToggle::PipelinedMemoryWrites)) {
        PostDraw(nullptr, nullptr, false, 0);
        return;
    }
    if (!pipelined || !FilterDrawPasses()) {
        DrainDrawPipe(DrawPipe::ReasonDraw);
        FrameCapture::Poll();
        scheduler.PopPendingOperations();
        if (!FilterDraw()) {
            return;
        }
    }
    const GraphicsPipeline* pipeline = pipeline_cache.GetGraphicsPipeline({}, prepared);
    if (!pipelined) {
        // BB_PIPELINE_MEMO: no recording thread, so no PostDraw takes the blocks; the remembered
        // selection does. If the draw pipe is turned on later, its first PostDraw starts from a
        // full register copy.
        pipeline_cache.NoteRegsSent(liverpool->pipe_dirty);
        liverpool->pipe_dirty.Clear();
        pipe_synced = false;
    }
    const PreparedDraw* used_prepared = pipeline_cache.UsedPrepared();
    if (prepared) {
        draw_prep->Count(pipeline != nullptr &&
                         prepared->state.load(std::memory_order_acquire) == PreparedDraw::Ready &&
                         prepared->reg_checksum == liverpool->gfx_reg_checksum);
    }
    if (!pipeline) {
        return;
    }
    if (pipelined && FilterDrawPasses()) {
        PostDraw(pipeline, used_prepared, is_indexed, index_offset);
        return;
    }
    DrawRecord(pipeline, used_prepared, is_indexed, index_offset);
}

// bbport BB_SKIP_PS / BB_SKIP_PS_FILE (bb_skip_ps.h, diagnostics): whether this shader's draws
// are left out. Draw recording thread.
static bool SkippedShader(const Shader::Info* fragment) {
    static const char* const file = std::getenv("BB_SKIP_PS_FILE");
    static std::vector<uint64_t> list = [] {
        const char* env = std::getenv("BB_SKIP_PS");
        return BbSkipPs::Parse(env ? env : "");
    }();
    if (file) {
        static std::chrono::steady_clock::time_point next{};
        static u32 draws = 0;
        if (!(++draws & 63) && std::chrono::steady_clock::now() >= next) {
            next = std::chrono::steady_clock::now() + std::chrono::seconds(1);
            std::string text;
            if (FILE* f = std::fopen(file, "r")) {
                char buffer[1024];
                const size_t n = std::fread(buffer, 1, sizeof(buffer), f);
                std::fclose(f);
                text.assign(buffer, n);
            }
            if (auto now = BbSkipPs::Parse(text); now != list) {
                list = std::move(now);
                std::printf("Skip ps: %zu shaders' draws are left out\n", list.size());
            }
        }
    }
    return fragment && !list.empty() && std::ranges::find(list, fragment->pgm_hash) != list.end();
}

void Rasterizer::DrawRecord(const GraphicsPipeline* pipeline, const PreparedDraw* used_prepared,
                            bool is_indexed, u32 index_offset) {
    BB_SECTION(DrawRecord);
    buffer_cache.NewPacket();
    const VideoCore::BufferCache::PacketWrites packet_writes{buffer_cache}; // PORT-PAD3
    if (SkippedShader(pipeline->GetStages()[u32(Shader::SwStage::Fragment)])) [[unlikely]] {
        return;
    }
    if (hidden_cull && HiddenCull::On() && GameTargets(pipeline->GetGraphicsKey()) < 4) {
        hidden_cull->GBufferDone(); // bbport BB_HIDDEN_CULL: the depth's picture
    }
    if (DrawPipe::OnStageB()) {
        FrameCapture::Poll();
        scheduler.PopPendingOperations();
    }
    // bbport (BB_PREUPLOAD): once a frame, guest GPU memory the CPU wrote and then left alone is
    // uploaded ahead of its use, BB_PREUPLOAD_MB (16) at most per frame.
    if (const u32 frame = BbStats::frame_number.load(std::memory_order_relaxed);
        frame != preupload_frame) {
        preupload_frame = frame;
        if (HangStress::On()) [[unlikely]] {
            if (!hang_stress) {
                hang_stress = std::make_unique<HangStress>(instance, scheduler);
            }
            hang_stress->Frame();
        }
        BB_SECTION(Preupload);
        static const u64 budget = [] {
            const char* env = std::getenv("BB_PREUPLOAD_MB");
            return (env ? std::strtoull(env, nullptr, 10) : 16ull) << 20;
        }();
        buffer_cache.Preupload(budget);
    }
    // bbport BB_SCENE_DEBUG=<file>: once the file exists, one whole frame (flip to flip) names
    // each scene pass, native read and proxy resolve.
    // graphics.state diagnose=1 names one frame too, about 5 s after it was written.
    static const char* const scene_debug = std::getenv("BB_SCENE_DEBUG");
    static u32 diagnose_in = 0;
    static bool diagnosed = false;
    const bool diagnose = BbLive::diagnose.load(std::memory_order_relaxed) != 0;
    if (scene_debug || diagnose || diagnosed) {
        static u32 debug_seen = ~0u;
        if (const u32 frame = BbStats::frame_number.load(std::memory_order_relaxed);
            frame != debug_seen) {
            debug_seen = frame;
            if (diagnose && !diagnosed) diagnose_in = 100;
            diagnosed = diagnose;
            scene_debug_frame = (scene_debug && std::remove(scene_debug) == 0) || (diagnose_in && --diagnose_in == 0);
            scene_targets->debug = scene_debug_frame;
        }
    }
    const auto& regs = Regs();
    if (nan_scan) [[unlikely]] {
        nan_scan->OnDraw(regs.color_buffers[0] &&
                         FrameCapture::IsDisplayBuffer(regs.color_buffers[0].Address()));
    }
    // bbport: the pass copying a finished frame to a display buffer; the previous draw's
    // target is that frame.
    if (camera_motion->Enabled() && regs.color_buffers[0] &&
        FrameCapture::IsDisplayBuffer(regs.color_buffers[0].Address())) {
        scene_started = false;
        // bbport: proxies of targets the texture cache evicted, about once a second (upstream
        // bloodborne_pc 0.6: they were never dropped).
        static u64 last_cleanup_frame = 0;
        if (const u64 frame = BbStats::frame_number.load(std::memory_order_relaxed);
            frame - last_cleanup_frame >= 60) {
            last_cleanup_frame = frame;
            scene_targets->CleanupStaleEntries();
        }
        upscaler->OnDisplayPassStart(); // bbport: a scaled frame without UI (cinematics)
        camera_motion->OnDisplayPass(cb_descs[0].first);
        if (!title_upscaler && upscaler->OnFrameStart()) {
            object_motion->InvalidateHistory();
            camera_motion->InvalidateHistory();
        }
        camera_motion->SetJitter(upscaler->Jitter());
        if (!title_upscaler) { // a title's frame starts below, once
            object_motion->OnFrameStart();
        }
        NoteFrameStart();
    }
    if (title_upscaler) {
        // The first draw elsewhere after draws into a display buffer starts the next frame.
        const bool display = regs.color_buffers[0] &&
                             FrameCapture::IsDisplayBuffer(regs.color_buffers[0].Address());
        if (!display && title_display) {
            if (object_motion->Enabled()) {
                object_motion->OnFrameStart();
                title_upscaler->NoteObjectMotion(title_moving, title_drawn);
                title_moving = title_drawn = 0;
            }
            title_upscaler->OnFrameStart();
            if (world_layer) world_layer->FrameStart(); // PORT-PAD3
            scene_started = false;
        }
        title_display = display;
    }
    // bbport "Effects" (bb_effects.h): the game's anti-aliasing left out. The edges are read by the
    // weights' program alone; the weights are cleared, never left as they were.
    bool zero_weights = false;
    if (const int level = Effects::SmaaLevel(); level != Effects::Full || !Effects::SmaaNow()) [[unlikely]] {
        if (title_upscaler && Effects::LeaveOutSmaa(level, title_upscaler->UpscaledFromSmaller(),
                                                    title_upscaler->Off(), Effects::SmaaNow())) {
            const auto* fragment = pipeline->GetStages()[u32(Shader::SwStage::Fragment)];
            const u64 hash = fragment ? fragment->pgm_hash : 0;
            if (hash == Scene::MetaphorScene::SmaaPixel[0]) {
                return;
            }
            zero_weights = hash == Scene::MetaphorScene::SmaaPixel[1] &&
                           pipeline->GetGraphicsKey().num_color_attachments == 1;
        }
    }
    // bbport BB_SHADOW_CULL: before anything is bound for the draw.
    bool shadow_checked = false;
    if (MeshLod::ShadowCullOn() && mesh_lod &&
        ShadowCaster(pipeline, is_indexed, index_offset, shadow_checked)) {
        return;
    }
    bind_prepared = used_prepared;
    motion_draw = pipeline->GetGraphicsKey().motion_vectors == 1;
    motion_geometry = 0;

    PrepareRenderState(pipeline);
    SubmitAtNewTargets(pipeline);
    submit_pace.Draw(regs.num_indices, regs.num_instances.NumInstances());
    if (title_upscaler) {
        TitleDraw(pipeline, regs.num_indices, regs.num_instances.NumInstances(), is_indexed, index_offset);
    }
    if (upscaler->Enabled() && std::popcount(pipeline->GetGraphicsKey().mrt_mask) == 1) {
        const auto& viewport = Regs().viewports[0];
        upscaler->OnDraw(pipeline->GetStage(Shader::SwStage::Vertex).pgm_hash,
                         cb_descs[0].first, db_desc.first,
                         UiComposition::NativeViewport(viewport.xscale * 2, viewport.yscale * 2));
    }
    const PreparedDraw* draw_prepared = bind_prepared;
    // bbport: vertex and index buffers are resolved while the helper binds textures (their
    // commands are recorded after BeginRendering, as before).
    draw_inputs = {pipeline, draw_prepared, index_offset, is_indexed, true, false};
    const bool bound = BindResources(pipeline);
    bind_prepared = nullptr; // indirect draws and dispatches bind without prepared sharps
    const bool inputs_resolved = draw_inputs.resolved;
    draw_inputs.pending = false;
    if (!bound) {
        return;
    }
    // bbport BB_SOFT_HALF: a soft draw of a run goes into the half-size target (vk_soft_half.h). While the
    // run's pass is running, the full-size pass it stands in for is not begun again for the next one.
    bool soft = false;
    if (soft_half) {
        const auto& regs = Regs();
        const u64 index_size =
            regs.index_buffer_type.index_type == AmdGpu::IndexType::Index16 ? 2 : 4;
        soft = !IntoWorld(pipeline->GetGraphicsKey()) && soft_half->Decide(
            {.pipeline = *pipeline,
             .regs = regs,
             .color = cb_descs[0].first,
             .depth = db_desc.first,
             .index_address = is_indexed ? regs.index_base_address.Address<VAddr>() +
                                               index_offset * index_size
                                         : 0,
             .elements = regs.num_indices,
             .instances = regs.num_instances.NumInstances(),
             .first_vertex = GetDrawOffsets(regs, pipeline->GetStage(Shader::SwStage::Vertex),
                                            pipeline->GetFetchShader())
                                 .first,
             .plain = !OcclusionTranslated() && !FrameCapture::Active(),
             .read = &Rasterizer::ReadGuestWords,
             .context = this});
        if (!soft) {
            soft_half->Close();
        }
    }
    RenderState state;
    if (soft && soft_half->Open()) {
        state = soft_begin.state;
        push_data.scene_size = soft_begin.scene_size;
        target_scale = soft_begin.target_scale;
        ui_placement = soft_begin.ui_placement;
        attachment_feedback_loop = false;
    } else {
        direct_draw = {is_indexed, index_offset};
        state = BeginRendering(pipeline);
        direct_draw.reset();
        if (soft) {
            soft_begin = {true, {}, state, push_data.scene_size, target_scale, ui_placement};
        }
    }

    UiLog(pipeline, is_indexed, index_offset, state.width, state.height); // PORT-PAD3 BB_UI_LOG
    if (!inputs_resolved) {
        ResolveVertexBuffers(pipeline, draw_prepared);
        if (is_indexed) {
            ResolveIndexBuffer(index_offset);
        }
    }
    // bbport BB_BUTTON_LEGEND: for any other draw one or two comparisons.
    const bool prompt =
        is_indexed && BbLegend::MaybePrompt(regs.num_indices) &&
        LegendPrompt(pipeline, index_offset,
                     GetDrawOffsets(regs, pipeline->GetStage(Shader::SwStage::Vertex),
                                    pipeline->GetFetchShader())
                         .first);
    // bbport BB_DRAW_SORT: the draw's commands are held back, or all held ones go out first.
    sort_extent = {};
    bool sorting = false;
    if (MeshLod::DrawSort()) {
        ReportDrawSort();
        sorting = SortEligible(pipeline, state) && scheduler.SortBegin();
        if (!sorting) {
            scheduler.FlushSort();
        }
    }
    EmitVertexBuffers();
    cluster_ranges.clear(); // bbport BB_CLUSTER_CULL
    bool culled = false; // bbport BB_VIEW_CULL
    if (is_indexed && !title_is_bloodborne()) {
        WatchTransform(pipeline, index_offset);
    }
    const u32 simpler_count =
        mesh_lod && is_indexed && !prompt ? SimplerIndices(pipeline, state, index_offset, culled) : 0;
    if (is_indexed) {
        EmitIndexBuffer();
    }

    if (needs_barrier) {
        runtime.FlushBarriers();
    }

    // bbport: screen-space (clip disabled) draws into the upscaler's output-size images.
    UiEdgeStretch(pipeline);
    UiSqueeze(pipeline, is_indexed, index_offset);
    push_data.xscale *= target_scale[0];
    push_data.xoffset *= target_scale[0];
    push_data.yscale *= target_scale[1];
    push_data.yoffset *= target_scale[1];
    if (motion_draw && motion_geometry) {
        BB_SECTION(Motion);
        const auto& vs = pipeline->GetStage(Shader::SwStage::Vertex);
        const auto [base_vertex, first_instance] =
            GetDrawOffsets(regs, vs, pipeline->GetFetchShader());
        const u32 index_size =
            regs.index_buffer_type.index_type == AmdGpu::IndexType::Index16 ? 2u : 4u;
        const VAddr index_address = is_indexed
            ? regs.index_base_address.Address<VAddr>() + u64(index_offset) * index_size : 0;
        // Without a character-size skeleton the draw is gated on its bone palette changing
        // since last frame (model constants follow the camera, the palette does not). The
        // check comes first: most gated draws are static world pieces with long index lists.
        static const bool all_motion = [] {
            const char* value = std::getenv("BB_OBJECT_MOTION_ALL");
            return value && value[0] == '1';
        }();
        // Instanced draws (foliage) hash their per-instance matrices into the draw's identity and
        // every draw anchors its object by the first bone's translation (Motion::Draw, Anchor).
        // BB_MOTION_INSTANCE_HASH=0 (diagnostics): neither, the matching of before.
        static const bool instance_hash = [] {
            const char* value = std::getenv("BB_MOTION_INSTANCE_HASH");
            return !value || value[0] != '0';
        }();
        const u32 instances = regs.num_instances.NumInstances();
        const bool title_motion = title_upscaler != nullptr;
        bool gated = !all_motion && !title_motion;
        u64 palette = 0, instance_data = 0;
        Motion::Anchor anchor{};
        for (const auto& resource : vs.buffers) {
            if (resource.IsSpecial()) continue;
            const auto buffer = resource.GetSharp(vs);
            const u32 size = buffer.GetSize();
            if (!buffer.Valid() || buffer.GetStride() != 16) continue;
            const auto role = Motion::ClassifyBuffer(size);
            if (role == Motion::BufferRole::Other) continue;
            const VAddr address = buffer.base_address;
            if (!memory->IsValidGpuMapping(address, 0) ||
                memory->ClampRangeSize(address, size) != size) {
                gated &= role != Motion::BufferRole::Skeleton;
                continue;
            }
            const void* data = reinterpret_cast<const void*>(address);
            if (instance_hash && !anchor.valid) {
                const float* bone = static_cast<const float*>(data);
                anchor = {bone[3], bone[7], bone[11], true};
            }
            // The instances' 3x4 world matrices (a 48-byte stride buffer) up to the instance count;
            // past them and in the other buffers the game leaves per-frame data.
            if (instance_hash && instances > 1 && size % 48 == 0) {
                instance_data = XXH3_64bits_withSeed(data, std::min<u64>(size, u64(instances) * 48),
                                                     instance_data | 1);
            }
            if (role == Motion::BufferRole::Skeleton) {
                gated = false;
            } else if (gated) {
                palette = XXH3_64bits_withSeed(data, size, palette);
            }
        }
        push_data.motion_param = 0;
        // PORT-PAD3: the anchor is Bloodborne's: its bone palettes by their sizes, half a unit a frame in metres. In
        // another title those buffers are other things, and an object may go several units (centimetres) a frame:
        // such a one lost its history. BB_OBJECT_MOTION_MATCH, bits (0, as before, by default): 1 no anchor, 2 the
        // vertex buffers' addresses are left out of a draw's identity (its index buffer and its turn remain).
        static const int title_match = [] {
            const char* env = std::getenv("BB_OBJECT_MOTION_MATCH");
            return env ? std::atoi(env) : 0;
        }();
        if (title_motion && (title_match & 1)) anchor = {};
        const u64 geometry = title_motion && (title_match & 2) ? 1 : motion_geometry;
        // A title: a draw moves by itself when the chip wrote its vertices (compute skinning) or
        // the matrix at s4 (local to world) is not last frame's.
        bool title_moves = false;
        if (title_motion) {
            ++title_drawn;
            const auto& fetch = pipeline->GetFetchShader();
            if (fetch && !fetch->attributes.empty()) {
                const auto vertices = fetch->attributes[0].GetSharp(vs);
                title_moves = vertices.base_address != 0 &&
                              buffer_cache.IsRegionGpuModified(vertices.base_address,
                                                               vertices.GetSize());
            }
            AmdGpu::Buffer constants{};
            std::array<u32, 16> world{};
            bool read = false;
            if (vs.UserData().size() >= 8) {
                std::memcpy(&constants, vs.UserData().data() + 4, sizeof(constants));
                read = constants.GetSize() >= 64 &&
                       ReadGuestWords(this, constants.base_address, world.data(), 16);
            }
            title_moves = object_motion->TitleMoves({.shader = vs.pgm_hash,
                                                     .geometry = geometry,
                                                     .indices = index_address,
                                                     .index_count = regs.num_indices,
                                                     .instances = instances,
                                                     .first_instance = first_instance},
                                                    read ? &world : nullptr, title_moves, anchor,
                                                    motion_geometry);
            title_moving += title_moves;
        }
        if (title_motion ? title_moves : !gated || object_motion->Moving({.shader = vs.pgm_hash,
                                             .geometry = geometry,
                                             .indices = index_address,
                                             .index_count = regs.num_indices,
                                             .instances = instances,
                                             .first_instance = first_instance},
                                            palette, anchor)) {
            Motion::VertexRange range{base_vertex, regs.num_indices};
            u64 topology = 0;
            if (is_indexed) {
                range = {};
                const u64 bytes = u64(regs.num_indices) * index_size;
                if (index_address && memory->IsValidGpuMapping(index_address, 0) &&
                    memory->ClampRangeSize(index_address, bytes) == bytes) {
                    const bool restart = regs.enable_primitive_restart != 0;
                    const u32 count = regs.num_indices;
                    const auto scanned = object_motion->IndexRange(
                        {index_address, count, index_size, s32(base_vertex), restart}, [&] {
                            const auto* data = reinterpret_cast<const void*>(index_address);
                            const auto scan_range =
                                index_size == 2
                                    ? Motion::IndexedRange(
                                          std::span(static_cast<const u16*>(data), count),
                                          s32(base_vertex), restart)
                                    : Motion::IndexedRange(
                                          std::span(static_cast<const u32*>(data), count),
                                          s32(base_vertex), restart);
                            return Motion::IndexRangeCache::Result{scan_range,
                                                                   XXH3_64bits(data, bytes)};
                        });
                    range = scanned.range;
                    topology = scanned.topology;
                }
            }
            push_data.motion_param = object_motion->PrepareDraw({
                .shader = vs.pgm_hash,
                .geometry = geometry,
                .indices = index_address,
                .topology = topology,
                .instance_data = instance_data,
                .index_count = regs.num_indices,
                .instances = instances,
                .first_instance = first_instance,
                .vertices = range,
            }, anchor);
        }
    }
    // bbport: jitter geometry drawn with the scene depth, not full-screen passes (a shifted
    // full-screen quad leaves an edge column unwritten).
    draw_jitter = {};
    if (upscaler->Enabled() && db_desc.first && db_desc.first == camera_motion->Depth() &&
        (regs.num_indices > 6 || regs.num_instances.NumInstances() > 1)) {
        draw_jitter = upscaler->Jitter();
    }
    if (title_upscaler) {
        draw_jitter = title_upscaler->Jitter();
    }
    if (soft) {
        soft = !culled && !simpler_count && cluster_ranges.empty() && !sorting &&
               !attachment_feedback_loop && target_scale[0] == 1.0f && target_scale[1] == 1.0f &&
               soft_half->Prepare(state);
        if (soft) {
            state = soft_half->Half();
            target_scale = {soft_half->Scale(), soft_half->Scale()};
            draw_jitter = {draw_jitter[0] * soft_half->Scale(), draw_jitter[1] * soft_half->Scale()};
        } else {
            soft_half->Close();
        }
    }
    u64 sort_dynamic = 0;
    if (sorting) {
        scheduler.SortMark();
        // The whole dynamic state: what the draw sent before this one left is not known.
        scheduler.GetDynamicState().Invalidate();
    }
    UpdateDynamicState(pipeline, is_indexed);
    if (sorting) {
        scheduler.SortMark();
        const auto& dynamic = scheduler.GetDynamicState();
        sort_dynamic = XXH3_64bits(&dynamic, sizeof(dynamic));
    }
    // bbport BB_SKIP_EMPTY_PASS=1: a pass with no attachment whose draw does nothing is not
    // begun (the game has one of 16384 x 16384 before its scene; a suspect of the rare hang).
    static const bool skip_empty = [] {
        const char* env = std::getenv("BB_SKIP_EMPTY_PASS");
        return env && env[0] == '1';
    }();
    const bool empty = skip_empty && state.num_color_attachments == 0 &&
                       !state.depth_stencil_attachment.has_depth &&
                       !state.depth_stencil_attachment.has_stencil &&
                       (culled || DrawHasNoEffect(pipeline, state));
    pass_discard = !soft && !empty && scheduler.WillBeginRendering(state)
                       ? OverwrittenTargets(pipeline, state, is_indexed, index_offset)
                       : 0;
    MarkPass(pipeline, state);
    if (nan_scan) [[unlikely]] {
        NanScanBeforePass(pipeline, state);
    }
    scheduler.SetPassDiscard(pass_discard);
    if (!empty) {
        scheduler.BeginRendering(state);
    }
    if (shadow_target) {
        shadow_epoch = scheduler.BindEpoch();
    }
    // bbport: the push constants after the pass has begun: what starting it records may be a
    // compute dispatch (occlusion results, GPU profiler marks) with push constants of its own,
    // and the driver keeps one set for compute and graphics (RADV, Turnip): a clip-disabled draw
    // then got integers as its viewport transform (single frames shifted by half the screen or in
    // a corner; upstream bloodborne_pc 0.6).
    {
        BB_SECTION(PipelineBind);
        pipeline->BindResources(set_writes, push_data, {image_infos.data(), image_infos.size()},
                                {buffer_infos.data(), buffer_infos.size()});
    }

    const auto& vs_info = pipeline->GetStage(Shader::SwStage::Vertex);
    const auto& fetch_shader = pipeline->GetFetchShader();
    const auto [vertex_offset, instance_offset] = GetDrawOffsets(regs, vs_info, fetch_shader);

    vk::Pipeline handle = pipeline->Handle();
    u32 num_indices = simpler_count ? simpler_count : regs.num_indices;
    const u32 num_instances = regs.num_instances.NumInstances();
    const u32 first_vertex = vertex_offset;
    const u32 first_instance = instance_offset;
    const auto* ps_info = pipeline->GetStages()[u32(Shader::SwStage::Fragment)];
    CountDraw(handle);
    if (PipeStats::On()) [[unlikely]] {
        PipeStats::Draw(*pipeline, scheduler.BindEpoch());
    }
    if (PassProbe::Enabled() && GameTargets(pipeline->GetGraphicsKey()) >= 4)
        [[unlikely]] {
        ProbeDraw(pipeline, num_indices, handle, is_indexed);
    }
    if (!culled) {
        u64 drawn = num_indices;
        if (!cluster_ranges.empty()) {
            drawn = 0;
            for (const auto& range : cluster_ranges) drawn += range.indexCount;
        }
        BbPerf::Add(BbPerf::Indices, drawn * num_instances); // bbport measuring mode
    }
    if (simpler_count && !culled) {
        BbPerf::Add(BbPerf::LodSaved, u64(regs.num_indices - simpler_count) * num_instances);
    }
    Breadcrumbs::Crumb crumb{
        .kind = is_indexed ? Breadcrumbs::Kind::DrawIndexed : Breadcrumbs::Kind::Draw,
        .hash = {vs_info.pgm_hash, ps_info ? ps_info->pgm_hash : 0},
        .program = {vs_info.ProgramBase(), ps_info ? ps_info->ProgramBase() : 0},
        .count = {num_indices, num_instances, 0},
    };
    if (Breadcrumbs::Enabled()) {
        NoteDrawDetail(crumb.draw, index_offset, is_indexed, simpler_count != 0, first_vertex);
    }
    if (GeomStats::On()) [[unlikely]] {
        GeomStats::Get().Draw(regs, *pipeline, is_indexed, index_offset, first_vertex, *memory,
                              buffer_cache);
    }
    const bool records = !culled && !zero_weights && !DrawHasNoEffect(pipeline, state);
    if (soft_census) {
        soft_census->Before(*pipeline, Regs(), cb_descs[0].first, db_desc.first, num_indices,
                            num_instances, !OcclusionTranslated() && !sorting);
    }
    const bool bind = records && !sorting && BindNeeded(handle);
    int hidden_query = -1; // bbport BB_OCCLUSION_STATS
    if (OcclusionStats::On() && records && GameTargets(pipeline->GetGraphicsKey()) >= 4)
        [[unlikely]] {
        if (!occlusion_stats) {
            occlusion_stats = std::make_unique<OcclusionStats>(instance, scheduler);
        }
        u64 drawn = num_indices;
        if (!cluster_ranges.empty()) {
            drawn = 0;
            for (const auto& range : cluster_ranges) drawn += range.indexCount;
        }
        hidden_query = occlusion_stats->Begin(drawn * num_instances, simpler_count != 0);
    }
    if (zero_weights) {
        // What the blend pass reads must say "no edge" everywhere.
        scheduler.Record([width = state.width, height = state.height](vk::CommandBuffer cmdbuf) {
            const vk::ClearAttachment zero{.aspectMask = vk::ImageAspectFlagBits::eColor,
                                           .colorAttachment = 0,
                                           .clearValue = {}};
            const vk::ClearRect all{.rect = {{0, 0}, {width, height}},
                                    .baseArrayLayer = 0,
                                    .layerCount = 1};
            cmdbuf.clearAttachments(zero, all);
        });
    }
    int shadow_query = -1;
    if (shadow_checked && records) [[unlikely]] {
        if (!shadow_check) {
            shadow_check = std::make_unique<OcclusionStats>(instance, scheduler, "ShadowCull verify");
        }
        shadow_query = shadow_check->Begin(num_indices, false);
    }
    if (records && !cluster_ranges.empty()) {
        // bbport: ranges of the game's own index list, in its order.
        const auto ranges = scheduler.RecordData(
            std::span<const vk::MultiDrawIndexedInfoEXT>{cluster_ranges});
        const bool multi = instance.IsMultiDrawSupported();
        scheduler.RecordCrumb(crumb, [=](vk::CommandBuffer cmdbuf) {
            if (bind) {
                cmdbuf.bindPipeline(vk::PipelineBindPoint::eGraphics, handle);
            }
            constexpr size_t Batch = 1024; // the least maxMultiDrawCount
            const s32 offset = s32(first_vertex);
            if (multi) {
                for (size_t at = 0; at < ranges.size(); at += Batch) {
                    cmdbuf.drawMultiIndexedEXT(
                        u32(std::min(Batch, ranges.size() - at)), ranges.data() + at,
                        num_instances, first_instance, sizeof(vk::MultiDrawIndexedInfoEXT),
                        &offset);
                }
            } else {
                for (const auto& range : ranges) {
                    cmdbuf.drawIndexed(range.indexCount, num_instances, range.firstIndex, offset,
                                       first_instance);
                }
            }
        });
    } else if (records) {
        scheduler.RecordCrumb(crumb, [=](vk::CommandBuffer cmdbuf) {
            if (bind) {
                cmdbuf.bindPipeline(vk::PipelineBindPoint::eGraphics, handle);
            }
            if (is_indexed) {
                cmdbuf.drawIndexed(num_indices, num_instances, 0, s32(first_vertex),
                                   first_instance);
            } else {
                cmdbuf.draw(num_indices, num_instances, first_vertex, first_instance);
            }
        });
    }
    if (soft_census) {
        soft_census->After();
    }
    if (world_row_height) { // PORT-PAD3
        if (records) DrawWordBetween(pipeline, is_indexed, num_indices, num_instances, first_vertex, first_instance);
        world_row_height = world_row = 0;
    }
    if (native_fg && native_fg->TakeTint() && records) { // PORT-PAD3: the same draw over black and over white, small
        const auto scale = target_scale;
        const auto jitter = std::exchange(draw_jitter, {});
        for (const bool white : {false, true}) {
            const RenderState small = native_fg->TintTarget(white);
            target_scale = {float(small.width) / 1920.0f, float(small.height) / 1080.0f};
            UpdateDynamicState(pipeline, is_indexed);
            MarkPass(pipeline, small);
            scheduler.BeginRendering(small);
            pipeline->BindResources(set_writes, push_data, {image_infos.data(), image_infos.size()},
                                    {buffer_infos.data(), buffer_infos.size()});
            scheduler.RecordCrumb(crumb, [=](vk::CommandBuffer cmdbuf) {
                cmdbuf.bindPipeline(vk::PipelineBindPoint::eGraphics, handle);
                if (is_indexed) {
                    cmdbuf.drawIndexed(num_indices, num_instances, 0, s32(first_vertex), first_instance);
                } else {
                    cmdbuf.draw(num_indices, num_instances, first_vertex, first_instance);
                }
            });
        }
        target_scale = scale;
        draw_jitter = jitter;
    }
    if (hidden_query >= 0) {
        occlusion_stats->End(hidden_query);
    }
    if (shadow_query >= 0) {
        shadow_check->End(shadow_query);
    }
    if (soft) {
        soft_half->Drawn();
    }
    if (FrameCapture::Active()) {
        const auto* ps = pipeline->GetStages()[u32(Shader::SwStage::Fragment)];
        FrameCapture::Draw(vs_info.pgm_hash, ps ? ps->pgm_hash : 0, num_indices, num_instances);
        // A draw that blends, or writes more than one target: every target's state.
        const auto& key = pipeline->GetGraphicsKey();
        bool blends = false;
        for (u32 i = 0; i < key.num_color_attachments; ++i) {
            blends |= regs.color_buffers[i] && regs.blend_control[i].enable;
        }
        if (blends || key.num_color_attachments > 1) {
            std::string note = fmt::format(
                "\n  draw ps {:08x} vs {:08x} idx {}: z {}{} mrt_mask {:x} shader_mask {:x}",
                ps ? ps->pgm_hash : 0, vs_info.pgm_hash, num_indices,
                u32(regs.depth_control.depth_enable), u32(regs.depth_control.depth_write_enable),
                key.mrt_mask, u32(regs.color_shader_mask.raw));
            for (u32 i = 0; i < key.num_color_attachments; ++i) {
                const auto& cb = regs.color_buffers[i];
                const auto& bc = regs.blend_control[i];
                if (!cb) {
                    note += fmt::format("\n    [{}] none", i);
                    continue;
                }
                note += fmt::format(
                    "\n    [{}] {:#x} format {} number {} swap {} export {} write {:x} blend {}: color "
                    "{} {} func {}, alpha {} {} func {} separate {}",
                    i, cb.Address(), u32(key.color_buffers[i].data_format),
                    u32(key.color_buffers[i].num_format), u32(cb.info.comp_swap),
                    u32(key.color_buffers[i].export_format), u32(VkFlags(key.write_masks[i])),
                    u32(bc.enable), u32(bc.color_src_factor), u32(bc.color_dst_factor),
                    u32(bc.color_func), u32(bc.alpha_src_factor), u32(bc.alpha_dst_factor),
                    u32(bc.alpha_func), u32(bc.separate_alpha_blend));
            }
            FrameCapture::Note(note.c_str());
        }
    }
    DebugState.IncDrawCall();
    if (nan_scan) [[unlikely]] {
        NanScanAfterDraw(pipeline, state);
    }

    if (sorting) {
        scheduler.SortMark(); // the draw
        scheduler.Record([handle](vk::CommandBuffer cmdbuf) {
            cmdbuf.bindPipeline(vk::PipelineBindPoint::eGraphics, handle);
        });
        scheduler.SortMark(); // the bind
        const auto& key = pipeline->GetGraphicsKey();
        const auto& dynamic = scheduler.GetDynamicState();
        // What two draws must share to be ordered by depth alone: the channels written, the
        // depth and stencil rules and the viewport.
        struct {
            u32 mrt, depth, stencil_mask[2], stencil_op[2];
            std::array<vk::ColorComponentFlags, AmdGpu::NUM_COLOR_BUFFERS> write_masks;
        } rules{};
        rules.mrt = key.mrt_mask;
        rules.depth = u32(dynamic.depth_test_enabled) | u32(dynamic.depth_write_enabled) << 1 |
                      u32(dynamic.depth_compare_op) << 2;
        if (dynamic.stencil_test_enabled) {
            rules.stencil_mask[0] = dynamic.stencil_front_write_mask;
            rules.stencil_mask[1] = dynamic.stencil_back_write_mask;
            rules.stencil_op[0] = u32(dynamic.stencil_front_ops.pass_op) + 1;
            rules.stencil_op[1] = u32(dynamic.stencil_back_ops.pass_op) + 1;
        }
        rules.write_masks = key.write_masks;
        const u64 view = dynamic.viewports.empty()
                             ? 0
                             : XXH3_64bits(dynamic.viewports.data(), sizeof(vk::Viewport));
        // A shader reading what the pass writes sees the order.
        if (dynamic.feedback_loop_enabled) sort_extent.known = false;
        scheduler.SortEnd({.pipeline = u64(VkPipeline(handle)),
                           .signature = XXH3_64bits(&rules, sizeof(rules)),
                           .extent = sort_extent,
                           .view = view},
                          sort_dynamic);
    }

    BB_SECTION(Kick);
    ResetBindings(false);
    scheduler.KickRecording();
}

bool Rasterizer::SortEligible(const GraphicsPipeline* pipeline, const RenderState& state) {
    const auto& key = pipeline->GetGraphicsKey();
    if (GameTargets(key) < 4) {
        return false; // only the G-buffer (not counted)
    }
    const auto bar = [&](SortBar why) {
        ++sort_bars[size_t(why)];
        return false;
    };
    const bool proven = MeshLod::DrawSort() == 1;
    scheduler.sort_proven = proven;
    const auto& regs = Regs();
    if (needs_barrier) return bar(SortBar::Barrier);
    if (scheduler.WillBeginRendering(state) || nan_scan) return bar(SortBar::Other);
    for (const auto* info : pipeline->GetStages()) {
        if (!info) continue;
        if (info->uses_dma ||
            std::ranges::any_of(info->buffers, [](const auto& b) { return b.is_written; }) ||
            std::ranges::any_of(info->images,
                                [](const auto& i) { return i.is_written || i.is_atomic; })) {
            return bar(SortBar::Writes);
        }
    }
    using Factor = AmdGpu::BlendControl::BlendFactor;
    for (u32 cb = 0; cb < state.num_color_attachments; ++cb) {
        const auto& blend = key.blend_controls[cb];
        if (blend.enable &&
            (blend.color_dst_factor != Factor::Zero ||
             (proven && (blend.color_src_factor != Factor::One ||
                         blend.color_func != AmdGpu::BlendControl::BlendFunc::Add ||
                         blend.separate_alpha_blend)))) {
            return bar(SortBar::Blend);
        }
    }
    if (!proven) return true; // BB_DRAW_SORT=unsafe: no more is asked
    // Held all the same, as a draw nothing passes: counted.
    if (!sort_extent.known) ++sort_bars[size_t(SortBar::Unproven)];
    if (key.logic_op != AmdGpu::ColorControl::LogicOp::Copy) return bar(SortBar::Blend);
    if (regs.polygon_control.NeedsBias()) return bar(SortBar::Bias);
    const auto* ps = pipeline->GetStages()[u32(Shader::SwStage::Fragment)];
    if (ps && (!ps->covers_pixels || ps->stores.GetAny(Shader::IR::Attribute::Depth))) {
        return bar(SortBar::Discard);
    }
    const auto& depth = regs.depth_control;
    using Compare = AmdGpu::CompareFunc;
    const auto func = depth.depth_func;
    const bool nearest = depth.depth_write_enable &&
                         (func == Compare::Less || func == Compare::LessEqual ||
                          func == Compare::Greater || func == Compare::GreaterEqual);
    if (!db_desc.first || !depth.depth_enable || depth.depth_bounds_enable ||
        regs.depth_render_control.depth_clear_enable || !(nearest || func == Compare::Equal)) {
        return bar(SortBar::Depth);
    }
    if (depth.stencil_enable && regs.depth_buffer.StencilValid()) {
        // Order does not show where the test always passes and only a passing pixel writes:
        // the nearest draw leaves its value.
        const auto& stencil = regs.stencil_control;
        using Op = AmdGpu::StencilFunc;
        const auto plain = [](Compare compare, Op fail, Op zfail, Op zpass) {
            return compare == Compare::Always && fail == Op::Keep && zfail == Op::Keep &&
                   (zpass == Op::Keep || zpass == Op::ReplaceTest || zpass == Op::ReplaceOp ||
                    zpass == Op::Zero || zpass == Op::Ones);
        };
        if (!plain(depth.stencil_ref_func, stencil.stencil_fail_front,
                   stencil.stencil_zfail_front, stencil.stencil_zpass_front) ||
            (depth.backface_enable &&
             !plain(depth.stencil_bf_func, stencil.stencil_fail_back, stencil.stencil_zfail_back,
                    stencil.stencil_zpass_back))) {
            return bar(SortBar::Stencil);
        }
    }
    return true;
}

void Rasterizer::ReportDrawSort() {
    if (!PipeStats::On()) return;
    const u64 frame = BbStats::frame_number.load(std::memory_order_relaxed);
    if (!sort_report_frame) sort_report_frame = frame;
    static auto last = std::chrono::steady_clock::now();
    const auto now = std::chrono::steady_clock::now();
    if (now - last < std::chrono::seconds(5) || frame == sort_report_frame) return;
    last = now;
    const double frames = double(frame - sort_report_frame);
    sort_report_frame = frame;
    auto& c = scheduler.sort_counts;
    const auto bars = [&](SortBar why) { return sort_bars[size_t(why)] / frames; };
    // Changes among the held draws only, in the order given and in the order sent.
    std::printf("DrawSort (%s), a frame: %.0f draws held in %.1f stretches, pipeline changes "
                "%.0f -> %.0f, %.0f us ordering; held but nothing passes (unproven or no box) %.0f; "
                "not held: blend %.0f, bias %.0f, discard %.0f, stencil %.0f, depth "
                "%.0f, writes %.0f, barrier %.0f, other %.0f\n",
                MeshLod::DrawSort() == 1 ? "proven" : "UNSAFE", c.draws / frames,
                c.flushes / frames, c.before / frames, c.after / frames, c.ns / frames / 1e3,
                bars(SortBar::Unproven), bars(SortBar::Blend), bars(SortBar::Bias),
                bars(SortBar::Discard), bars(SortBar::Stencil), bars(SortBar::Depth),
                bars(SortBar::Writes), bars(SortBar::Barrier), bars(SortBar::Other));
    c = {};
    sort_bars = {};
}

void Rasterizer::ProbeDraw(const GraphicsPipeline* pipeline, u32& num_indices,
                           vk::Pipeline& handle, bool is_indexed) {
    const auto& key = pipeline->GetGraphicsKey();
    const auto mode = PassProbe::Current();
    const auto& fetch = pipeline->GetFetchShader();
    PassProbe::DrawFacts facts{
        .vs = &pipeline->GetStage(Shader::SwStage::Vertex),
        .ps = pipeline->GetStages()[u32(Shader::SwStage::Fragment)],
        .fetch = fetch ? &*fetch : nullptr,
        .dynamic = &scheduler.GetDynamicState(),
        .indices = num_indices,
        .instances = Regs().num_instances.NumInstances(),
        .targets = u8(key.num_color_attachments),
    };
    for (u32 cb = 0; cb < key.num_color_attachments; ++cb) {
        facts.written_targets += bool(key.write_masks[cb]);
        facts.blend |= bool(key.blend_controls[cb].enable);
    }
    PassProbe::Draw(facts);
    if (mode == PassProbe::Mode::Tiny) {
        num_indices = std::min(num_indices, 3u);
        cluster_ranges.clear();
    }
    if (mode == PassProbe::Mode::NoFs && pipeline->ProbeHandle()) {
        handle = pipeline->ProbeHandle();
    }
    if (mode == PassProbe::Mode::Compact && is_indexed) {
        constexpr u32 Count = 1u << 20, Vertices = 256;
        if (!probe_indices) {
            probe_indices = std::make_unique<VideoCore::Buffer>(instance, 0, u64(Count) * 2,
                                                                VideoCore::MemoryType::Stream, "bbport probe indices");
            // Strip-like triangles, every fourth two vertices on: 1.25 vertex program runs a triangle, about what
            // the game's lists and the simpler ones take together.
            auto* out = reinterpret_cast<u16*>(probe_indices->mapped_data.data());
            for (u32 t = 0, first = 0; t * 3 + 2 < Count; ++t, first += t % 4 ? 1 : 2) {
                for (u32 k = 0; k < 3; ++k) out[t * 3 + k] = u16((first + k) % Vertices);
            }
            probe_indices->Flush(0, u64(Count) * 2);
        }
        if (!cluster_ranges.empty()) {
            num_indices = 0;
            for (const auto& range : cluster_ranges) num_indices += range.indexCount;
            cluster_ranges.clear();
        }
        num_indices = std::min(num_indices, Count / 3 * 3);
        index_bind = {probe_indices->Handle(), 0, vk::IndexType::eUint16};
        EmitIndexBuffer();
    }
}

void Rasterizer::NoteDrawDetail(Breadcrumbs::DrawDetail& out, u32 index_offset, bool is_indexed,
                                bool simpler, u32 base_vertex) const {
    const auto& regs = Regs();
    if (is_indexed) {
        const u32 size = regs.index_buffer_type.index_type == AmdGpu::IndexType::Index16 ? 2 : 4;
        out.index_address = regs.index_base_address.Address<VAddr>() + u64(index_offset) * size;
        out.index_buffer = u64(VkBuffer(index_bind.handle));
        out.index_offset = index_bind.offset;
        out.index_count = regs.num_indices;
    }
    out.base_vertex = s32(base_vertex);
    out.simpler = simpler;
    out.ranges = u32(cluster_ranges.size());
    if (out.ranges) {
        out.multi = instance.IsMultiDrawSupported();
        out.range_low = ~0u;
        for (u32 i = 0; i < out.ranges; ++i) {
            const auto& range = cluster_ranges[i];
            out.range_indices += range.indexCount;
            out.range_low = std::min(out.range_low, range.firstIndex);
            out.range_end = std::max(out.range_end, range.firstIndex + range.indexCount);
            if (i < 3) out.first_ranges[i] = {range.firstIndex, range.indexCount};
        }
    }
    out.vertex_buffers = vertex_binds.num_buffers;
    for (u32 i = 0; i < std::min(out.vertex_buffers, 4u); ++i) {
        out.vertex_buffer[i] = u64(VkBuffer(vertex_binds.host_buffers[i]));
        out.vertex_offset[i] = vertex_binds.host_offsets[i];
    }
}

bool Rasterizer::ReadGuestWords(void* rasterizer, u64 address, u32* out, unsigned count) {
    auto& self = *static_cast<Rasterizer*>(rasterizer);
    const u64 size = u64(count) * 4;
    if (!address || !self.memory->IsValidGpuMapping(address, 0) ||
        self.memory->ClampRangeSize(address, size) != size ||
        self.buffer_cache.IsRegionGpuModified(address, size)) {
        return false;
    }
    std::memcpy(out, reinterpret_cast<const void*>(address), size);
    return true;
}

template <class Mesh>
bool Rasterizer::LeaveHidden(const GraphicsPipeline* pipeline, const Mesh& mesh) {
    BB_SECTION(HiddenTest);
    const auto& regs = Regs();
    const auto& vs = pipeline->GetStage(Shader::SwStage::Vertex);
    const auto* ps = pipeline->GetStages()[u32(Shader::SwStage::Fragment)];
    if (!db_desc.first || vs.UserData().size() < 8 || regs.IsClipDisabled() || mesh.minus_w_near) {
        return false;
    }
    const u64 from = BbCpu::Cycles();
    static const double per_cycle = 1000.0 / double(BbCpu::MicrosToCycles(1000));
    std::array<u32, 16> words{};
    AmdGpu::Buffer constants;
    std::memcpy(&constants, vs.UserData().data() + 4, sizeof(constants));
    if (constants.GetSize() < 64 ||
        !ReadGuestWords(this, constants.base_address, words.data(), u32(words.size()))) {
        return false;
    }
    std::array<float, 16> world;
    std::memcpy(world.data(), words.data(), sizeof(world));
    const double constants_us = double(BbCpu::Cycles() - from) * per_cycle;

    using Compare = AmdGpu::CompareFunc;
    const auto& depth = regs.depth_control;
    const auto func = depth.depth_func;
    const bool less = func == Compare::Less || func == Compare::LessEqual;
    const bool greater = func == Compare::Greater || func == Compare::GreaterEqual;
    HiddenCull::Draw draw;
    draw.indices = mesh.indices;
    draw.vertices = mesh.vertices;
    draw.proven = mesh.proven;
    draw.pushed = mesh.Grown();
    draw.count = mesh.count;
    draw.stride = mesh.stride;
    draw.matrix = mesh.matrix;
    draw.world = world.data();
    draw.depth = db_desc.first;
    draw.target = texture_cache.GetImage(db_desc.first).image_uid;
    // The picture's pixels: the viewport, with the upscaler's sub-pixel shift of the geometry.
    const auto& vp = regs.viewports[0];
    const auto jitter = title_upscaler ? title_upscaler->Jitter() : std::array<float, 2>{};
    draw.view.x_scale = vp.xscale * target_scale[0];
    draw.view.x_offset = vp.xoffset * target_scale[0] + jitter[0];
    draw.view.y_scale = vp.yscale * target_scale[1];
    draw.view.y_offset = vp.yoffset * target_scale[1] + jitter[1];
    draw.view.z_scale = vp.zscale;
    draw.view.z_offset = vp.zoffset;
    draw.view.width = u32(std::lround(std::fabs(draw.view.x_scale) * 2));
    draw.view.height = u32(std::lround(std::fabs(draw.view.y_scale) * 2));
    bool writes = false;
    for (const auto* stage : pipeline->GetStages()) {
        if (!stage) continue;
        for (const auto& buffer : stage->buffers) writes |= !buffer.IsSpecial() && buffer.is_written;
        for (const auto& image : stage->images) writes |= image.is_written;
    }
    const auto& stencil = regs.stencil_control;
    const bool keeps_stencil =
        !depth.stencil_enable || !regs.depth_buffer.StencilValid() ||
        (stencil.stencil_zfail_front == AmdGpu::StencilFunc::Keep &&
         stencil.stencil_fail_front == AmdGpu::StencilFunc::Keep &&
         (!depth.backface_enable || (stencil.stencil_zfail_back == AmdGpu::StencilFunc::Keep &&
                                     stencil.stencil_fail_back == AmdGpu::StencilFunc::Keep)));
    const bool plain = depth.depth_enable && !depth.depth_bounds_enable && mesh.depth_clip &&
                       !regs.depth_render_control.depth_clear_enable && (less || greater) &&
                       std::fabs(vp.xoffset) == std::fabs(vp.xscale) &&
                       std::fabs(vp.yoffset) == std::fabs(vp.yscale) &&
                       draw.view.width >= 320 && draw.view.width <= 4096 && draw.view.height <= 4096;
    draw.testable = plain && keeps_stencil && !writes &&
                    regs.num_instances.NumInstances() == 1 &&
                    !(ps && ps->stores.GetAny(Shader::IR::Attribute::Depth));
    const auto& polygon = regs.polygon_control;
    bool blends = false;
    const auto& key = pipeline->GetGraphicsKey();
    for (u32 cb = 0; cb < 8; ++cb) {
        blends |= key.blend_controls[cb].enable && key.blend_controls[cb].color_dst_factor !=
                                                       AmdGpu::BlendControl::BlendFactor::Zero;
    }
    draw.hull = polygon.cull_front && !polygon.cull_back && !blends;
    struct Ask {
        MeshLod& lod;
        const Mesh& mesh;
    } ask{*mesh_lod, mesh};
    draw.context = &ask;
    draw.box = [](void* context, std::shared_ptr<const std::atomic<bool>>* stale) {
        auto& asked = *static_cast<Ask*>(context);
        return asked.lod.Bounds(asked.mesh, stale);
    };
    const auto verdict =
        hidden_cull->Test(draw, u32(BbStats::frame_number.load(std::memory_order_relaxed)));
    hidden_cull->Spent(double(BbCpu::Cycles() - from) * per_cycle, constants_us);
    return verdict == HiddenCull::Verdict::Leave;
}

bool Rasterizer::ShadowCaster(const GraphicsPipeline* pipeline, bool is_indexed, u32 index_offset,
                              bool& check) {
    static const BbShadow::Mode started = [] {
        const char* env = std::getenv("BB_SHADOW_CULL");
        return !env || !env[0] || env[0] == '0' ? BbShadow::Mode::Off
               : std::string_view{env} == "verify" ? BbShadow::Mode::Verify
                                                   : BbShadow::Mode::On;
    }();
    const int live = BbLive::shadow_cull.load(std::memory_order_relaxed);
    const BbShadow::Mode mode = live < 0    ? started
                                : live == 1 ? BbShadow::Mode::On
                                            : BbShadow::Mode::Off;
    static const bool log = [] {
        const char* env = std::getenv("BB_SHADOW_LOG");
        return env && env[0] == '1';
    }();
    const u64 open_target = shadow_target;
    shadow_target = 0;
    const auto& regs = Regs();
    const auto& vs = pipeline->GetStage(Shader::SwStage::Vertex);
    // Metaphor's two shadow programs, into a depth target alone.
    if ((vs.pgm_hash != 0x25ce1b58 && vs.pgm_hash != 0x61cb15a3) ||
        pipeline->GetGraphicsKey().num_color_attachments != 0 || !regs.depth_buffer.DepthValid()) {
        return false;
    }
    shadow_target = regs.depth_buffer.DepthAddress() + regs.depth_view.slice_start;
    if (log) {
        ShadowReport();
    }
    ShadowMap& map = shadow_maps[shadow_target];
    ++map.draws;
    map.indices += regs.num_indices;
    map.width = u32(std::fabs(regs.viewports[0].xscale) * 2);
    const bool clears = regs.depth_render_control.depth_clear_enable;
    map.clears |= clears;
    const auto unknown = [&] {
        ++map.unknown;
        return false; // when in doubt, draw
    };
    const auto user = vs.UserData();
    const auto& fetch = pipeline->GetFetchShader();
    if (!is_indexed || !fetch || user.size() < 12 || clears || regs.IsClipDisabled() ||
        regs.primitive_type != AmdGpu::PrimitiveType::TriangleList ||
        regs.index_buffer_type.index_type != AmdGpu::IndexType::Index16 ||
        regs.enable_primitive_restart != 0) {
        return unknown();
    }
    // The program's two matrices: the caster's at s4, the light's at s8.
    std::array<BbGeom::Constants, 2> constants{};
    for (u32 i = 0; i < 2; ++i) {
        AmdGpu::Buffer sharp;
        std::memcpy(&sharp, user.data() + 4 + 4 * i, sizeof(sharp));
        std::array<u32, 16> words{};
        if (sharp.GetSize() < 64 ||
            !ReadGuestWords(this, sharp.base_address, words.data(), 16)) {
            return unknown();
        }
        std::memcpy(constants[i].data(), words.data(), 64);
    }
    if (const u32 frame = BbStats::frame_number.load(std::memory_order_relaxed);
        map.frame != frame) {
        if (map.frame != ~0u) {
            const auto step = BbShadow::Between(map.light, constants[1], float(map.width));
            map.turned += step.turned;
            map.moved += !step.turned && step.texels > 0.01f;
            map.texels = std::max(map.texels, step.texels);
        }
        ++map.frames;
        map.frame = frame;
    }
    map.light = constants[1];
    MeshLod::Draw draw;
    draw.indices = regs.index_base_address.Address<VAddr>() + u64(index_offset) * 2;
    draw.count = regs.num_indices;
    const u32 first = GetDrawOffsets(regs, vs, fetch).first;
    for (const auto& attribute : fetch->attributes) {
        if (attribute.dest_vgpr != 4 || u32(attribute.GetStepRate()) != 0) {
            continue;
        }
        const AmdGpu::Buffer vertices = attribute.GetSharp(vs);
        const auto format = vertices.GetDataFmt();
        if ((format == AmdGpu::DataFormat::Format32_32_32 ||
             format == AmdGpu::DataFormat::Format32_32_32_32) &&
            vertices.GetNumberFmt() == AmdGpu::NumberFormat::Float) {
            draw.stride = vertices.GetStride();
            draw.vertices = vertices.base_address + u64(first) * draw.stride;
        }
    }
    draw.matrix = BbGeom::ShadowMatrix(constants[0], constants[1]);
    draw.proven = true;
    // Characters are skinned on the chip: their vertices are not to be read, no box, drawn.
    const auto box = draw.vertices ? mesh_lod->Bounds(draw) : std::nullopt;
    if (!box) {
        return unknown();
    }
    if (!BbShadow::Beside(draw.matrix, *box,
                          regs.clipper_control.clip_space == AmdGpu::ClipSpace::MinusWToW)) {
        return false;
    }
    ++map.beside;
    map.beside_indices += regs.num_indices;
    if (mode == BbShadow::Mode::Verify) {
        check = true;
        return false;
    }
    if (mode != BbShadow::Mode::On || open_target != shadow_target ||
        !scheduler.IsRendering() || scheduler.BindEpoch() != shadow_epoch) {
        return false;
    }
    shadow_target = open_target; // the pass is still the one
    BbPerf::Add(BbPerf::CulledIndices,
                u64(regs.num_indices) * regs.num_instances.NumInstances());
    return true;
}

void Rasterizer::ShadowReport() {
    const auto now = std::chrono::steady_clock::now();
    if (now - shadow_reported < std::chrono::seconds(5)) {
        return;
    }
    shadow_reported = now;
    for (auto& [target, map] : shadow_maps) {
        if (!map.frames) continue;
        const double n = map.frames;
        std::printf("Shadow map %#llx, %u wide, side %.0f units, a frame: %.1f draws (%.2fM "
                    "indices), beside the light %.1f (%.2fM), box unknown %.1f; in %u frames the "
                    "light turned in %u, only moved in %u (at most %.3f texels), depth-clear "
                    "draw %s\n",
                    (unsigned long long)target, map.width, BbShadow::Side(map.light),
                    map.draws / n, map.indices / n / 1e6, map.beside / n,
                    map.beside_indices / n / 1e6, map.unknown / n, map.frames, map.turned,
                    map.moved, map.texels, map.clears ? "seen" : "none");
    }
    shadow_maps.clear();
}

void Rasterizer::WatchTransform(const GraphicsPipeline* pipeline, u32 index_offset) {
    // The toolkit's vertex programs take their constants at s4; they begin with the local-to-world
    // matrix (as in SimplerIndices).
    const auto& regs = Regs();
    const auto& vs = pipeline->GetStage(Shader::SwStage::Vertex);
    if (regs.num_indices < 96 || GameTargets(pipeline->GetGraphicsKey()) < 4 || vs.UserData().size() < 8) {
        return;
    }
    AmdGpu::Buffer constants;
    std::memcpy(&constants, vs.UserData().data() + 4, sizeof(constants));
    BbAxisWatch::Matrix world{};
    if (constants.GetSize() >= 64 && ReadGuestWords(this, constants.base_address, world.data(), u32(world.size()))) {
        picture_check->Seen(regs.index_base_address.Address<VAddr>() + u64(index_offset) * 2, regs.num_indices,
                            constants.base_address, world);
    }
}

u32 Rasterizer::SimplerIndices(const GraphicsPipeline* pipeline, const RenderState& state,
                               u32 index_offset, bool& culled) {
    BB_SECTION(MeshPasses);
    const auto& regs = Regs();
    const auto& key = pipeline->GetGraphicsKey();
    const auto& vs = pipeline->GetStage(Shader::SwStage::Vertex);
    const auto* ps = pipeline->GetStages()[u32(Shader::SwStage::Fragment)];
    // Metaphor's shadow program has a path of its own; everything else is the camera's.
    const bool shadow = vs.pgm_hash == 0x25ce1b58 && !ps;
    const u32 count = regs.num_indices;
    const auto not_eligible = [&]() -> u32 {
        mesh_lod->NotEligible(count, !shadow);
        return 0;
    };
    if (regs.primitive_type != AmdGpu::PrimitiveType::TriangleList ||
        regs.index_buffer_type.index_type != AmdGpu::IndexType::Index16 ||
        regs.enable_primitive_restart != 0) {
        return not_eligible(); // another index buffer than any list's
    }
    const bool lists = shadow ? MeshLod::ShadowsOn() : MeshLod::CameraOn();
    // Clusters: the program that numbers primitives would see the ranges' numbering.
    const bool clusters = MeshLod::ClustersOn() && count >= MeshLod::FewestClusterIndices;
    const bool sorting = !shadow && MeshLod::DrawSort() == 1;
    const bool probing = !shadow && PassProbe::Enabled();
    // bbport BB_HIDDEN_CULL: G-buffer draws behind the frame's cover are left out (vk_hidden_cull.h).
    const bool hiding = hidden_cull && HiddenCull::On() && !shadow && GameTargets(key) >= 4;
    if (!lists && !MeshLod::CullOn() && !clusters && !sorting && !probing && !hiding) {
        return 0; // (no proof of the position for a draw nothing is done with: it costs time)
    }
    MeshLod::Draw draw;
    draw.indices = regs.index_base_address.Address<VAddr>() + u64(index_offset) * 2;
    draw.count = count;
    const auto& fetch = pipeline->GetFetchShader();
    const bool other_stages = [&] {
        for (const auto* info : pipeline->GetStages()) {
            if (info && info != &vs && info != ps) return true;
        }
        return false;
    }();
    if (fetch && !other_stages) {
        boost::container::small_vector<BbVsPosition::Attribute, 16> attributes;
        for (const auto& attribute : fetch->attributes) {
            const auto number = attribute.GetSharp(vs).GetNumberFmt();
            attributes.push_back({attribute.dest_vgpr, attribute.num_elements,
                                  number == AmdGpu::NumberFormat::Unorm ||
                                      number == AmdGpu::NumberFormat::Snorm});
        }
        auto& program = vs_programs[vs.pgm_hash];
        if (!program) {
            program = std::make_unique<std::vector<Shader::Gcn::GcnInst>>(
                BbVsPosition::Decode(reinterpret_cast<const u32*>(vs.ProgramBase())));
        }
        BbVsPosition::Result result;
        const char* why = [&] {
            BB_SECTION(PositionProof);
            return regs.IsClipDisabled()
                       ? "screen space"
                       : BbVsPosition::PositionMatrix(*program, vs.UserData(), attributes,
                                                      &Rasterizer::ReadGuestWords, this, result);
        }();
        // The position: the attribute the proof found, else the one the toolkit loads at v4.
        const Shader::Gcn::VertexAttribute* position = nullptr;
        for (u32 i = 0; i < fetch->attributes.size(); ++i) {
            if (why ? fetch->attributes[i].dest_vgpr == 4 : i == result.attribute) {
                position = &fetch->attributes[i];
            }
        }
        const u32 first = GetDrawOffsets(regs, vs, fetch).first;
        if (position && u32(position->GetStepRate()) == 0) {
            const AmdGpu::Buffer vertices = position->GetSharp(vs);
            const auto format = vertices.GetDataFmt();
            if ((format == AmdGpu::DataFormat::Format32_32_32 ||
                 format == AmdGpu::DataFormat::Format32_32_32_32) &&
                vertices.GetNumberFmt() == AmdGpu::NumberFormat::Float) {
                draw.stride = vertices.GetStride();
                draw.vertices = vertices.base_address + u64(first) * draw.stride;
                draw.proven = !why;
                draw.matrix = result.matrix;
                draw.grow = why ? std::array<float, 3>{} : result.grow;
            }
        }
        if (why && !shadow) {
            mesh_lod->Unproven(vs.pgm_hash, why, count);
        }
        // The other attributes tell the seams; the G-buffer's draw has all the passes use.
        for (const auto& attribute : fetch->attributes) {
            if (!MeshLod::CameraOn() || &attribute == position ||
                u32(attribute.GetStepRate()) != 0 ||
                draw.stream_count == MeshLod::MaxStreams) {
                continue;
            }
            const AmdGpu::Buffer buffer = attribute.GetSharp(vs);
            const u32 bytes = AmdGpu::NumBitsPerBlock(buffer.GetDataFmt()) / 8;
            if (bytes && buffer.GetStride()) {
                draw.streams[draw.stream_count++] = {
                    buffer.base_address + u64(first) * buffer.GetStride(), buffer.GetStride(),
                    bytes};
            }
        }
    }
    draw.half_width = std::fabs(regs.viewports[0].xscale) * target_scale[0];
    draw.half_height = std::fabs(regs.viewports[0].yscale) * target_scale[1];
    draw.minus_w_near = regs.clipper_control.clip_space == AmdGpu::ClipSpace::MinusWToW;
    draw.depth_clip = key.depth_clip_enable;
    draw.builds = GameTargets(key) >= 4; // the G-buffer
    draw.shadow = shadow;
    if (!shadow && MeshLod::CameraOn() && vs.UserData().size() >= 8) {
        // The transform constants every vertex program of the toolkit takes at s4 begin with
        // the local-to-world matrix: the same for every pass over one copy, also the outline
        // hulls whose position is not proven.
        AmdGpu::Buffer constants;
        std::memcpy(&constants, vs.UserData().data() + 4, sizeof(constants));
        std::array<u32, 16> world{};
        if (constants.GetSize() >= 64 &&
            ReadGuestWords(this, constants.base_address, world.data(), u32(world.size()))) {
            draw.copy = XXH3_64bits(world.data(), sizeof(world));
        }
    }
    if (clusters && !shadow) {
        const auto& depth = regs.depth_control;
        using Compare = AmdGpu::CompareFunc;
        const bool plain_depth =
            db_desc.first && depth.depth_enable &&
            (depth.depth_func == Compare::Less || depth.depth_func == Compare::LessEqual ||
             depth.depth_func == Compare::Greater || depth.depth_func == Compare::GreaterEqual ||
             depth.depth_func == Compare::Equal);
        bool blends = false;
        for (u32 cb = 0; cb < state.num_color_attachments; ++cb) {
            blends |= bool(key.blend_controls[cb].enable);
        }
        draw.order_matters = !plain_depth || blends || (ps && ps->reads_primitive_id) ||
                             regs.polygon_control.enable_polygon_offset_front ||
                             regs.polygon_control.enable_polygon_offset_back;
    }
    if (const auto& polygon = regs.polygon_control;
        clusters && polygon.cull_front != polygon.cull_back) {
        // Which sign of the determinant of clip x, y, w is thrown away (vk_cluster_math.h): a
        // face is in front when det * sign(viewport) < 0 goes with counter-clockwise fronts.
        const float viewport =
            (regs.viewports[0].xscale < 0) != (regs.viewports[0].yscale < 0) ? -1.0f : 1.0f;
        const float back =
            polygon.front_face == AmdGpu::FrontFace::CounterClockwise ? viewport : -viewport;
        draw.culled_turn = polygon.cull_back ? back : -back;
    }
    if (sorting && draw.builds && draw.proven && draw.depth_clip &&
        regs.num_instances.NumInstances() == 1) {
        if (const auto box = mesh_lod->Bounds(draw)) {
            // Two pixels around, and in depth what rounding may move.
            sort_extent = BbDrawSort::Project(draw.matrix, box->low, box->high,
                                              2.0f / draw.half_width, 2.0f / draw.half_height,
                                              2e-6f);
        }
    }
    if (probing && draw.builds) {
        float pixels = -1.0f;
        if (const auto box = draw.proven ? mesh_lod->Bounds(draw) : std::nullopt) {
            const auto e =
                BbDrawSort::Project(draw.matrix, box->low, box->high, 0.0f, 0.0f, 0.0f);
            if (e.known) {
                const auto span = [](float low, float high) {
                    return std::max(0.0f, std::min(high, 1.0f) - std::max(low, -1.0f));
                };
                pixels = span(e.low[0], e.high[0]) * draw.half_width *
                         span(e.low[1], e.high[1]) * draw.half_height;
            }
        }
        PassProbe::Box(pixels, count / 3 * regs.num_instances.NumInstances());
    }
    if (hiding && LeaveHidden(pipeline, draw)) {
        culled = true;
        return 0;
    }
    if (MeshLod::CullOn() && draw.proven && mesh_lod->Culled(draw, !shadow)) {
        culled = true;
        BbPerf::Add(BbPerf::CulledIndices, u64(count) * regs.num_instances.NumInstances());
    }
    // The game's own list in ranges, unless a simpler list takes its place below.
    const auto cull_clusters = [&] {
        if (!clusters || culled) return;
        const bool cover = hiding && hidden_cull->TestsRuns();
        u64 before = 0;
        const MeshLod::Cut cut =
            cover ? mesh_lod->Clusters(draw,
                                       [&](const BbCluster::Runs& runs, std::vector<uint8_t>& visible) {
                                           for (u32 i = 0; i < runs.count; ++i) before += visible[i];
                                           hidden_cull->Runs(runs, visible);
                                           for (u32 i = 0; i < runs.count; ++i) before -= visible[i];
                                           hidden_cull->RunsLeftOut(before * runs.each);
                                       })
                  : mesh_lod->Clusters(draw);
        const auto* ranges = cut.ranges;
        // A pixel shader that numbers primitives would see the ranges' numbering.
        if (!ranges || (ps && ps->reads_primitive_id)) return;
        if (cut.sorted) {
            index_bind = {cut.sorted->first, cut.sorted->second, vk::IndexType::eUint16};
        }
        const u32 outside = cut.outside;
        const u64 instances = regs.num_instances.NumInstances();
        BbPerf::Add(BbPerf::ClusterOutside, u64(outside) * instances);
        u32 drawn = 0;
        cluster_ranges.clear();
        for (const auto& range : *ranges) {
            cluster_ranges.push_back({.firstIndex = range.first, .indexCount = range.count});
            drawn += range.count;
        }
        if (drawn == count) {
            cluster_ranges.clear(); // one draw of the whole list, as it was
            return;
        }
        BbPerf::Add(BbPerf::ClusterLeftOut, u64(count - drawn) * instances);
        BbPerf::Add(BbPerf::ClusterRanges, cluster_ranges.size());
        culled = drawn == 0;
    };
    if (!lists) {
        cull_clusters();
        return 0;
    }
    std::optional<MeshLod::List> list;
    if (shadow) {
        if (!draw.proven) {
            return not_eligible();
        }
        list = mesh_lod->Shadow(draw);
    } else {
        // What makes a simpler surface visible by itself: it then stays whole.
        const bool bias = regs.polygon_control.enable_polygon_offset_front ||
                          regs.polygon_control.enable_polygon_offset_back;
        bool blends = false;
        for (u32 cb = 0; cb < state.num_color_attachments; ++cb) {
            blends |= key.blend_controls[cb].enable &&
                      key.blend_controls[cb].color_dst_factor !=
                          AmdGpu::BlendControl::BlendFactor::Zero;
        }
        // A blended draw into the G-buffer is a decal or the like. A later pass over a mesh of
        // the G-buffer may blend: it takes the mesh's list like any pass.
        blends &= draw.builds;
        const bool discards = ps && !ps->covers_pixels;
        // An inverted hull: front faces culled, positions moved along the normals.
        const bool follower = (!draw.proven || draw.Grown()) && regs.polygon_control.cull_front &&
                              !regs.polygon_control.cull_back && !blends && !bias && !discards;
        list = mesh_lod->Camera(draw, bias || blends || discards, follower);
    }
    if (!list) {
        cull_clusters();
        return 0;
    }
    index_bind = {list->buffer, list->offset, vk::IndexType::eUint16};
    return list->count;
}

void Rasterizer::DrawIndirect(bool is_indexed, VAddr arg_address, u32 offset, u32 stride,
                              u32 max_count, VAddr count_address, u16 vertex_sgpr_offset,
                              u16 instance_sgpr_offset) {
    RENDERER_TRACE;
    // bbport: like direct draws, handed to the recording thread after the pipeline selection
    // (else the GPU thread waited here for a whole frame of queued draws).
    const bool draw_pipe_used = UseDrawPipe();
    const bool pipelined = draw_pipe_used && FilterDrawPasses() &&
                           !BbToggle::Disabled(BbToggle::PipelinedIndirectDraws);
    if (!pipelined) {
        DrainDrawPipe();
        scheduler.PopPendingOperations();
        if (!FilterDraw()) {
            return;
        }
    }

    const DrawIndirectParams params = {
        .vertex_sgpr_offset = vertex_sgpr_offset,
        .instance_sgpr_offset = instance_sgpr_offset,
    };
    const GraphicsPipeline* pipeline = pipeline_cache.GetGraphicsPipeline(params, nullptr, true);
    if (!draw_pipe_used) {
        // As in Draw (BB_PIPELINE_MEMO): no PostDraw on this path.
        pipeline_cache.NoteRegsSent(liverpool->pipe_dirty);
        liverpool->pipe_dirty.Clear();
        pipe_synced = false;
    }
    if (!pipeline) {
        return;
    }
    const IndirectDraw indirect = {arg_address + offset, count_address, stride, max_count};
    if (pipelined) {
        PostDraw(pipeline, nullptr, is_indexed, 0, nullptr, &indirect);
        return;
    }
    DrawIndirectRecord(pipeline, is_indexed, indirect);
}

void Rasterizer::DrawIndirectRecord(const GraphicsPipeline* pipeline, bool is_indexed,
                                    const IndirectDraw& indirect) {
    scheduler.FlushSort(); // bbport: before this draw's dynamic state is looked at
    buffer_cache.NewPacket();
    const VideoCore::BufferCache::PacketWrites packet_writes{buffer_cache}; // PORT-PAD3
    if (DrawPipe::OnStageB()) {
        FrameCapture::Poll();
        scheduler.PopPendingOperations();
    }
    const VAddr count_address = indirect.count;
    const u32 stride = indirect.stride;
    const u32 max_count = indirect.max_count;

    // Indirect arguments may be GPU-written: leave these draws on camera fallback.
    motion_draw = false;
    motion_geometry = 0;
    PrepareRenderState(pipeline);
    SubmitAtNewTargets(pipeline);
    submit_pace.Draw(1000, max_count); // its counts are on the chip
    if (title_upscaler) {
        TitleDraw(pipeline, 7, 1 /* indirect: geometry */, false, ~0u);
    }
    if (upscaler->Enabled() && std::popcount(pipeline->GetGraphicsKey().mrt_mask) == 1) {
        const auto& viewport = Regs().viewports[0];
        upscaler->OnDraw(pipeline->GetStage(Shader::SwStage::Vertex).pgm_hash,
                         cb_descs[0].first, db_desc.first,
                         UiComposition::NativeViewport(viewport.xscale * 2, viewport.yscale * 2));
    }
    if (soft_half) {
        soft_half->Break(); // bbport BB_SOFT_HALF: not for indirect draws
    }
    if (!BindResources(pipeline)) {
        return;
    }
    const auto state = BeginRendering(pipeline);
    UiLog(pipeline, is_indexed, ~0u, state.width, state.height); // PORT-PAD3 BB_UI_LOG

    BindVertexBuffers(pipeline);
    if (is_indexed) {
        BindIndexBuffer();
    }

    // bbport BB_UMA: what these bindings are (the buffer cache may share their memory).
    const auto [buffer, base] = [&] {
        const BbUma::ClassScope indirect_class{BbUma::Class::Indirect};
        return buffer_cache.ObtainBuffer(indirect.args, stride * max_count, false);
    }();
    needs_barrier |= runtime.IsBufferAccessed(buffer, base, stride * max_count);
    hoist_notes.push_back({buffer, base, u64(stride) * max_count, false});

    const VideoCore::Buffer* count_buffer;
    u64 count_offset;
    if (count_address != 0) {
        const BbUma::ClassScope count_class{BbUma::Class::Indirect};
        std::tie(count_buffer, count_offset) = buffer_cache.ObtainBuffer(count_address, 4, false);
        needs_barrier |= runtime.IsBufferAccessed(count_buffer, count_offset, 4);
        hoist_notes.push_back({count_buffer, count_offset, 4, false});
    }

    if (needs_barrier) {
        runtime.FlushBarriers();
    }

    // bbport: screen-space (clip disabled) draws into the upscaler's output-size images.
    UiEdgeStretch(pipeline);
    UiSqueeze(pipeline, false, ~0u); // (indirect: its vertices are not known here)
    push_data.xscale *= target_scale[0];
    push_data.xoffset *= target_scale[0];
    push_data.yscale *= target_scale[1];
    push_data.yoffset *= target_scale[1];
    draw_jitter = {};
    if (upscaler->Enabled() && db_desc.first && db_desc.first == camera_motion->Depth()) {
        draw_jitter = upscaler->Jitter();
    }
    if (title_upscaler) {
        draw_jitter = title_upscaler->Jitter();
    }
    UpdateDynamicState(pipeline, is_indexed);
    pass_discard = 0; // bbport: the corners of an indirect draw are not looked at
    MarkPass(pipeline, state);
    if (nan_scan) [[unlikely]] {
        NanScanBeforePass(pipeline, state);
    }
    scheduler.BeginRendering(state);
    // bbport: after the pass has begun (as in Draw).
    pipeline->BindResources(set_writes, push_data, {image_infos.data(), image_infos.size()},
                            {buffer_infos.data(), buffer_infos.size()});

    ASSERT(stride == (is_indexed ? sizeof(VkDrawIndexedIndirectCommand)
                                 : sizeof(VkDrawIndirectCommand)));
    const vk::Pipeline handle = pipeline->Handle();
    const vk::Buffer args = buffer->Handle();
    const u64 args_offset = base;
    const vk::Buffer counts = count_address != 0 ? count_buffer->Handle() : vk::Buffer{};
    const u64 counts_offset = count_address != 0 ? count_offset : 0;
    const auto* vs_crumb = pipeline->GetStages()[u32(Shader::SwStage::Vertex)];
    const auto* ps_crumb = pipeline->GetStages()[u32(Shader::SwStage::Fragment)];
    CountDraw(handle);
    if (PipeStats::On()) [[unlikely]] {
        PipeStats::Draw(*pipeline, scheduler.BindEpoch());
    }
    const Breadcrumbs::Crumb crumb{
        .kind = Breadcrumbs::Kind::DrawIndirect,
        .hash = {vs_crumb ? vs_crumb->pgm_hash : 0, ps_crumb ? ps_crumb->pgm_hash : 0},
        .program = {vs_crumb ? vs_crumb->ProgramBase() : 0,
                    ps_crumb ? ps_crumb->ProgramBase() : 0},
        .address = indirect.args,
        .count = {max_count, stride, 0},
    };
    if (!DrawHasNoEffect(pipeline, state)) {
        const bool bind = BindNeeded(handle);
        scheduler.RecordCrumb(crumb, [=](vk::CommandBuffer cmdbuf) {
            if (bind) {
                cmdbuf.bindPipeline(vk::PipelineBindPoint::eGraphics, handle);
            }
            if (is_indexed) {
                if (counts) {
                    cmdbuf.drawIndexedIndirectCount(args, args_offset, counts, counts_offset, max_count,
                                                    stride);
                } else {
                    cmdbuf.drawIndexedIndirect(args, args_offset, max_count, stride);
                }
            } else if (counts) {
                cmdbuf.drawIndirectCount(args, args_offset, counts, counts_offset, max_count, stride);
            } else {
                cmdbuf.drawIndirect(args, args_offset, max_count, stride);
            }
        });
    }
    DebugState.IncDrawCall();
    if (nan_scan) [[unlikely]] {
        NanScanAfterDraw(pipeline, state);
    }

    ResetBindings(false);
    scheduler.KickRecording();
}

void Rasterizer::DispatchDirect() {
    RENDERER_TRACE;
    BbStats::dispatches.fetch_add(1, std::memory_order_relaxed);
    // bbport: like draws, handed to the draw recording thread after the pipeline selection.
    const bool pipelined = UseDrawPipe() && !BbToggle::Disabled(BbToggle::PipelinedDispatch);
    if (!pipelined) {
        DrainDrawPipe();
    }
    const ComputePipeline* pipeline = pipeline_cache.GetComputePipeline();
    if (!pipeline) {
        return;
    }
    if (pipelined) {
        PostDraw(pipeline, nullptr, false, 0, &CsRegs());
        return;
    }
    DispatchRecord(pipeline);
}

void Rasterizer::DispatchRecord(const ComputePipeline* pipeline) {
    BB_SECTION(DispatchRecord);
    buffer_cache.NewPacket();
    const VideoCore::BufferCache::PacketWrites packet_writes{buffer_cache}; // PORT-PAD3
    FrameCapture::Poll();
    gbuffer_draw = false;

    scheduler.PopPendingOperations();
    if (soft_half) {
        soft_half->Break();
    }
    if (hidden_cull && HiddenCull::On()) {
        hidden_cull->GBufferDone();
    }
    SubmitWhenDue();
    submit_pace.Dispatch();

    const auto& cs_program = CsRegs();

    const auto& cs = pipeline->GetStage(Shader::SwStage::Compute);
    // After the resource binding: its transfers (image uploads, downloads) mark themselves.
    const auto mark = [&] {
        if (auto* profiler = GpuProfiler::Get()) {
            profiler->MarkRun(cs.pgm_hash ^ 0xD15Aull, [&] {
                return fmt::format("dispatch cs {:016x} ({}x{}x{} groups)", cs.pgm_hash,
                                   cs_program.dim_x, cs_program.dim_y, cs_program.dim_z);
            });
        }
    };
    if (upscaler->Enabled()) {
        upscaler->OnDispatch(cs.pgm_hash);
    }
    if (native_fg && NativeFg::LayersLive()) { // PORT-PAD3
        for (const auto& image : cs.images) {
            if (image.is_written) native_fg->NoteWrite(u64(image.GetSharp(cs).Address()));
        }
    }
    // BB_COPY_SKIP_SAME: the game's copy shader runs the copies that change something (checked by
    // bb:CopyFilter, vk_copy_filter.h); a call with none is left out, before anything is bound or
    // the render pass ended. Never waits for the check: an unchecked call runs whole.
    thread_local std::vector<u8> copy_control;
    copy_control.clear();
    if (Game::BufferCopyShader() != 0 && cs.pgm_hash == Game::BufferCopyShader()) {
        if (draw_pipe && DrawPipe::OnStageB() && CopyFilter::On()) {
            auto& filter = CopyFilter::Get();
            bool unchecked = false;
            auto* job = filter.Take(draw_pipe->RunningPacket(), unchecked);
            if (job && job->epoch == filter.Epoch()) {
                // Left-out copies rely on their sources being the game's data (not GPU-written).
                bool sources_modified = false;
                for (const auto& [address, size] : job->skipped_sources) {
                    if (buffer_cache.IsRegionGpuModified(address, size)) {
                        sources_modified = true;
                        break;
                    }
                }
                // And their destinations to hold the last copy's result: nothing uploaded over
                // them or waiting to be (an upload after the check, or a CPU write the next
                // binding uploads).
                bool destinations_changed = false;
                if (!sources_modified) {
                    for (const auto& s : job->skipped_signatures) {
                        if (VideoCore::PageGeneration::Signature(s.dst, s.size) != s.signature) {
                            destinations_changed = true;
                            break;
                        }
                    }
                    for (const auto& [address, size] : job->skipped_destinations) {
                        if (destinations_changed) {
                            break;
                        }
                        destinations_changed = buffer_cache.IsRegionCpuModified(address, size);
                    }
                }
                if (sources_modified || destinations_changed) {
                    filter.Invalidate(); // runs whole
                } else if (job->kept == 0) {
                    filter.Release();
                    return;
                } else {
                    copy_control = job->control;
                }
            }
            // (Against an older history: runs whole, which is consistent with any history.)
            if (job) {
                filter.Release();
            }
        } else if (CopyFilter::Started()) {
            CopyFilter::Get().Invalidate(); // its copies run unchecked from here
        }
    }
    bool hle;
    {
        BB_SECTION(ShaderHle);
        hle = ExecuteShaderHLE(cs, Regs(), cs_program, *this, copy_control);
    }
    if (hle) {
        return;
    }
    // bbport: the game's copy shader running as itself (BB_COPY_SHADER_NATIVE): its destinations stay in
    // the game's memory. They hold data our translator reads on the CPU (next to shader code the
    // game uploads this way); a VRAM copy of them showed it a stale copy (a black scene). The
    // copy list read on the CPU (vk_shader_hle.cpp) kept them in place too.
    buffer_cache.force_writes_in_place =
        Game::BufferCopyShader() != 0 && cs.pgm_hash == Game::BufferCopyShader();
    const bool bound = BindResources(pipeline);
    buffer_cache.force_writes_in_place = false;
    if (!bound) {
        return;
    }

    if (needs_barrier) {
        runtime.FlushBarriers();
    }

    if (GeomStats::On()) [[unlikely]] {
        GeomStats::Get().Dispatch(cs, cs_program.dim_x * cs_program.dim_y * cs_program.dim_z);
    }

    scheduler.EndRendering();
    mark();
    vk::Pipeline handle = pipeline->Handle();
    if (auto* v2 = PrepareV2Dispatch(pipeline)) {
        v2->pipeline->BindResources(v2->writes, v2->push_data, v2->image_infos,
                                    v2->buffer_infos);
        handle = v2->pipeline->Handle();
    } else {
        pipeline->BindResources(set_writes, push_data, {image_infos.data(), image_infos.size()},
                                {buffer_infos.data(), buffer_infos.size()});
    }
    const u32 dim_x = cs_program.dim_x, dim_y = cs_program.dim_y, dim_z = cs_program.dim_z;
    UiLogDispatch(cs, dim_x, dim_y, dim_z); // PORT-PAD3 BB_UI_LOG
    if (FrameCapture::Active()) {
        FrameCapture::Dispatch(cs.pgm_hash, dim_x, dim_y, dim_z);
    }
    const Breadcrumbs::Crumb crumb{
        .kind = Breadcrumbs::Kind::Dispatch,
        .hash = {cs.pgm_hash, 0},
        .program = {cs.ProgramBase(), 0},
        .count = {dim_x, dim_y, dim_z},
    };
    CountDispatch(handle);
    scheduler.RecordCrumb(crumb, [=](vk::CommandBuffer cmdbuf) {
        cmdbuf.bindPipeline(vk::PipelineBindPoint::eCompute, handle);
        cmdbuf.dispatch(dim_x, dim_y, dim_z);
    });
    DebugState.IncDispatch();
    if (nan_scan) [[unlikely]] {
        NanScanDispatch(cs.pgm_hash);
    }

    ResetBindings(true);
    scheduler.KickRecording();
}

void Rasterizer::DispatchIndirect(VAddr address, u32 offset, u32 size) {
    RENDERER_TRACE;
    // bbport: handed to the recording thread like direct dispatches.
    const bool pipelined = UseDrawPipe() && !BbToggle::Disabled(BbToggle::PipelinedIndirectDraws);
    if (!pipelined) {
        DrainDrawPipe();
    }
    const ComputePipeline* pipeline = pipeline_cache.GetComputePipeline();
    if (!pipeline) {
        return;
    }
    if (pipelined) {
        const IndirectDraw indirect = {address + offset, 0, size, 1};
        PostDraw(pipeline, nullptr, false, 0, &CsRegs(), &indirect);
        return;
    }
    DispatchIndirectRecord(pipeline, address + offset, size);
}

void Rasterizer::DispatchIndirectRecord(const ComputePipeline* pipeline, VAddr address,
                                        u32 size) {
    buffer_cache.NewPacket();
    const VideoCore::BufferCache::PacketWrites packet_writes{buffer_cache}; // PORT-PAD3
    scheduler.PopPendingOperations();
    const u32 offset = 0;

    if (!BindResources(pipeline)) {
        return;
    }

    const auto [buffer, base] = [&] {
        const BbUma::ClassScope indirect_class{BbUma::Class::Indirect}; // bbport BB_UMA
        return buffer_cache.ObtainBuffer(address + offset, size, false);
    }();
    needs_barrier |= runtime.IsBufferAccessed(buffer, base, size);

    if (needs_barrier) {
        runtime.FlushBarriers();
    }

    scheduler.EndRendering();
    // Group counts checked on the GPU first (vk_indirect_guard.h); recorded before the
    // pipeline's bindings, which the check's own pipeline would disturb.
    vk::Buffer args = buffer->Handle();
    u64 args_offset = base;
    if (IndirectGuard::Enabled()) {
        if (!indirect_guard) {
            indirect_guard = std::make_unique<IndirectGuard>(instance, scheduler);
        }
        std::tie(args, args_offset) = indirect_guard->CheckArgs(*buffer, base);
    }
    vk::Pipeline handle = pipeline->Handle();
    if (auto* v2 = PrepareV2Dispatch(pipeline)) {
        v2->pipeline->BindResources(v2->writes, v2->push_data, v2->image_infos,
                                    v2->buffer_infos);
        handle = v2->pipeline->Handle();
    } else {
        pipeline->BindResources(set_writes, push_data, {image_infos.data(), image_infos.size()},
                                {buffer_infos.data(), buffer_infos.size()});
    }
    const vk::Buffer raw_args = buffer->Handle();
    const u64 raw_offset = base;
    const auto& cs_crumb = pipeline->GetStage(Shader::SwStage::Compute);
    const u32 args_slot = Breadcrumbs::ArgsSlot();
    if (auto* profiler = GpuProfiler::Get()) {
        profiler->MarkRun(cs_crumb.pgm_hash ^ 0x1D15Aull, [&] {
            return fmt::format("indirect dispatch cs {:016x}", cs_crumb.pgm_hash);
        });
    }
    const Breadcrumbs::Crumb crumb{
        .kind = Breadcrumbs::Kind::DispatchIndirect,
        .hash = {cs_crumb.pgm_hash, 0},
        .program = {cs_crumb.ProgramBase(), 0},
        .address = address,
        .count = {buffer_cache.IsInPlace(address, size) ? 1u : 0u, 0, 0},
        .args_slot = args_slot,
    };
    CountDispatch(handle);
    scheduler.RecordCrumb(crumb, [=](vk::CommandBuffer cmdbuf) {
        Breadcrumbs::CopyArgs(cmdbuf, raw_args, raw_offset, args_slot); // what the game wrote
        cmdbuf.bindPipeline(vk::PipelineBindPoint::eCompute, handle);
        cmdbuf.dispatchIndirect(args, args_offset);
    });
    DebugState.IncDispatch();
    if (nan_scan) [[unlikely]] {
        NanScanDispatch(cs_crumb.pgm_hash);
    }

    ResetBindings(true);
    scheduler.KickRecording();
}

ShaderV2Compute::Bound* Rasterizer::PrepareV2Dispatch(const ComputePipeline* pipeline) {
    if (!ShaderV2::ComputeOn(instance)) {
        return nullptr;
    }
    if (!v2_compute) {
        v2_compute = std::make_unique<ShaderV2Compute>(instance, scheduler,
                                                       pipeline_cache.GetDescriptorHeap(),
                                                       pipeline_cache.GetProfile());
    }
    return v2_compute->Prepare(*pipeline, CsRegs(), set_writes, push_data,
                               buffer_cache.GetStreamBuffer());
}

// bbport BB_SUBMIT_EVERY (vk_submit_pace.h; on for titles other than Bloodborne): submits what waits where no
// render pass is torn. Before a dispatch, or before a draw whose targets differ from the last draw's: nothing
// of this draw or dispatch is recorded yet.
void Rasterizer::SubmitWhenDue() {
    if (!submit_pace.Due([this] { return scheduler.IsFree(scheduler.CurrentTick() - 1); })) {
        return;
    }
    scheduler.EndRendering();
    Flush();
}

void Rasterizer::SubmitAtNewTargets(const GraphicsPipeline* pipeline) {
    std::array<u32, AmdGpu::NUM_COLOR_BUFFERS + 1> targets{};
    const u32 mask = pipeline->GetGraphicsKey().mrt_mask;
    for (u32 cb = 0; cb < std::bit_width(mask); ++cb) {
        targets[cb] = cb_descs[cb].first ? cb_descs[cb].first.index + 1 : 0;
    }
    targets.back() = db_desc.first ? db_desc.first.index + 1 : 0;
    if (targets != last_draw_targets) {
        last_draw_targets = targets;
        SubmitWhenDue();
    }
}

u64 Rasterizer::Flush() {
    BB_SECTION(Flush);
    submit_pace.Submitted();
    DrainDrawPipe();
    PublishSignals(); // the recording thread's (it is idle here, or this is it)
    last_flush_ns.store(std::chrono::steady_clock::now().time_since_epoch().count(),
                        std::memory_order_relaxed);
    const u64 current_tick = scheduler.CurrentTick();
    SubmitInfo info{};
    scheduler.Flush(info);
    if (BbTimeline::Active()) {
        Dl_info caller{};
        const void* from = __builtin_return_address(0);
        dladdr(from, &caller);
        BbTimeline::Note(BbTimeline::FlushReason, current_tick,
                         reinterpret_cast<u64>(from) - reinterpret_cast<u64>(caller.dli_fbase));
    }
    return current_tick;
}

void Rasterizer::Finish() {
    DrainDrawPipe();
    PublishSignals();
    scheduler.Finish();
}

/// bbport: once a minute, the sizes of what a long session could grow (docs/mt/memory.md), beside the
/// runtime's "Growth:" line. BB_GROWTH_LOG=0: off.
void Rasterizer::PrintGrowth() {
    static const u32 seconds = [] {
        const char* on = std::getenv("BB_GROWTH_LOG");
        const char* every = std::getenv("BB_GROWTH_LOG_SEC");
        if (on && on[0] == '0') return 0u;
        return every && *every ? std::max(1u, u32(std::strtoul(every, nullptr, 10))) : 60u;
    }();
    if (seconds == 0 || title_is_bloodborne()) return; // shared code: Bloodborne as before
    const auto now = std::chrono::steady_clock::now();
    if (now - growth_printed < std::chrono::seconds(seconds)) return;
    growth_printed = now;
    u64 blocks = 0, allocations = 0;
    VmaDeviceUsage(blocks, allocations);
    const u64 used = instance.CanReportMemoryUsage() ? instance.GetDeviceMemoryUsage() : 0;
    const auto pipelines = pipeline_cache.GrowthSizes();
    const auto textures = texture_cache.GrowthSizes();
    const auto idle = texture_cache.IdleStats();
    const auto waits = buffer_cache.WriteWaits();
    const auto arenas = buffer_cache.ArenaMemory();
    std::string mesh;
    if (mesh_lod) {
        const auto m = mesh_lod->GrowthSizes();
        mesh = fmt::format("; mesh lists {} meshes, {} given up, {} seen by the camera, {} tested, "
                           "{}/{} MiB, {} resets",
                           m.meshes, m.given_up, m.camera_meshes, m.recent, m.arena_used >> 20,
                           m.arena_bytes >> 20, m.resets);
    }
    std::printf("Growth GPU: device memory %llu MiB (VMA %llu in blocks, %llu allocated); "
                "pipelines %zu graphics, %zu compute, %zu programs; images %zu, views %zu, "
                "samplers %zu, surface metas %zu; buffer arenas %llu MiB in %llu (%llu used, %llu waiting "
                "for the GPU, %llu given back)%s; guest writes that waited for the "
                "GPU's %llu (%.1f ms in all, longest %.1f); idle textures removed %llu (%llu MiB), %llu came back "
                "within a minute, idle time %llu s, %llu MiB in use against a mark of %llu; hot pages %lld, %llu taken by "
                "GPU writes, %llu of them written since their upload perhaps; textures compared %llu, old %llu, page edges %llu\n",
                (unsigned long long)(used >> 20), (unsigned long long)(blocks >> 20),
                (unsigned long long)(allocations >> 20), pipelines[0], pipelines[1], pipelines[2],
                textures[0], textures[1], textures[2], textures[3],
                (unsigned long long)(arenas.backed_bytes >> 20), (unsigned long long)arenas.backed,
                (unsigned long long)(arenas.resident_bytes >> 20),
                (unsigned long long)(arenas.waiting_bytes >> 20),
                (unsigned long long)(arenas.freed_bytes >> 20), mesh.c_str(), (unsigned long long)waits[0], waits[1] / 1e6, waits[2] / 1e6, (unsigned long long)idle[0],
                (unsigned long long)idle[1], (unsigned long long)idle[2], (unsigned long long)idle[3], (unsigned long long)idle[4],
                (unsigned long long)idle[5], (long long)BbStats::hot_pages.load(),
                (unsigned long long)BbStats::hot_cooled.load(), (unsigned long long)BbStats::hot_cooled_open.load(),
                (unsigned long long)BbStats::textures_compared.load(), (unsigned long long)BbStats::textures_old.load(),
                (unsigned long long)BbStats::texture_edges.load());
    if (arenas.backed != 0) {
        buffer_cache.PrintArenas();
    }
    std::fflush(stdout);
}

void Rasterizer::OnSubmit() {
    DrainDrawPipe();
    PrintGrowth();
    if (fault_process_pending) {
        fault_process_pending = false;
        buffer_cache.ProcessFaultBuffer();
    }
    texture_cache.ProcessDownloadImages();
    texture_cache.RunGarbageCollector();
    texture_cache.PollButtonLegend(); // bbport: a button legend chosen while the game runs
    texture_cache.FollowTextureQuality(); // bbport: and a texture quality
    texture_cache.CheckPictures(); // bbport: a few textures against the game's memory
    picture_check->Poll(mesh_lod.get()); // bbport: where a wrong picture comes from
    runtime.TickFrame();
    instance.SetCurrentFrameIndex(++vma_frame);
}

const PreparedStage* Rasterizer::FindPreparedStage(const Shader::Info& stage) const {
    // Sharps a draw-preparation worker read from the same flattened user data.
    if (!bind_prepared || BbToggle::Disabled(BbToggle::PreparedResources)) {
        return nullptr;
    }
    for (u32 i = 0; i < bind_prepared->num_stages; ++i) {
        const auto& candidate = bind_prepared->stages[i];
        if (&candidate.program->info == &stage &&
            candidate.num_images == stage.images.size() &&
            candidate.num_samplers == stage.samplers.size() &&
            candidate.num_buffers == stage.buffers.size()) {
            return &candidate;
        }
    }
    return nullptr;
}

bool Rasterizer::BindHelperWanted() {
    // A spinning helper pays off only with cores to spare (the recording thread spins too).
    const char* env = std::getenv("BB_TEXTURE_HELPER");
    if (env && env[0]) {
        return env[0] == '1';
    }
    // Measured neutral on 16 threads (docs/parallel_gpu.md): opt-in.
    return false;
}

bool Rasterizer::HelperEligible(const Pipeline* pipeline) const {
    if (pipeline->IsCompute() || !bind_helper.Available() || FrameCapture::Active() ||
        BbToggle::Disabled(BbToggle::TextureBindHelper) ||
        BbToggle::Disabled(BbToggle::TextureBindingMemo) ||
        BbToggle::Disabled(BbToggle::UpdateImageFastPath)) {
        return false;
    }
    for (const auto* stage : pipeline->GetStages()) {
        if (!stage) {
            continue;
        }
        // Mip arrays make the descriptor layout depend on the T#s.
        for (const auto& image : stage->images) {
            if (image.mip_fallback_mode != Shader::MipStorageFallbackMode::None) {
                return false;
            }
        }
        // Storage writes invalidate cached images from the buffer side.
        for (const auto& buffer : stage->buffers) {
            if (!buffer.IsSpecial() && buffer.is_written) {
                return false;
            }
        }
    }
    return true;
}

bool Rasterizer::TexturesBindableOnHelper(const Shader::Info& stage,
                                          const PreparedStage* prepared) {
    const u64 generation = texture_cache.RegistryGeneration();
    for (u32 image_index = 0; image_index < stage.images.size(); ++image_index) {
        const auto& image_desc = stage.images[image_index];
        if (image_desc.is_written) {
            return false;
        }
        const auto tsharp =
            prepared ? prepared->image_sharps[image_index] : image_desc.GetSharp(stage);
        const auto data_fmt = tsharp.GetDataFmt();
        const auto num_fmt = tsharp.GetNumberFmt();
        if (tsharp.Address() == 0 || data_fmt == AmdGpu::DataFormat::FormatInvalid ||
            !memory->IsValidGpuMapping(tsharp.Address(), 0) ||
            !IsKnownFormat(data_fmt, num_fmt)) {
            continue; // null descriptor
        }
        const auto& entry =
            prepared ? CachedImageDescEntry(tsharp, image_desc, prepared->image_hashes[image_index])
                     : CachedImageDescEntry(tsharp, image_desc);
        if (entry.found_generation != generation) {
            return false;
        }
        VideoCore::ImageId image_id = entry.found_id;
        auto* image = &texture_cache.GetImage(image_id);
        if (const auto depth_image_id = texture_cache.GetAssociatedDepth(*image)) {
            image_id = depth_image_id;
            image = &texture_cache.GetImage(image_id);
        }
        if (image->binding.needs_rebind || !texture_cache.IsUpToDate(image_id) ||
            scene_targets->Tracks(image->image_uid) ||
            (upscaler->Enabled() && upscaler->RedirectsSampled(image_id))) {
            return false;
        }
    }
    return true;
}

void Rasterizer::RunTextureTask(void* context) {
    auto& self = *static_cast<Rasterizer*>(context);
    auto& task = self.texture_task;
    for (u32 i = 0; i < task.count; ++i) {
        auto& stage = task.stages[i];
        if (!self.TexturesBindableOnHelper(*stage.info, stage.prepared)) {
            return;
        }
        auto binding = stage.binding;
        u32 write_index = stage.write_index;
        self.BindTextures(*stage.info, stage.prepared, binding, write_index, task.barrier, true);
        task.completed = i + 1;
    }
}

void Rasterizer::JoinBindHelper(void* context) {
    if (!BindHelper::OnHelper()) {
        static_cast<Rasterizer*>(context)->bind_helper.Join();
    }
}

namespace {
// bbport: BB_RES_STATS=1 (diagnostics) — what the bound shaders read their resource descriptors
// from: user data registers (state the API call set) or tables in memory (SRT walker), by kind,
// per draw and dispatch; printed every 5 s. Measures the step "descriptors read by the GPU"
// (docs/EMULATION_REMOVAL_PLAN.ru.md).
struct ResStats {
    u64 calls = 0, stages = 0, walker_stages = 0, readconst_stages = 0, dma_stages = 0;
    u64 flat_dwords = 0;
    // [kind][source]: kind 0 guest buffers, 1 images, 2 samplers; source 0 registers or
    // immediates, 1 memory (SRT), 2 mixed.
    u64 sharps[3][3]{};
    u64 buffers_written = 0, buffers_formatted = 0, images_written = 0, special_buffers = 0;
    std::unordered_set<u64> shaders, walker_shaders;
};
template <typename Fetch>
int SharpSource(const Fetch& fetch) {
    bool reg = false, mem = false;
    u8 mask = fetch.load_mask;
    for (u32 i = 0; i < fetch.offsets.size(); ++i, mask >>= 1) {
        if (!(mask & 1)) {
            continue;
        }
        (fetch.offsets[i] < Shader::NUM_USER_DATA_REGS ? reg : mem) = true;
    }
    return mem ? (reg ? 2 : 1) : 0;
}
void NoteResStats(const Pipeline* pipeline) {
    static const bool enabled = [] {
        const char* env = std::getenv("BB_RES_STATS");
        return env && env[0] == '1';
    }();
    if (!enabled) {
        return;
    }
    static std::mutex mutex;
    static ResStats s;
    static auto window = std::chrono::steady_clock::now();
    std::scoped_lock lk{mutex};
    ++s.calls;
    for (const auto* stage : pipeline->GetStages()) {
        if (!stage) {
            continue;
        }
        ++s.stages;
        s.shaders.insert(stage->pgm_hash);
        if (stage->srt_info.walker_func) {
            ++s.walker_stages;
            s.walker_shaders.insert(stage->pgm_hash);
        }
        s.readconst_stages += stage->has_readconst ? 1 : 0;
        s.dma_stages += stage->uses_dma ? 1 : 0;
        s.flat_dwords += stage->srt_info.flattened_bufsize_dw;
        for (const auto& b : stage->buffers) {
            if (b.IsSpecial()) {
                ++s.special_buffers;
                continue;
            }
            ++s.sharps[0][SharpSource(b.sharp_fetch)];
            s.buffers_written += b.is_written;
            s.buffers_formatted += b.is_formatted;
        }
        for (const auto& i : stage->images) {
            ++s.sharps[1][SharpSource(i.sharp_fetch)];
            s.images_written += i.is_written;
        }
        for (const auto& smp : stage->samplers) {
            ++s.sharps[2][SharpSource(smp.sharp_fetch)];
        }
    }
    const auto now = std::chrono::steady_clock::now();
    const double seconds = std::chrono::duration<double>(now - window).count();
    if (seconds < 5.0) {
        return;
    }
    window = now;
    const double c = std::max<double>(1, s.calls);
    std::printf("Resource stats: %.0f binds/s, %.2f stages/bind, %.2f with SRT walker (%zu of %zu "
                "shaders), readconst %.2f, dma %.2f, flat %.1f dw/bind; per bind: buffers "
                "reg %.2f mem %.2f mixed %.2f (written %.2f, formatted %.2f, special %.2f), "
                "images reg %.2f mem %.2f mixed %.2f (written %.2f), samplers reg %.2f mem %.2f "
                "mixed %.2f\n",
                s.calls / seconds, s.stages / c, s.walker_stages / c, s.walker_shaders.size(),
                s.shaders.size(), s.readconst_stages / c, s.dma_stages / c, s.flat_dwords / c,
                s.sharps[0][0] / c, s.sharps[0][1] / c, s.sharps[0][2] / c, s.buffers_written / c,
                s.buffers_formatted / c, s.special_buffers / c, s.sharps[1][0] / c,
                s.sharps[1][1] / c, s.sharps[1][2] / c, s.images_written / c, s.sharps[2][0] / c,
                s.sharps[2][1] / c, s.sharps[2][2] / c);
    s = {};
}
} // namespace

bool Rasterizer::BindResources(const Pipeline* pipeline) {
    BB_SECTION(BindResources);
    NoteResStats(pipeline);
    {
        // bbport BB_HLE_STATS=1 (diagnostics): how often the compute shader substitutions fire.
        static const bool hle_stats = std::getenv("BB_HLE_STATS") != nullptr;
        // BB_HLE_OFF=mask (experiment): 1 image copy, 2 metadata clear, 4 image clear, 8 fill run as the
        // game's shaders.
        static const u32 hle_off = [] {
            const char* env = std::getenv("BB_HLE_OFF");
            return env ? u32(std::strtoul(env, nullptr, 0)) : 0u;
        }();
        static const bool copy_log = std::getenv("BB_IMAGE_COPY_LOG") != nullptr;
        if ((hle_off & 1) && copy_log) {
            IsComputeImageCopy(pipeline, true);
        }
        const int which = !(hle_off & 1) && IsComputeImageCopy(pipeline)   ? 1
                          : !(hle_off & 2) && IsComputeMetaClear(pipeline) ? 2
                          : !(hle_off & 4) && IsComputeImageClear(pipeline) ? 3
                          : !(hle_off & 8) && IsComputeFill(pipeline)       ? 4
                                                                             : 0;
        if (hle_stats) {
            static std::array<u64, 5> counts{};
            static auto last = std::chrono::steady_clock::now();
            ++counts[which];
            if (std::chrono::steady_clock::now() - last > std::chrono::seconds(5)) {
                last = std::chrono::steady_clock::now();
                std::printf("HLE stats (5 s): image copy %llu, meta clear %llu, image clear %llu, "
                            "fill %llu, other binds %llu\n",
                            (unsigned long long)counts[1], (unsigned long long)counts[2],
                            (unsigned long long)counts[3], (unsigned long long)counts[4],
                            (unsigned long long)counts[0]);
                counts = {};
            }
        }
        if (which) {
            return false;
        }
    }

    set_write_index = 0;
    set_writes.clear();
    buffer_infos.clear();
    image_infos.clear();
    // bbport: G-buffer passes sample material textures with the temporal upscaler's negative
    // bias, so it restores the detail of the output's mip level (FSR guides: log2(render /
    // output) - 1; TemporalUpscaler::SceneMipBias). Shadows, post-processing and UI keep the
    // guest's bias.
    sampler_lod_bias = 0.0f;
    pipeline_is_compute = pipeline->IsCompute();
    // (A title: Metaphor's G-buffer has four color targets and its figures' second pass two, so
    // with Bloodborne's five the bias was never set and textures were sampled for the small picture.
    // Live: graphics.state scene_mip_bias.)
    const int least_targets =
        !title_upscaler ? 5
        : BbLive::scene_mip_bias.load(std::memory_order_relaxed) == 0 ? 9 : 2;
    if (!pipeline->IsCompute() && !BbToggle::Disabled(BbToggle::SceneMipBias) &&
        !IntoWorld(static_cast<const GraphicsPipeline*>(pipeline)->GetGraphicsKey()) && // PORT-PAD3: drawn at full size
        std::popcount(static_cast<const GraphicsPipeline*>(pipeline)->GetGraphicsKey().mrt_mask &
                      0xff) >= least_targets) {
        sampler_lod_bias = title_upscaler ? title_upscaler->MipBias() : upscaler->SceneMipBias();
        // Each value once: passes at both sizes alternate within a frame (samplers are kept by
        // their bias, so nothing is made anew).
        static std::array<float, 8> reported{};
        static u32 count = 0;
        if (sampler_lod_bias != 0.0f && count < reported.size() &&
            std::find(reported.begin(), reported.begin() + count, sampler_lod_bias) ==
                reported.begin() + count) {
            reported[count++] = sampler_lod_bias;
            std::printf("Upscaler: scene texture LOD bias %.2f\n", sampler_lod_bias);
        }
    }

    bool uses_dma = false;

    static const bool stats = std::getenv("BB_FRAME_STATS") != nullptr;
    if (stats && ((helper_full + helper_partial + helper_serial) & 1023) == 0) {
        static auto window = std::chrono::steady_clock::now();
        const auto now = std::chrono::steady_clock::now();
        if (now - window >= std::chrono::seconds(5)) {
            window = now;
            const double forks = std::max<double>(1, helper_full + helper_partial);
            std::printf("Texture helper: %llu binds in parallel, %llu partly, %llu serial; "
                        "per fork %.0f cycles helper task, %.0f cycles GPU thread wait\n",
                        static_cast<unsigned long long>(helper_full),
                        static_cast<unsigned long long>(helper_partial),
                        static_cast<unsigned long long>(helper_serial),
                        bind_helper.task_cycles.exchange(0) / forks,
                        bind_helper.wait_cycles / forks);
            bind_helper.wait_cycles = 0;
            helper_full = helper_partial = helper_serial = 0;
        }
    }

    // Bind resource buffers and textures.
    Shader::Backend::Bindings binding{};
    push_data = MakeUserData(Regs());
    if (!HelperEligible(pipeline)) {
        ++helper_serial;
        for (const auto* stage : pipeline->GetStages()) {
            if (!stage) {
                continue;
            }
            set_writes.resize(set_writes.size() + stage->buffers.size() + stage->images.size() +
                              stage->samplers.size());
            stage->PushUd(binding, push_data);
            const PreparedStage* prepared = FindPreparedStage(*stage);
            BindBuffers(*stage, prepared, binding, push_data, set_write_index);
            BindTextures(*stage, prepared, binding, set_write_index, needs_barrier);
            uses_dma |= stage->uses_dma;
        }
    } else {
        // bbport: textures on the helper, buffers here. Without mip arrays every stage's
        // descriptors are [buffers][images][samplers], one each, so both sides know their
        // binding numbers and descriptor write slots up front.
        struct BufferStage {
            const Shader::Info* info;
            const PreparedStage* prepared;
            Shader::Backend::Bindings binding;
            u32 write_index;
        };
        std::array<BufferStage, Shader::MaxStageTypes> buffer_stages;
        auto& task = texture_task;
        task.count = 0;
        task.completed = 0;
        task.barrier = false;
        for (const auto* stage : pipeline->GetStages()) {
            if (!stage) {
                continue;
            }
            const u32 num_buffers = static_cast<u32>(stage->buffers.size());
            const u32 num_descriptors =
                num_buffers + static_cast<u32>(stage->images.size() + stage->samplers.size());
            set_writes.resize(set_writes.size() + num_descriptors);
            stage->PushUd(binding, push_data);
            const PreparedStage* prepared = FindPreparedStage(*stage);
            buffer_stages[task.count] = {stage, prepared, binding, set_write_index};
            auto texture_binding = binding;
            texture_binding.buffer += num_buffers;
            texture_binding.unified += num_buffers;
            task.stages[task.count] = {stage, prepared, texture_binding,
                                       set_write_index + num_buffers};
            ++task.count;
            binding.buffer += num_buffers;
            binding.unified += num_descriptors;
            set_write_index += num_descriptors;
            uses_dma |= stage->uses_dma;
        }
        bind_helper.Fork(&RunTextureTask, this);
        for (u32 i = 0; i < task.count; ++i) {
            auto& stage = buffer_stages[i];
            BindBuffers(*stage.info, stage.prepared, stage.binding, push_data, stage.write_index);
        }
        if (draw_inputs.pending && !BbToggle::Disabled(BbToggle::EarlyDrawInputs)) {
            ResolveVertexBuffers(draw_inputs.pipeline, draw_inputs.prepared);
            if (draw_inputs.is_indexed) {
                ResolveIndexBuffer(draw_inputs.index_offset);
            }
            draw_inputs.resolved = true;
        }
        bind_helper.Join();
        needs_barrier |= task.barrier;
        ++(task.completed == task.count ? helper_full
                                        : task.completed ? helper_partial : helper_serial);
        // Stages the helper left (an image needing work that records commands).
        for (u32 i = task.completed; i < task.count; ++i) {
            auto& stage = task.stages[i];
            u32 write_index = stage.write_index;
            BindTextures(*stage.info, stage.prepared, stage.binding, write_index, needs_barrier);
        }
    }

    if (uses_dma) {
        buffer_cache.SynchronizeDmaBuffers();
        fault_process_pending = true;
        draw_global_access = true; // bbport: reaches memory by address (copy hoisting)
    }

    return true;
}

void Rasterizer::BindVertexBuffers(const GraphicsPipeline* pipeline, const PreparedDraw* prepared) {
    ResolveVertexBuffers(pipeline, prepared);
    EmitVertexBuffers();
}

void Rasterizer::EmitVertexBuffers() {
    BB_SECTION(EmitVertexBuffers);
    // bbport: only the used entries go into the recording chunk (the static vectors hold 32 of
    // each: ~3 KiB copied per draw).
    auto& v = vertex_binds;
    const bool dynamic_input = instance.IsVertexInputDynamicState();
    const u32 num_buffers = v.num_buffers;
    scheduler.ReserveRecordData(
        v.bindings.size() * sizeof(v.bindings[0]) + v.attributes.size() * sizeof(v.attributes[0]) +
        num_buffers * (sizeof(vk::Buffer) + 3 * sizeof(vk::DeviceSize)) + 128);
    if (dynamic_input) {
        scheduler.Record([bindings = scheduler.RecordData(std::span<const vk::VertexInputBindingDescription2EXT>{v.bindings.data(), v.bindings.size()}),
                          attributes = scheduler.RecordData(std::span<const vk::VertexInputAttributeDescription2EXT>{
                              v.attributes.data(), v.attributes.size()})](
                             vk::CommandBuffer cmdbuf) {
            cmdbuf.setVertexInputEXT(bindings, attributes);
        });
    }
    if (num_buffers == 0) {
        return;
    }
    const auto buffers = scheduler.RecordData(std::span<const vk::Buffer>{v.host_buffers.data(), num_buffers});
    const auto offsets = scheduler.RecordData(std::span<const vk::DeviceSize>{v.host_offsets.data(), num_buffers});
    if (dynamic_input) {
        scheduler.Record([num_buffers, buffers, offsets](vk::CommandBuffer cmdbuf) {
            cmdbuf.bindVertexBuffers(0, num_buffers, buffers.data(), offsets.data());
        });
        return;
    }
    const auto sizes = scheduler.RecordData(std::span<const vk::DeviceSize>{v.host_sizes.data(), num_buffers});
    const auto strides = scheduler.RecordData(std::span<const vk::DeviceSize>{v.host_strides.data(), num_buffers});
    scheduler.Record([num_buffers, buffers, offsets, sizes, strides](vk::CommandBuffer cmdbuf) {
        cmdbuf.bindVertexBuffers2(0, num_buffers, buffers.data(), offsets.data(), sizes.data(),
                                  strides.data());
    });
}

void Rasterizer::ResolveVertexBuffers(const GraphicsPipeline* pipeline,
                                      const PreparedDraw* prepared) {
    BB_SECTION(ResolveVertexBuffers);
    const auto& regs = Regs();
    auto& v = vertex_binds;
    v.num_buffers = 0;
    v.host_buffers.clear();
    v.host_offsets.clear();
    v.host_sizes.clear();
    v.host_strides.clear();
    auto& attributes = v.attributes;
    auto& bindings = v.bindings;
    attributes.clear();
    bindings.clear();
    VertexInputs<vk::VertexInputBindingDivisorDescriptionEXT> divisors;
    VertexInputs<AmdGpu::Buffer> guest_buffers;
    // Inputs a draw-preparation worker read from the same registers and (verified) user data.
    const auto& fetch = pipeline->GetFetchShader();
    const PreparedVertexInputs* ready =
        prepared && prepared->vertex.valid && instance.IsVertexInputDynamicState() && fetch &&
                fetch->attributes.size() == prepared->vertex.count && !FrameCapture::Active() &&
                !BbToggle::Disabled(BbToggle::PreparedResources)
            ? &prepared->vertex
            : nullptr;
    if (ready) {
        attributes.assign(ready->attributes, ready->attributes + ready->count);
        bindings.assign(ready->bindings, ready->bindings + ready->count);
        guest_buffers.assign(ready->buffers, ready->buffers + ready->count);
        if (BbCeStats::Enabled() && packet_vsharps.size() == ready->count) {
            static u64 compared = 0, differed = 0;
            ++compared;
            differed += std::memcmp(ready->buffers, packet_vsharps.data(),
                                    ready->count * sizeof(AmdGpu::Buffer)) != 0;
            if ((compared & 0xFFFF) == 0) {
                std::printf("CE stats: prepared V#s differed from the packet's in %llu of %llu "
                            "draws\n",
                            (unsigned long long)differed, (unsigned long long)compared);
            }
        }
    } else {
        pipeline->GetVertexInputs(attributes, bindings, divisors, guest_buffers,
                                  regs.vgt_instance_step_rate_0, regs.vgt_instance_step_rate_1,
                                  packet_vsharps);
        if (BbCeStats::Enabled() && !packet_vsharps.empty()) {
            // What reading the V# tables here would have given instead (the old path).
            static u64 compared = 0, differed = 0;
            const auto& fetch = pipeline->GetFetchShader();
            const auto& vs = pipeline->GetStage(Shader::SwStage::Vertex);
            for (u32 i = 0; fetch && i < fetch->attributes.size() && i < packet_vsharps.size(); ++i) {
                ++compared;
                const auto now = fetch->attributes[i].GetSharp(vs);
                differed += std::memcmp(&now, &packet_vsharps[i], sizeof(now)) != 0;
            }
            if ((compared & 0xFFFF) == 0) {
                std::printf("CE stats: V#s read on the recording thread differed from the "
                            "packet's in %llu of %llu\n",
                            (unsigned long long)differed, (unsigned long long)compared);
            }
        }
    }

    if (bindings.empty()) {
        // If there are no bindings, there is nothing further to do.
        return;
    }
    if (motion_draw && !guest_buffers.empty()) {
        // Include every stream: identical position buffers can be paired with different
        // skinning/instance data. Index topology and base offsets are matched separately.
        motion_geometry = ready ? ready->buffers_hash
                                : XXH3_64bits(guest_buffers.data(),
                                              guest_buffers.size() * sizeof(AmdGpu::Buffer));
    }
    // Object motion research: vertex streams of G-buffer draws.
    if (FrameCapture::Active() && gbuffer_draw) {
        for (const auto& vb : guest_buffers) {
            char note[128];
            std::snprintf(note, sizeof(note), "\n  gb vb at %#llx size %u stride %u",
                          (unsigned long long)vb.base_address, u32(vb.GetSize()),
                          u32(vb.GetStride()));
            FrameCapture::Note(note);
        }
    }

    struct BufferRange {
        VAddr base_address;
        VAddr end_address;
        const VideoCore::Buffer* buffer;
        u64 offset;

        [[nodiscard]] size_t GetSize() const {
            return end_address - base_address;
        }
    };

    // Build list of ranges covering the requested buffers
    VertexInputs<BufferRange> ranges{};
    VertexInputs<BufferRange> ranges_merged{};
    if (ready) {
        for (u32 i = 0; i < ready->num_ranges; ++i) {
            ranges_merged.emplace_back(ready->ranges[i].base, ready->ranges[i].end);
        }
    } else {
        for (const auto& buffer : guest_buffers) {
            if (buffer.base_address != 0 && buffer.GetSize() > 0) {
                ranges.emplace_back(buffer.base_address, buffer.base_address + buffer.GetSize());
            }
        }
    }

    // Merge connecting ranges together
    if (!ranges.empty()) {
        std::ranges::sort(ranges, [](const BufferRange& lhv, const BufferRange& rhv) {
            return lhv.base_address < rhv.base_address;
        });
        ranges_merged.emplace_back(ranges[0]);
        for (auto range : ranges) {
            auto& prev_range = ranges_merged.back();
            if (prev_range.end_address < range.base_address) {
                ranges_merged.emplace_back(range);
            } else {
                prev_range.end_address = std::max(prev_range.end_address, range.end_address);
            }
        }
    }

    // Map buffers for merged ranges
    for (auto& range : ranges_merged) {
        const u64 size = memory->ClampRangeSize(range.base_address, range.GetSize());
        const BbUma::ClassScope vertex_class{BbUma::Class::Vertex}; // bbport BB_UMA
        std::tie(range.buffer, range.offset) =
            buffer_cache.ObtainBuffer(range.base_address, size, false);
        needs_barrier |= runtime.IsBufferAccessed(range.buffer, range.offset, size);
        hoist_notes.push_back({range.buffer, range.offset, size, false});
    }

    // Bind vertex buffers
    auto& host_buffers = v.host_buffers;
    auto& host_offsets = v.host_offsets;
    auto& host_sizes = v.host_sizes;
    auto& host_strides = v.host_strides;
    u32 stream_with_memory = 0;
    for (const auto& buffer : guest_buffers) {
        if (buffer.base_address != 0 && buffer.GetSize() > 0) {
            const auto host_buffer_info =
                ready ? ranges_merged.begin() + ready->range_index[stream_with_memory++]
                      : std::ranges::find_if(ranges_merged, [&](const BufferRange& range) {
                            return buffer.base_address >= range.base_address &&
                                   buffer.base_address < range.end_address;
                        });
            ASSERT(host_buffer_info != ranges_merged.cend());
            host_buffers.emplace_back(host_buffer_info->buffer->Handle());
            host_offsets.push_back(host_buffer_info->offset + buffer.base_address -
                                   host_buffer_info->base_address);
        } else {
            host_buffers.emplace_back(VK_NULL_HANDLE);
            host_offsets.push_back(0);
        }
        host_sizes.push_back(buffer.GetSize());
        host_strides.push_back(buffer.GetStride());
    }

    v.num_buffers = static_cast<u32>(guest_buffers.size());
}

void Rasterizer::BindIndexBuffer(u32 index_offset) {
    ResolveIndexBuffer(index_offset);
    EmitIndexBuffer();
}

void Rasterizer::EmitIndexBuffer() {
    scheduler.Record([handle = index_bind.handle, offset = index_bind.offset,
                      type = index_bind.type](vk::CommandBuffer cmdbuf) {
        cmdbuf.bindIndexBuffer(handle, offset, type);
    });
}

void Rasterizer::ResolveIndexBuffer(u32 index_offset) {
    BB_SECTION(ResolveIndexBuffer);
    const auto& regs = Regs();

    // Figure out index type and size.
    const bool is_index16 = regs.index_buffer_type.index_type == AmdGpu::IndexType::Index16;
    const vk::IndexType index_type = is_index16 ? vk::IndexType::eUint16 : vk::IndexType::eUint32;
    const u32 index_size = is_index16 ? sizeof(u16) : sizeof(u32);
    const VAddr index_address =
        regs.index_base_address.Address<VAddr>() + index_offset * index_size;

    // Bind index buffer.
    const u32 index_buffer_size = regs.num_indices * index_size;
    const auto [buffer, offset] = [&] {
        const BbUma::ClassScope index_class{BbUma::Class::Index}; // bbport BB_UMA
        return buffer_cache.ObtainBuffer(index_address, index_buffer_size, false);
    }();
    needs_barrier |= runtime.IsBufferAccessed(buffer, offset, index_buffer_size);
    // ResetBindings tracks graphics reads after the draw. Without this, an upload into a
    // mirrored index range could overtake the previous draw's fixed-function index fetches.
    bound_buffers.emplace_back(buffer, offset, index_buffer_size, false);
    index_bind = {buffer->Handle(), offset, index_type};
}

void Rasterizer::ResetBindings(bool is_compute) {
    for (auto& image_id : bound_images) {
        texture_cache.GetImage(image_id).binding = {};
    }
    // bbport: what this draw read and wrote, for the copies hoisted in front of its pass.
    if (scheduler.HoistWindowOpen()) {
        for (const auto [buffer, offset, size, is_written, guest] : bound_buffers) {
            if (buffer) {
                scheduler.NoteDrawBuffer(buffer, offset, size, is_written);
            } else {
                scheduler.NoteDrawGlobal(is_written);
            }
        }
        for (const auto& note : hoist_notes) {
            scheduler.NoteDrawBuffer(note.buffer, note.offset, note.size, note.is_written);
        }
        if (draw_global_access) {
            scheduler.NoteDrawGlobal(true);
        }
    }
    hoist_notes.clear();
    draw_global_access = false;
    for (const auto [buffer, offset, size, is_written, guest] : bound_buffers) {
        const auto dst_stage = is_compute ? vk::PipelineStageFlagBits2::eComputeShader
                                          : vk::PipelineStageFlagBits2::eAllGraphics;
        const auto write_flag =
            is_written ? vk::AccessFlagBits2::eShaderWrite : vk::AccessFlagBits2::eNone;
        if (!buffer) {
            // bbport BB_LAYER_MEMORY: a paged binding (any buffer of the game's memory).
            runtime.AccessGlobal(dst_stage, vk::AccessFlagBits2::eShaderRead | write_flag);
            continue;
        }
        if (guest != 0) {
            // Known by the game's address too: a paged read elsewhere needs no barrier for it
            // (Runtime::PagedReadNeedsBarrier).
            runtime.AccessGuestBuffer(buffer, offset, size, dst_stage,
                                      vk::AccessFlagBits2::eShaderRead | write_flag, guest);
            continue;
        }
        runtime.AccessBuffer(buffer, offset, size, dst_stage,
                             vk::AccessFlagBits2::eShaderRead | write_flag);
    }
    bound_images.clear();
    bound_buffers.clear();
    needs_barrier = false;
}

namespace {
// bbport BB_LAYER_MEMORY: the page table the info collection pass appends to every shader with
// guest buffers is not one of the shader's own (the HLE patterns below count those).
size_t ShaderBufferCount(const Shader::Info& info) {
    size_t count = info.buffers.size();
    if (count != 0 && !info.uses_dma &&
        info.buffers.back().buffer_type == Shader::BufferType::BdaPagetable) {
        --count;
    }
    return count;
}
} // namespace

bool Rasterizer::IsComputeMetaClear(const Pipeline* pipeline) {
    if (!pipeline->IsCompute()) {
        return false;
    }

    // Most of the time when a metadata is updated with a shader it gets cleared. It means
    // we can skip the whole dispatch and update the tracked state instead. Also, it is not
    // intended to be consumed and in such rare cases (e.g. HTile introspection, CRAA) we
    // will need its full emulation anyways.
    const auto& info = pipeline->GetStage(Shader::SwStage::Compute);

    // Assume if a shader reads metadata, it is a copy shader.
    for (const auto& desc : info.buffers) {
        const VAddr address = desc.GetSharp(info).base_address;
        if (!desc.IsSpecial() && !desc.is_written && texture_cache.IsMeta(address)) {
            return false;
        }
    }

    // Metadata surfaces are tiled and thus need address calculation to be written properly.
    // If a shader wants to encode HTILE, for example, from a depth image it will have to compute
    // proper tile address from dispatch invocation id. This address calculation contains an xor
    // operation so use it as a heuristic for metadata writes that are probably not clears.
    if (!info.has_bitwise_xor) {
        // Assume if a shader writes metadata without address calculation, it is a clear shader.
        for (const auto& desc : info.buffers) {
            const VAddr address = desc.GetSharp(info).base_address;
            if (!desc.IsSpecial() && desc.is_written && texture_cache.ClearMeta(address)) {
                // Assume all slices were updates
                LOG_TRACE(Render_Vulkan, "Metadata update skipped");
                return true;
            }
        }
    }
    return false;
}

bool Rasterizer::IsComputeImageCopy(const Pipeline* pipeline, bool dry_run) {
    const BbWriteLog::Scope writer{"compute done as copy"};
    if (!pipeline->IsCompute()) {
        return false;
    }

    // Ensure shader only has 2 bound buffers
    const auto& cs_pgm = CsRegs();
    const auto& info = pipeline->GetStage(Shader::SwStage::Compute);
    if (cs_pgm.num_thread_x.full != 64 || ShaderBufferCount(info) != 2 || !info.images.empty()) {
        return false;
    }

    // Those 2 buffers must both be formatted. One must be source and another destination.
    const auto& desc0 = info.buffers[0];
    const auto& desc1 = info.buffers[1];
    if (!desc0.is_formatted || !desc1.is_formatted || desc0.is_written == desc1.is_written) {
        return false;
    }

    // Buffers must have the same size and each thread of the dispatch must copy 1 dword of data
    const AmdGpu::Buffer buf0 = desc0.GetSharp(info);
    const AmdGpu::Buffer buf1 = desc1.GetSharp(info);
    if (buf0.GetSize() != buf1.GetSize() || cs_pgm.dim_x != (buf0.GetSize() / 256)) {
        return false;
    }

    // Find images the buffer alias
    const auto image0_id = texture_cache.FindImageFromRange(buf0.base_address, buf0.GetSize());
    if (!image0_id) {
        return false;
    }
    const auto image1_id =
        texture_cache.FindImageFromRange(buf1.base_address, buf1.GetSize(), false);
    if (!image1_id) {
        return false;
    }

    // Image copy must be valid
    VideoCore::Image& image0 = texture_cache.GetImage(image0_id);
    VideoCore::Image& image1 = texture_cache.GetImage(image1_id);
    // bbport: the buffers may run past the images (padding up to the next one: the light shafts'
    // 960x540 targets are copied as 0x241800 bytes of 0x240000, 5 times a frame): those bytes are
    // copied as a buffer (upstream bloodborne_pc 0.6, #204). The shader otherwise ran and wrote
    // 2.3 MiB a time, and the target was refreshed from there again.
    constexpr u64 MaxTail = 64_KB;
    const u64 image_size = image0.info.guest_size;
    if (image_size != image1.info.guest_size || image0.info.pitch != image1.info.pitch ||
        buf0.GetSize() < image_size || buf0.GetSize() - image_size > MaxTail ||
        image0.info.num_bits != image1.info.num_bits) {
        return false;
    }

    // Perform image copy
    VideoCore::Image& src_image = desc0.is_written ? image1 : image0;
    VideoCore::Image& dst_image = desc0.is_written ? image0 : image1;
    // bbport BB_IMAGE_COPY_LOG=1 (diagnostics): the copies this recognizes.
    static const bool copy_log = std::getenv("BB_IMAGE_COPY_LOG") != nullptr;
    if (copy_log) {
        static std::atomic<u32> printed{0};
        if (printed.fetch_add(1) < 40) {
            std::printf("Image copy: %#llx (%ux%u fmt %u flags %#x) -> %#llx (%ux%u fmt %u flags "
                        "%#x), %u bytes\n",
                        (unsigned long long)src_image.info.guest_address, src_image.info.size.width,
                        src_image.info.size.height, u32(src_image.info.pixel_format),
                        u32(src_image.flags), (unsigned long long)dst_image.info.guest_address,
                        dst_image.info.size.width, dst_image.info.size.height,
                        u32(dst_image.info.pixel_format), u32(dst_image.flags),
                        u32(buf0.GetSize()));
        }
    }
    if (dry_run) {
        return false;
    }
    runtime.CopyColorAndDepth(&src_image, &dst_image);
    if (const u64 tail = buf0.GetSize() - image_size) {
        const VAddr src_tail = src_image.info.guest_address + image_size;
        const VAddr dst_tail = dst_image.info.guest_address + image_size;
        const auto [src_buffer, src_offset] = buffer_cache.ObtainBuffer(src_tail, u32(tail), false);
        const auto [dst_buffer, dst_offset] = buffer_cache.ObtainBuffer(dst_tail, u32(tail), true);
        const vk::BufferCopy copy{src_offset, dst_offset, tail};
        runtime.CopyBuffer(src_buffer, dst_buffer, {&copy, 1});
        texture_cache.InvalidateMemoryFromGPU(dst_tail, tail, true);
    }
    return true;
}

namespace {
/// BB_IMAGE_CLEAR_LOG=1: why a clear shader went to the game's shader instead of a Vulkan clear,
/// once per reason and group count (upstream 0.8, #426). Reasons: 6 no cached image at the
/// target (named separately, once per address), 7 the cached image's format is not the one the
/// shader writes.
bool ImageClearLog() {
    static const bool log = [] {
        const char* env = std::getenv("BB_IMAGE_CLEAR_LOG");
        return env && *env && *env != '0';
    }();
    return log;
}

bool RejectClear(int reason, u32 dim_x) {
    if (ImageClearLog()) {
        static std::mutex mutex;
        static std::set<std::pair<int, u32>> told;
        std::scoped_lock lock{mutex};
        if (told.emplace(reason, dim_x).second) {
            std::printf("Image clear HLE: rejected at check %d (%u groups)\n", reason, dim_x);
        }
    }
    return false;
}
} // namespace

namespace {
/// BB_CS_TRACE=1 (diagnostics): what each compute shader is bound to, once for each shader, group
/// count and written buffer, and the first 1024 bytes of its code once (for llvm-mc -arch=amdgcn).
void TraceCompute(const Shader::Info& info, const AmdGpu::ComputeProgram& cs) {
    static const bool on = std::getenv("BB_CS_TRACE") != nullptr;
    if (!on) {
        return;
    }
    VAddr target = 0;
    for (const auto& desc : info.buffers) {
        if (!desc.IsSpecial() && desc.is_written) {
            target = desc.GetSharp(info).base_address;
            break;
        }
    }
    static std::mutex mutex;
    static std::set<std::tuple<u64, u32, VAddr>> told;
    static std::set<u64> code_told;
    std::scoped_lock lock{mutex};
    if (told.size() > 4000 || !told.emplace(info.pgm_hash, cs.NumWorkgroups(), target).second) {
        return;
    }
    std::string line = fmt::format("CS {:016x} groups {}x{}x{} threads {}x{}x{} images {}",
                                   info.pgm_hash, cs.dim_x, cs.dim_y, cs.dim_z,
                                   cs.num_thread_x.full, cs.num_thread_y.full,
                                   cs.num_thread_z.full, info.images.size());
    for (const auto& desc : info.buffers) {
        if (desc.IsSpecial()) {
            line += fmt::format(" | special {}", u32(desc.buffer_type));
            continue;
        }
        const AmdGpu::Buffer buf = desc.GetSharp(info);
        line += fmt::format(" | {}{} {:#x}+{:#x} stride {} fmt {}/{}", desc.is_written ? "W" : "R",
                            desc.is_formatted ? "f" : "", VAddr(buf.base_address), buf.GetSize(),
                            u32(buf.GetStride()), u32(buf.GetDataFmt()), u32(buf.GetNumberFmt()));
        if (!desc.is_written && buf.base_address && buf.GetSize() && buf.GetSize() <= 256) {
            const u32* words = reinterpret_cast<const u32*>(VAddr(buf.base_address));
            for (u32 i = 0; i < std::min<u32>(buf.GetSize() / 4, 12); ++i) {
                line += fmt::format(" {:08x}", words[i]);
            }
        }
    }
    std::printf("%s\n", line.c_str());
    if (code_told.emplace(info.pgm_hash).second) {
        const u32* code = reinterpret_cast<const u32*>(cs.Address<VAddr>());
        std::string hex;
        for (u32 i = 0; i < 256; ++i) {
            hex += fmt::format("{:08x} ", code[i]);
            if (code[i] == 0xbf810000) { // s_endpgm
                break;
            }
        }
        std::printf("CS code %016llx: %s\n", (unsigned long long)info.pgm_hash, hex.c_str());
    }
}
} // namespace

bool Rasterizer::IsComputeImageClear(const Pipeline* pipeline) {
    if (!pipeline->IsCompute()) {
        return false;
    }
    TraceCompute(pipeline->GetStage(Shader::SwStage::Compute), CsRegs());

    // Ensure shader only has 2 bound buffers
    const auto& cs_pgm = CsRegs();
    const auto& info = pipeline->GetStage(Shader::SwStage::Compute);
    if (cs_pgm.num_thread_x.full != 64 || ShaderBufferCount(info) != 2 || !info.images.empty()) {
        return false;
    }

    // From those 2 buffers, first must hold the clear vector and second the image being cleared
    const auto& desc0 = info.buffers[0];
    const auto& desc1 = info.buffers[1];
    if (desc0.is_formatted || !desc1.is_formatted || desc0.is_written || !desc1.is_written) {
        return false;
    }

    // First buffer must have size of vec4 and second the size of a single layer
    const AmdGpu::Buffer buf0 = desc0.GetSharp(info);
    const AmdGpu::Buffer buf1 = desc1.GetSharp(info);
    const u32 buf1_bpp = AmdGpu::NumBitsPerBlock(buf1.GetDataFmt());
    if (buf0.GetSize() != 16 || (cs_pgm.dim_x * 128ULL * (buf1_bpp / 8)) != buf1.GetSize()) {
        return false;
    }

    // The whole image, or one layer of an array or cube (the point lights' shadow cube is cleared
    // a face at a time: the game's shader alone wrote only memory, the faces kept older shadows
    // that showed as wedges of light). BB_CLEAR_LAYERS=0 takes whole images only.
    static const bool clear_layers = [] {
        const char* env = std::getenv("BB_CLEAR_LAYERS");
        return !env || *env != '0';
    }();
    VideoCore::ImageId image1_id =
        texture_cache.FindImageFromRange(buf1.base_address, buf1.GetSize(), false);
    u32 layer = 0;
    bool one_layer = false;
    if (clear_layers &&
        (!image1_id || texture_cache.GetImage(image1_id).info.guest_size != buf1.GetSize())) {
        image1_id = texture_cache.FindImageLayer(buf1.base_address, buf1.GetSize(), layer);
        one_layer = bool(image1_id);
    }
    if (!image1_id) {
        // No image: the clear shader has nothing to replace and writes the game's memory in
        // place (upstream 0.8, #426: an explicit limitation, the format guard below cannot fire
        // here). BB_IMAGE_CLEAR_LOG=1 names the target once.
        if (ImageClearLog()) {
            static std::mutex mutex;
            static std::set<std::pair<VAddr, u64>> told;
            std::scoped_lock lock{mutex};
            if (told.emplace(buf1.base_address, u64(buf1.GetSize())).second) {
                std::printf("Image clear HLE: no image at %#llx+%llu (the shader writes the "
                            "game's memory in place)\n",
                            (unsigned long long)buf1.base_address,
                            (unsigned long long)buf1.GetSize());
            }
        }
        return RejectClear(6, cs_pgm.dim_x);
    }

    // Image clear must be valid
    VideoCore::Image& image1 = texture_cache.GetImage(image1_id);
    if ((!one_layer && image1.info.guest_size != buf1.GetSize()) ||
        image1.info.num_bits != buf1_bpp || image1.info.props.is_depth) {
        return false;
    }

    // Compute clear only on a matching format (upstream 0.8, from godlyfast/bloodborne_pc
    // 006fa719 by Tim): vkCmdClearColorImage writes the color in the image's create format, and
    // the cached image may have been created in another format of the same size (R32Sfloat where
    // the game now writes R8G8B8A8Unorm: the SSR mask got the color as float bits and the blur
    // chain smeared the world after a load). Only the format the shader writes is replaced; a
    // mismatched or unmapped format runs the game's shader, which writes the game's memory, from
    // which the texture cache refreshes the image. BB_CLEAR_ANY_FORMAT=1 restores the old path
    // (upstream's experiment bit 262144 is AsyncFences in our BB_TOGGLE_FILE).
    static const bool any_format = [] {
        const char* env = std::getenv("BB_CLEAR_ANY_FORMAT");
        return env && *env == '1';
    }();
    const vk::Format requested =
        LiverpoolToVK::TrySurfaceFormat(buf1.GetDataFmt(), buf1.GetNumberFmt());
    if (!any_format &&
        (requested == vk::Format::eUndefined || requested != image1.info.pixel_format)) {
        return RejectClear(7, cs_pgm.dim_x); // the shader runs, as with BB_HLE_OFF=4
    }

    // Perform image clear
    const float* values = reinterpret_cast<float*>(buf0.base_address);
    const vk::ClearValue clear = {
        .color = {.float32 = std::array<float, 4>{values[0], values[1], values[2], values[3]}},
    };
    const VideoCore::SubresourceRange range =
        one_layer ? VideoCore::SubresourceRange{.base = {.level = 0, .layer = layer},
                                                .extent = {.levels = 1, .layers = 1}}
                  : VideoCore::SubresourceRange{.base = {.level = 0, .layer = 0},
                                                .extent = image1.info.resources};
    runtime.ClearImage(&image1, range, clear);
    return true;
}

/// The fill shaders of the PS4's graphics toolkit, one 32-bit word for each thread (seen in CUSA47038, which clears
/// its render targets with them; 17 of 48 ms of the chip's time in its first field scene):
///   025fcec3  target[i] = value               for i < count; constants: count, value
///   6998fb69  target[i] = source[i & mask]    for i < count; constants: count, mask
///   5afe0e08  target[i] = source[i % length]  for i < count; constants: count, length
/// Color images that start there are cleared (FillColor: only colors sure to give the same bits), other memory is filled
/// as a buffer.
bool Rasterizer::IsComputeFill(const Pipeline* pipeline) {
    const BbWriteLog::Scope writer{"compute done as fill"};
    if (!pipeline->IsCompute()) {
        return false;
    }
    const auto& info = pipeline->GetStage(Shader::SwStage::Compute);
    const auto kind = FillShader::KindOf(info.pgm_hash);
    if (!kind) {
        return false;
    }
    const bool direct = *kind == FillShader::Kind::Direct;
    const auto& cs = CsRegs();
    const size_t expected = direct ? 2 : 3;
    if (ShaderBufferCount(info) != expected || !info.images.empty() ||
        cs.num_thread_x.full != 64 || cs.dim_y != 1 || cs.dim_z != 1 || cs.start_x != 0) {
        return RejectClear(21, cs.dim_x);
    }
    const AmdGpu::Buffer constants = info.buffers[0].GetSharp(info);
    const AmdGpu::Buffer target = info.buffers[expected - 1].GetSharp(info);
    if (info.buffers[0].is_written || !info.buffers[expected - 1].is_written ||
        constants.GetSize() < 8 || target.GetStride() != 4 ||
        buffer_cache.IsRegionGpuModified(constants.base_address, 8)) {
        return RejectClear(22, cs.dim_x);
    }
    const u32* values = reinterpret_cast<const u32*>(VAddr(constants.base_address));
    const AmdGpu::Buffer source = direct ? AmdGpu::Buffer{} : info.buffers[1].GetSharp(info);
    const FillShader::Fill fill = FillShader::Decide(
        *kind, values[0], values[1], target.GetSize(), cs.dim_x,
        direct ? nullptr : reinterpret_cast<const u32*>(VAddr(source.base_address)),
        direct ? 0 : source.GetSize() / 4, direct ? 0 : source.GetStride(), [&](u64 words) {
            return !buffer_cache.IsRegionGpuModified(source.base_address, words * 4);
        });
    if (fill.reject) {
        return RejectClear(fill.reject, cs.dim_x);
    }
    const u64 size = fill.size;
    const std::array<u32, 4>& words = fill.words;
    const u64 word_count = fill.word_count; // the repeated pattern
    const std::span<const u32> repeated{words.data(), word_count};

    const VAddr address = target.base_address;
    boost::container::small_vector<VideoCore::ImageId, 4> images;
    bool clear = texture_cache.FindImagesToFill(address, size, images) && !images.empty();
    for (const VideoCore::ImageId id : images) {
        clear = clear && FillColor(texture_cache.GetImage(id).info.pixel_format, repeated);
    }
    if (!clear && word_count != 1) {
        return RejectClear(26, cs.dim_x); // a buffer fill writes one word
    }
    if (ImageClearLog()) {
        static std::mutex mutex;
        static std::set<std::tuple<VAddr, u64, u32, size_t>> told;
        std::scoped_lock lock{mutex};
        if (told.size() < 500 && told.emplace(address, size, words[0], images.size()).second) {
            std::printf("Fill HLE: %#llx+%#llx with %08x: %s (%zu images)\n",
                        (unsigned long long)address, (unsigned long long)size, words[0],
                        clear ? "image clear" : "buffer fill", images.size());
        }
    }
    if (clear) {
        for (const VideoCore::ImageId id : images) {
            VideoCore::Image& image = texture_cache.GetImage(id);
            runtime.ClearImage(&image,
                               VideoCore::SubresourceRange{.base = {.level = 0, .layer = 0},
                                                           .extent = image.info.resources},
                               vk::ClearValue{*FillColor(image.info.pixel_format, repeated)});
        }
        return true;
    }
    const auto [buffer, offset] = buffer_cache.ObtainBuffer(address, size, true);
    texture_cache.InvalidateMemoryFromGPU(address, size);
    runtime.FillBuffer(buffer, offset, size, words[0]);
    return true;
}

namespace {
// bbport: BB_TRACE_SHADER=hash[,hash...] (diagnostics) — the buffers those shaders bind: address,
// size, written or read, where the data is (in place: the game's memory over PCIe on a discrete
// GPU; VRAM; partly), how often; printed every 5 s.
void TraceShaderBinding(const Shader::Info& stage, VAddr addr, u64 size, bool written,
                        const VideoCore::BufferCache& cache) {
    static const std::vector<u64> hashes = [] {
        std::vector<u64> out;
        const char* env = std::getenv("BB_TRACE_SHADER");
        for (const char* at = env; at && *at;) {
            char* end = nullptr;
            out.push_back(std::strtoull(at, &end, 16));
            at = end && *end == ',' ? end + 1 : nullptr;
        }
        return out;
    }();
    if (hashes.empty() || std::ranges::find(hashes, stage.pgm_hash) == hashes.end()) {
        return;
    }
    const bool in_place = cache.IsInPlace(addr, size);
    const bool any_in_place = cache.IsAnyInPlace(addr, size);
    struct Key {
        u64 hash, addr, size;
        bool written;
        auto operator<=>(const Key&) const = default;
    };
    struct Entry {
        u64 count = 0;
        int place = 0; // 0 VRAM, 1 in place, 2 partly
    };
    static std::mutex mutex;
    static std::map<Key, Entry> entries;
    static auto report = std::chrono::steady_clock::now();
    std::scoped_lock lk{mutex};
    auto& entry = entries[{stage.pgm_hash, addr, size, written}];
    ++entry.count;
    entry.place = in_place ? 1 : any_in_place ? 2 : 0;
    const auto now = std::chrono::steady_clock::now();
    if (now - report < std::chrono::seconds(5)) {
        return;
    }
    report = now;
    static constexpr const char* Places[] = {"VRAM", "in place", "partly in place"};
    for (const auto& [key, value] : entries) {
        std::printf("Shader %016llx binds %#llx+%#llx %s, %s, x%llu (uses_dma %d)\n",
                    (unsigned long long)key.hash, (unsigned long long)key.addr,
                    (unsigned long long)key.size, key.written ? "written" : "read",
                    Places[value.place], (unsigned long long)value.count, int(stage.uses_dma));
    }
    entries.clear();
}
} // namespace

bool Rasterizer::SmaaPatched(const Shader::Info& stage) const {
    return title_upscaler && title_upscaler->SmaaSize() != SceneResolution::Size{} && // PORT-PAD3
           BbSmaaSize::Program(stage.pgm_hash);
}

// PORT-PAD3: SMAA's weights pass samples the edges at normalized coordinates plus offsets of whole texels. An offset
// makes a binding `needs_native`, right for a shader that counts in the full size's texels; this one, whose constants
// are those of the drawn size, wants texels of the picture the edges were drawn into. From the stretched copy the
// searches along an edge and the crossings at its ends came out wrong: steps stayed, thin lines became dotted.
bool Rasterizer::SmaaReadsSmall(const Shader::Info& stage) const {
    if (!BbSmaaSize::Program(stage.pgm_hash) || !title_upscaler || !title_upscaler->SmaaReadsSmall()) {
        return false;
    }
    static bool told = false;
    if (!std::exchange(told, true)) {
        std::printf("SMAA reads its edges at the drawn size\n");
    }
    return true;
}

bool Rasterizer::SmaaConstants(const Shader::Info& stage, const PreparedStage* prepared, u32 buffer_index,
                               const RingBinding* ring, u64 alignment) {
    const auto& desc = stage.buffers[buffer_index];
    if (!SmaaPatched(stage) || desc.IsSpecial() || desc.is_written || desc.is_formatted) {
        return false;
    }
    VAddr address = 0;
    u64 size = 0;
    if (ring) {
        address = ring->address;
        size = ring->size;
    } else {
        const auto vsharp = prepared ? prepared->buffer_sharps[buffer_index] : desc.GetSharp(stage);
        address = vsharp.base_address;
        size = vsharp.GetSize();
    }
    if (!address || size < 4 || size > BbSmaaSize::MaxBytes || !memory->IsValidGpuMapping(address, size)) {
        return false;
    }
    std::array<u32, BbSmaaSize::MaxBytes / 4> words{};
    std::memcpy(words.data(), reinterpret_cast<const void*>(address), size);
    const unsigned written = BbSmaaSize::Patch(words.data(), size / 4, title_upscaler->SmaaSize());
    static u32 told = 0;
    if (told < 6) {
        ++told;
        std::printf("SMAA at the drawn size: program %08llx, %llu bytes of constants, %u written over\n",
                    (unsigned long long)stage.pgm_hash, (unsigned long long)size, written);
        if (written == 0) { // what it does hold, to see the form
            std::printf("SMAA constants:");
            for (u64 i = 0; i < std::min<u64>(size / 4, 24); ++i) {
                std::printf(" %g", std::bit_cast<float>(words[i]));
            }
            std::printf("\n");
        }
    }
    auto& stream = buffer_cache.GetStreamBuffer();
    const u64 offset = stream.Copy(words.data(), size, std::max<u64>(alignment, instance.UniformMinAlignment()));
    buffer_infos.emplace_back(stream.Handle(), offset, size);
    return true;
}

void Rasterizer::BindBuffers(const Shader::Info& stage, const PreparedStage* prepared,
                             Shader::Backend::Bindings& binding,
                             Shader::PushData& push_data, u32& write_index) {
    BB_SECTION(BindBuffers);
    const u64 alignment = instance.StorageMinAlignment();
    // bbport BB_UMA: a read-only binding of this stage over memory a written binding of the same
    // stage also covers is never read in place: the write goes to copy mode's copy (written
    // bindings are not shared), and a read of the game's memory beside it would miss what the
    // shader writes during the dispatch (copy mode reads and writes the same copy). Later draws
    // see the range GPU-modified and take the copy anyway.
    boost::container::small_vector<std::pair<VAddr, VAddr>, 4> uma_written;
    if (VideoCore::UmaActive() &&
        (BbUma::ClassAllowed(BbUma::Class::Constant) || BbUma::ClassAllowed(BbUma::Class::Texel))) {
        for (u32 i = 0; i < stage.buffers.size(); ++i) {
            const auto& d = stage.buffers[i];
            if (!d.is_written || d.IsSpecial()) {
                continue;
            }
            const auto sharp = prepared ? prepared->buffer_sharps[i] : d.GetSharp(stage);
            if (sharp.base_address != 0 && sharp.GetSize() != 0) {
                uma_written.emplace_back(sharp.base_address, sharp.base_address + sharp.GetSize());
            }
        }
    }
    const auto uma_overlaps_written = [&](VAddr address, u64 size) {
        for (const auto& [from, to] : uma_written) {
            if (address < to && from < address + size) {
                return true;
            }
        }
        return false;
    };
    for (u32 buffer_index = 0; buffer_index < stage.buffers.size(); ++buffer_index) {
        const auto& desc = stage.buffers[buffer_index];
        const RingBinding* ring = num_ring_stages ? FindRingBinding(stage, buffer_index) : nullptr;
        if (ring && !SmaaPatched(stage)) {
            // Copied by the GPU command thread into the constant ring (read-only).
            if (!desc.IsSpecial()) {
                if (title_upscaler && stage.sw_stage != Shader::SwStage::Compute &&
                    ring->size >= 208 && ring->size <= 320 &&
                    memory->IsValidGpuMapping(ring->address, 0)) {
                    title_upscaler->OnConstants(reinterpret_cast<const float*>(ring->address),
                                                ring->size);
                }
                if (ring->size == 864 && gbuffer_draw &&
                    memory->IsValidGpuMapping(ring->address, 0)) {
                    camera_motion->OnConstants(reinterpret_cast<const float*>(ring->address));
                }
                push_data.AddOffset(binding.buffer, 0);
            }
            buffer_infos.emplace_back(constant_ring->Handle(), ring->offset, ring->size);
        } else if (desc.IsSpecial()) {
            if (desc.buffer_type == Shader::BufferType::GdsBuffer) {
                const auto* gds_buf = buffer_cache.GetGdsBuffer();
                buffer_infos.emplace_back(gds_buf->Handle(), 0, gds_buf->SizeBytes());
                needs_barrier |= runtime.IsBufferAccessed(gds_buf, 0, gds_buf->SizeBytes());
                hoist_notes.push_back({gds_buf, 0, gds_buf->SizeBytes(), true});
            } else if (desc.buffer_type == Shader::BufferType::Flatbuf) {
                auto& vk_buffer = buffer_cache.GetStreamBuffer();
                const u32 ubo_size = stage.FlatUserData().size() * sizeof(u32);
                if (FrameCapture::Active()) {
                    FrameCapture::Buffer(stage.pgm_hash, binding.buffer, 0,
                                         stage.FlatUserData().data(), ubo_size);
                }
                const u64 offset =
                    vk_buffer.Copy(stage.FlatUserData().data(), ubo_size, alignment);
                buffer_infos.emplace_back(vk_buffer.Handle(), offset, ubo_size);
            } else if (desc.buffer_type == Shader::BufferType::ClipPlanes) {
                // Permutations compiled without enabled planes never read the buffer, so the
                // declared binding is satisfied with a null descriptor instead of a copy.
                if (Regs().clipper_control.user_clip_plane_enable == 0) {
                    buffer_infos.emplace_back(VK_NULL_HANDLE, 0, VK_WHOLE_SIZE);
                } else {
                    auto& vk_buffer = buffer_cache.GetStreamBuffer();
                    std::array<float, AmdGpu::NUM_CLIP_PLANES * 4> planes{};
                    for (u32 i = 0; i < AmdGpu::NUM_CLIP_PLANES; ++i) {
                        const auto& plane = Regs().clip_user_data[i];
                        planes[i * 4 + 0] = std::bit_cast<float>(plane.data_x);
                        planes[i * 4 + 1] = std::bit_cast<float>(plane.data_y);
                        planes[i * 4 + 2] = std::bit_cast<float>(plane.data_z);
                        planes[i * 4 + 3] = std::bit_cast<float>(plane.data_w);
                    }
                    const u32 ubo_size = static_cast<u32>(sizeof(planes));
                    const u64 offset = vk_buffer.Copy(planes.data(), ubo_size, alignment);
                    buffer_infos.emplace_back(vk_buffer.Handle(), offset, ubo_size);
                }
            } else if (desc.buffer_type == Shader::BufferType::BdaPagetable) {
                const auto* bda_buffer = buffer_cache.GetBdaPageTableBuffer();
                buffer_infos.emplace_back(bda_buffer->Handle(), 0, bda_buffer->SizeBytes());
                hoist_notes.push_back({bda_buffer, 0, bda_buffer->SizeBytes(), false});
            } else if (desc.buffer_type == Shader::BufferType::FaultBuffer) {
                const auto* fault_buffer = buffer_cache.GetFaultBuffer();
                buffer_infos.emplace_back(fault_buffer->Handle(), 0, fault_buffer->SizeBytes());
                hoist_notes.push_back({fault_buffer, 0, fault_buffer->SizeBytes(), true});
            } else if (desc.buffer_type == Shader::BufferType::SharedMemory) {
                const auto& cs_program = CsRegs();
                const u64 lds_size = u64(cs_program.SharedMemSize()) * cs_program.NumWorkgroups();
                auto& lds_buffer = buffer_cache.GetLdsBuffer(lds_size);
                const auto [data, offset] = lds_buffer.Map(lds_size, alignment);
                ASSERT_MSG(data, "LDS emulation memory of {} bytes does not fit", lds_size);
                std::memset(data, 0, lds_size);
                lds_buffer.Commit();
                buffer_infos.emplace_back(lds_buffer.Handle(), offset, lds_size);
            } else {
                UNREACHABLE_MSG("Unexpected buffer type {}", u32(desc.buffer_type));
            }
        } else if (SmaaConstants(stage, prepared, buffer_index, ring, alignment)) {
            // bbport: the drawn size in place of the full one (bbport_smaa_size.h).
            push_data.AddOffset(binding.buffer, 0);
            bound_buffers.emplace_back(nullptr, 0, 0, false);
        } else {
            const auto vsharp =
                prepared ? prepared->buffer_sharps[buffer_index] : desc.GetSharp(stage);
            if (title_upscaler && stage.sw_stage != Shader::SwStage::Compute &&
                vsharp.GetSize() >= 208 && vsharp.GetSize() <= 320 &&
                memory->IsValidGpuMapping(vsharp.base_address, 0)) {
                title_upscaler->OnConstants(reinterpret_cast<const float*>(vsharp.base_address),
                                            vsharp.GetSize());
            }
            if (vsharp.GetSize() == 864 && gbuffer_draw &&
                memory->IsValidGpuMapping(vsharp.base_address, 0)) {
                camera_motion->OnConstants(reinterpret_cast<const float*>(vsharp.base_address));
            }
            // Object motion research: the vertex shader buffers of G-buffer draws.
            if (FrameCapture::Active() && gbuffer_draw && stage.sw_stage == Shader::SwStage::Vertex &&
                vsharp.base_address != 0 && memory->IsValidGpuMapping(vsharp.base_address, 0)) {
                const auto* f = reinterpret_cast<const float*>(vsharp.base_address);
                char note[192];
                std::snprintf(note, sizeof(note),
                              "\n  gb vs %08x slot %u at %#llx size %u stride %u: %g %g %g %g",
                              u32(stage.pgm_hash), binding.buffer,
                              (unsigned long long)vsharp.base_address, u32(vsharp.GetSize()),
                              u32(vsharp.GetStride()), f[0], f[1], f[2], f[3]);
                FrameCapture::Note(note);
            }
            if (FrameCapture::Active() && vsharp.base_address != 0 && vsharp.GetSize() != 0 &&
                memory->IsValidGpuMapping(vsharp.base_address, 0)) {
                FrameCapture::Buffer(stage.pgm_hash, binding.buffer, vsharp.base_address,
                                     reinterpret_cast<const void*>(vsharp.base_address),
                                     memory->ClampRangeSize(vsharp.base_address, vsharp.GetSize()));
            }
            if (vsharp.base_address == 0 || vsharp.GetSize() == 0) {
                buffer_infos.emplace_back(VK_NULL_HANDLE, 0, VK_WHOLE_SIZE);
            } else if (Shader::IsPagedBuffer(VideoCore::BufferCache::LayerPagedActive(), vsharp)) {
                // bbport BB_LAYER_MEMORY: nearly all memory as one buffer: the shader reaches it
                // through the page table; the descriptor holds its record. It may touch any
                // buffer of the game's memory: barriers before it, and after it if it writes.
                const auto [record, record_offset] = buffer_cache.LayerPagedRecord(
                    vsharp.base_address, vsharp.GetSize(), desc.is_written);
                // BB_LAYER_PAGED_STATS=1: paged bindings per shader, every 5 s.
                static const bool paged_stats = std::getenv("BB_LAYER_PAGED_STATS") != nullptr;
                if (paged_stats) {
                    static std::map<std::pair<u64, u64>, std::pair<u64, u64>> counts;
                    static u32 printed = 0;
                    auto& c = counts[{stage.pgm_hash,
                                      (vsharp.base_address << 1) | u64(desc.is_written)}];
                    ++c.first;
                    c.second = vsharp.GetSize();
                    const u32 now = BbStats::coarse_second.load(std::memory_order_relaxed);
                    if (now - printed >= 5) {
                        printed = now;
                        for (const auto& [key, value] : counts) {
                            std::printf("Paged binding: shader %016llx buffer %#llx+%#llx %s: %llu "
                                        "in 5 s\n",
                                        (unsigned long long)key.first,
                                        (unsigned long long)(key.second >> 1),
                                        (unsigned long long)value.second,
                                        (key.second & 1) ? "written" : "read",
                                        (unsigned long long)value.first);
                        }
                        counts.clear();
                    }
                }
                push_data.AddOffset(binding.buffer, 0);
                buffer_infos.emplace_back(record->Handle(), record_offset, 32);
                bound_buffers.emplace_back(nullptr, 0, 0, desc.is_written);
                if (desc.is_written) {
                    texture_cache.InvalidateMemoryFromGPU(
                        vsharp.base_address,
                        memory->ClampRangeSize(vsharp.base_address, vsharp.GetSize()));
                }
                // bbport (upstream 0.7 + 0.8, from bine): a paged read waits for a barrier only
                // after a write that may be over its range (a page-table write, a write of
                // unknown address, a binding's write there); a paged write always does.
                // BB_PAGED_READ_RANGES=0 or experiment bit 64: always, as before.
                needs_barrier |= desc.is_written ||
                                 runtime.PagedReadNeedsBarrier(vsharp.base_address,
                                                               vsharp.GetSize()) ||
                                 BbToggle::Experiment(64);
            } else {
                const u64 size = memory->ClampRangeSize(vsharp.base_address, vsharp.GetSize());
                if (size != vsharp.GetSize()) {
                    LOG_ERROR(Render, "Clamped size from {} to {} for stage {:#x}",
                              vsharp.GetSize(), size, stage.pgm_hash);
                }
                // bbport BB_UMA: every guest buffer is a storage buffer descriptor here; by use:
                // formatted = texel, written = storage, the rest (read-only) = constant.
                const BbUma::ClassScope buffer_class{
                    desc.is_written ? (desc.is_formatted ? BbUma::Class::Texel : BbUma::Class::Storage)
                    : !uma_written.empty() && uma_overlaps_written(vsharp.base_address, size)
                        ? BbUma::Class::None // see uma_written above
                    : desc.is_formatted ? BbUma::Class::Texel
                                        : BbUma::Class::Constant};
                const BbWriteLog::Scope writer{
                    stage.hw_stage == Shader::HwStage::Compute ? "compute shader" : "draw shader",
                    stage.pgm_hash};
                const auto [buffer, offset] = buffer_cache.ObtainBuffer(
                    vsharp.base_address, size, desc.is_written, desc.is_formatted);
                TraceShaderBinding(stage, vsharp.base_address, size, desc.is_written, buffer_cache);
                // bbport: a uniform buffer at the uniform alignment too (the shader adds the
                // rest from the push data, as for storage buffers where those need it).
                const u64 buffer_alignment =
                    desc.is_uniform ? std::max<u64>(alignment, instance.UniformMinAlignment())
                                    : alignment;
                u64 offset_aligned = Common::AlignDown(offset, buffer_alignment);
                u64 adjust = offset - offset_aligned;
                const VideoCore::Buffer* bound = buffer;
                if (adjust != 0 && desc.is_uniform &&
                    pipeline_cache.GetProfile().uniform_offsets_zero) {
                    // bbport BB_UBO=2: the shader reads from the binding's start. Small CPU
                    // constants are streamed aligned already; this is for the others.
                    const auto [copy, at] = buffer_cache.CopyAligned(
                        buffer, offset, std::min<u64>(size, instance.MaxUniformBufferRange()));
                    static bool told = false;
                    if (!std::exchange(told, true)) {
                        std::printf("GPU: BB_UBO=2 copies unaligned constants (first: shader "
                                    "%016llx, %llu bytes)\n",
                                    (unsigned long long)stage.pgm_hash, (unsigned long long)size);
                    }
                    needs_barrier |= runtime.IsBufferAccessed(copy, at, size);
                    bound = copy;
                    offset_aligned = at;
                    adjust = 0;
                }
                if (adjust % 4 != 0) {
                    LOG_WARNING(Render_Vulkan, "Buffer binding in shader {:#x} isn't dword aligned",
                                stage.pgm_hash);
                }
                push_data.AddOffset(binding.buffer, adjust);
                // bbport BB_LAYER_MEMORY: a huge binding may come back cut at the end of its
                // guest chunk's buffer.
                buffer_infos.emplace_back(
                    bound->Handle(), offset_aligned,
                    std::min<u64>(size + adjust, bound->SizeBytes() - offset_aligned));
                bound_buffers.emplace_back(buffer, offset, size, desc.is_written,
                                           vsharp.base_address);
                if (desc.is_written) {
                    // Raw storage-buffer writes can also make an aliased cached image stale.
                    texture_cache.InvalidateMemoryFromGPU(vsharp.base_address, size);
                    if (mesh_lod) {
                        mesh_lod->Written(vsharp.base_address, size);
                    }
                }
                const bool wait = runtime.IsBufferAccessed(buffer, offset, size, desc.is_written);
                // BB_BARRIER_WHY=<shader hash> (diagnostics, upstream 0.8): the bindings that make
                // that shader's draws wait, the first 40.
                static const u64 barrier_why = [] {
                    const char* env = std::getenv("BB_BARRIER_WHY");
                    return env ? std::strtoull(env, nullptr, 16) : 0ull;
                }();
                if (barrier_why && stage.pgm_hash == barrier_why && wait && !needs_barrier) {
                    static u32 told = 0;
                    if (told++ < 40) {
                        std::printf("Barrier why %016llx: binding %u %#llx+%llu %s: after a %s "
                                    "(buffer %p+%llu)\n",
                                    (unsigned long long)stage.pgm_hash, binding.buffer,
                                    (unsigned long long)vsharp.base_address,
                                    (unsigned long long)size,
                                    desc.is_written ? "written" : "read",
                                    runtime.IsBufferAccessed(buffer, offset, size, false)
                                        ? "write"
                                        : "read",
                                    (const void*)buffer, (unsigned long long)offset);
                    }
                }
                needs_barrier |= wait;
            }
        }

        auto& set_write = set_writes[write_index++];
        set_write.dstSet = VK_NULL_HANDLE;
        set_write.dstBinding = binding.unified++;
        set_write.dstArrayElement = 0;
        set_write.descriptorCount = 1;
        set_write.descriptorType = vk::DescriptorType::eStorageBuffer;
        if (desc.is_uniform) {
            // bbport: a constant buffer the shader declares as a uniform buffer: at most the
            // device's uniform range (the shader's block is 64 KiB; the offset is aligned for
            // both kinds, see PipelineCache's profile).
            set_write.descriptorType = vk::DescriptorType::eUniformBuffer;
            auto& info = buffer_infos.back();
            if (info.buffer && info.range != VK_WHOLE_SIZE) {
                info.range = std::min<vk::DeviceSize>(info.range, instance.MaxUniformBufferRange());
            }
        }
        set_write.pBufferInfo = &buffer_infos.back();
        ++binding.buffer;
    }
}

Rasterizer::ImageDescCacheEntry& Rasterizer::CachedImageDescEntry(const AmdGpu::Image& sharp,
                                                                   const Shader::ImageResource& res,
                                                                   u64 hash) {
    std::array<u64, 4> key;
    std::memcpy(key.data(), &sharp, sizeof(key));
    const u32 flags = u32(res.is_written) | u32(res.is_depth) << 1 | u32(res.is_array) << 2;
    // Two-way set associative: a frame binds a few thousand distinct T#s.
    auto* set = &image_desc_cache[(hash % (image_desc_cache.size() / 2)) * 2];
    const auto matches = [&](const ImageDescCacheEntry& e) {
        return e.flags == flags && e.sharp == key;
    };
    const bool disabled = BbToggle::Disabled(BbToggle::ImageDescCache);
    ImageDescCacheEntry* slot = nullptr;
    if (!disabled && matches(set[0])) {
        slot = &set[0];
    } else if (!disabled && matches(set[1])) {
        slot = &set[1];
    } else {
        // Replace the least recently used way that no binding of this call points at.
        slot = set[0].last_use <= set[1].last_use ? &set[0] : &set[1];
        if (slot->pinned == bind_epoch) {
            slot = slot == &set[0] ? &set[1] : &set[0];
        }
        if (slot->pinned == bind_epoch) {
            slot = &image_desc_overflow.emplace_back();
        }
    }
    slot->last_use = ++desc_use_counter;
    auto& entry = *slot;
    if (entry.flags != flags || entry.sharp != key ||
        BbToggle::Disabled(BbToggle::ImageDescCache)) {
        entry.desc = VideoCore::TextureCache::ImageDesc{sharp, res};
        entry.sharp = key;
        entry.flags = flags;
        entry.found_generation = ~0ULL;
        entry.view_memo = {};
    }
    return entry;
}

void Rasterizer::BindTextures(const Shader::Info& stage, const PreparedStage* prepared,
                              Shader::Backend::Bindings& binding, u32& write_index,
                              bool& barrier, bool on_helper) {
    BB_SECTION(BindTextures);
    const u32 first_image_idx = image_infos.size();
    TextureSet* set_slot = nullptr;
    if (!on_helper && BindTexturesFromSet(stage, prepared, first_image_idx, barrier, set_slot)) {
        // Descriptor writes: one per image (no mip arrays in a memoized set).
        for (u32 i = 0; i < stage.images.size(); ++i) {
            auto& set_write = set_writes[write_index++];
            set_write.dstSet = VK_NULL_HANDLE;
            set_write.dstBinding = binding.unified++;
            set_write.dstArrayElement = 0;
            set_write.descriptorCount = 1;
            set_write.descriptorType = vk::DescriptorType::eSampledImage;
            set_write.pImageInfo = &image_infos[first_image_idx + i];
        }
        BindSamplers(stage, prepared, binding, write_index);
        return;
    }
    image_bindings.clear();
    image_binding_entries.clear();
    image_desc_overflow.clear();
    image_desc_storage.clear();
    ++bind_epoch;
    // To emulate storing to explicit mip levels, build a descriptor array with each mip level.
    boost::container::small_vector<u32, 8> image_descriptor_array_sizes;
    // TextureSetMemo: what this call resolves, to remember when the set qualifies.
    std::array<TextureSetEntry, TextureSet::MaxImages> resolved{};
    bool set_ok = set_slot != nullptr;
    // SampleSceneProxies: bindings that may read a reduced scene proxy instead of the native
    // image (normalized sampling only; see Shader::ImageResource::needs_native).
    boost::container::small_vector<bool, 16> binding_proxy_ok;
    const bool sample_proxies = !BbToggle::Disabled(BbToggle::SampleSceneProxies) &&
                                !on_helper && scene_targets->Reduced();
    const bool offsets_small = sample_proxies && SmaaReadsSmall(stage); // PORT-PAD3

    for (u32 image_index = 0; image_index < stage.images.size(); ++image_index) {
        const auto& image_desc = stage.images[image_index];
        const auto tsharp =
            prepared ? prepared->image_sharps[image_index] : image_desc.GetSharp(stage);
        // bbport: a hash lookup per texture per draw for a diagnostic only.
        static const bool warn_meta = std::getenv("BB_WARN_META_TEXTURE") != nullptr;
        if (warn_meta && texture_cache.IsMeta(tsharp.Address())) {
            LOG_WARNING(Render_Vulkan, "Unexpected metadata read by a shader (texture)");
        }

        const auto data_fmt = tsharp.GetDataFmt();
        const auto num_fmt = tsharp.GetNumberFmt();
        if (tsharp.Address() == 0 || data_fmt == AmdGpu::DataFormat::FormatInvalid) {
            image_bindings.emplace_back(VideoCore::ImageId{}, &image_desc_storage.emplace_back());
            image_binding_entries.push_back(nullptr);
            binding_proxy_ok.push_back(false);
            image_descriptor_array_sizes.push_back(1);
            continue;
        }

        if (!memory->IsValidGpuMapping(tsharp.Address(), 0) ||
            !IsKnownFormat(data_fmt, num_fmt)) {
            LOG_WARNING(Render_Vulkan,
                        "Rejecting invalid T# address={:#x}, pitch={}, width={}, "
                        "data_format={}, num_format={}",
                        tsharp.Address(), tsharp.pitch, tsharp.width, static_cast<u32>(data_fmt),
                        static_cast<u32>(num_fmt));
            image_bindings.emplace_back(VideoCore::ImageId{}, &image_desc_storage.emplace_back());
            image_binding_entries.push_back(nullptr);
            binding_proxy_ok.push_back(false);
            image_descriptor_array_sizes.push_back(1);
            continue;
        }

        const Shader::MipStorageFallbackMode mip_fallback_mode = image_desc.mip_fallback_mode;
        // Same as image_desc.NumBindings(stage), without fetching the T# again.
        const u32 num_bindings =
            mip_fallback_mode == Shader::MipStorageFallbackMode::DynamicIndex
                ? static_cast<u32>(tsharp.last_level - tsharp.base_level + 1)
                : 1u;
        const bool proxy_candidate = sample_proxies && num_bindings == 1 &&
                                     (!image_desc.needs_native || offsets_small) && !image_desc.is_written &&
                                     mip_fallback_mode == Shader::MipStorageFallbackMode::None;

        auto& desc_entry =
            prepared ? CachedImageDescEntry(tsharp, image_desc, prepared->image_hashes[image_index])
                     : CachedImageDescEntry(tsharp, image_desc);
        // BB_SCENE_DEBUG: proxied scene targets this binding reads at the native size, and why.
        const auto debug_native = [&](const VideoCore::Image& image) {
            if (!scene_debug_frame || proxy_candidate || !image.scene_proxy) return;
            std::printf("Scene native read: %s %016llx %s %ux%u needs_native %d written %d "
                        "bindings %u mip_fallback %d\n",
                        stage.sw_stage == Shader::SwStage::Compute ? "cs" : "gfx",
                        (unsigned long long)stage.pgm_hash,
                        vk::to_string(image.info.pixel_format).c_str(), image.info.size.width,
                        image.info.size.height, int(image_desc.needs_native),
                        int(image_desc.is_written), num_bindings, int(mip_fallback_mode));
        };
        for (auto i = 0; i < num_bindings; i++) {
            // bbport: a plain binding (no mip override) of the same T# resolves to the same image
            // while no image was registered or unregistered.
            if (mip_fallback_mode == Shader::MipStorageFallbackMode::None &&
                desc_entry.found_generation == texture_cache.RegistryGeneration() &&
                !BbToggle::Disabled(BbToggle::TextureBindingMemo)) {
                desc_entry.pinned = bind_epoch;
                auto& [image_id, _] =
                    image_bindings.emplace_back(desc_entry.found_id, &desc_entry.found_desc);
                image_binding_entries.push_back(&desc_entry);
                binding_proxy_ok.push_back(proxy_candidate);
                texture_cache.MarkFound(image_id);
                auto* image = &texture_cache.GetImage(image_id);
                if (auto depth_image_id = texture_cache.GetAssociatedDepth(*image)) {
                    image_id = depth_image_id;
                    image = &texture_cache.GetImage(image_id);
                }
                debug_native(*image);
                if (image->binding.is_bound) {
                    image->binding.force_general |= image_desc.is_written;
                }
                image->binding.is_bound = 1u;
                continue;
            }
            auto& desc = image_desc_storage.emplace_back(desc_entry.desc);
            auto& [image_id, _] = image_bindings.emplace_back(VideoCore::ImageId{}, &desc);
            image_binding_entries.push_back(nullptr);
            binding_proxy_ok.push_back(proxy_candidate);

            if (mip_fallback_mode == Shader::MipStorageFallbackMode::ConstantIndex) {
                ASSERT(num_bindings == 1);
                desc.view_info.range.base.level += image_desc.constant_mip_index;
                desc.view_info.range.extent.levels = 1;
            } else if (mip_fallback_mode == Shader::MipStorageFallbackMode::DynamicIndex) {
                desc.view_info.range.base.level += i;
                desc.view_info.range.extent.levels = 1;
            }

            const u64 generation = texture_cache.RegistryGeneration();
            image_id = texture_cache.FindImage(desc);
            if (mip_fallback_mode == Shader::MipStorageFallbackMode::None &&
                generation == texture_cache.RegistryGeneration() &&
                desc_entry.pinned != bind_epoch) {
                desc_entry.found_generation = generation;
                desc_entry.found_id = image_id;
                desc_entry.found_desc = desc;
                desc_entry.view_memo = {};
            }
            auto* image = &texture_cache.GetImage(image_id);
            if (auto depth_image_id = texture_cache.GetAssociatedDepth(*image)) {
                // If this image has an associated depth image, it's a stencil attachment.
                // Redirect the access to the actual depth-stencil buffer.
                image_id = depth_image_id;
                image = &texture_cache.GetImage(image_id);
            }
            debug_native(*image);
            if (image->binding.is_bound) {
                // The image is already bound. In case if it is about to be used as storage we
                // need to force general layout on it.
                image->binding.force_general |= image_desc.is_written;
            }
            image->binding.is_bound = 1u;
        }

        image_descriptor_array_sizes.push_back(num_bindings);
    }

    // Second pass to re-bind images that were updated after binding
    for (u32 binding_index = 0; binding_index < image_bindings.size(); ++binding_index) {
        auto& [image_id, desc_ptr] = image_bindings[binding_index];
        auto* memo_entry = image_binding_entries[binding_index];
        const auto& desc = *desc_ptr;
        bool is_storage = desc.type == VideoCore::TextureCache::BindingType::Storage;
        if (!image_id) {
            image_infos.emplace_back(VK_NULL_HANDLE, VK_NULL_HANDLE, vk::ImageLayout::eGeneral);
        } else {
            if (auto& old_image = texture_cache.GetImage(image_id);
                old_image.binding.needs_rebind) {
                old_image.binding = {};
                auto& rebind_desc = image_desc_storage.emplace_back(desc);
                desc_ptr = &rebind_desc;
                image_id = texture_cache.FindImage(rebind_desc);
                memo_entry = nullptr;
                set_ok = false;
            }

            bound_images.emplace_back(image_id);

            auto& image = texture_cache.GetImage(image_id);
            auto& image_view = texture_cache.FindTexture(
                image_id, desc, memo_entry ? &memo_entry->view_memo : nullptr, !on_helper);
            const auto binding = image.binding;

            // bbport: a proxied scene image sampled with normalized coordinates reads the proxy:
            // no resample to the native size (the native image is not touched).
            if (binding_proxy_ok[binding_index] && !is_storage && !binding.force_general &&
                !binding.is_target &&
                !(upscaler->Enabled() && upscaler->RedirectsSampled(image_id))) {
                if (const auto proxy = scene_targets->SampleProxy(image, desc.view_info)) {
                    if (scene_debug_frame) [[unlikely]] {
                        std::printf("Scene proxy read: %s %016llx %s %ux%u\n",
                                    stage.sw_stage == Shader::SwStage::Compute ? "cs" : "gfx",
                                    (unsigned long long)stage.pgm_hash,
                                    vk::to_string(image.info.pixel_format).c_str(),
                                    image.info.size.width, image.info.size.height);
                    }
                    image.usage.texture = 1u;
                    image_infos.emplace_back(VK_NULL_HANDLE, proxy->view, proxy->layout);
                    if (set_ok && binding_index < resolved.size()) {
                        resolved[binding_index] = {image_id, proxy->view, image.backing,
                                                   desc.view_info.range, true};
                    }
                    ++proxy_samples;
                    continue;
                }
            }
            // The image is either bound as storage in a separate descriptor or bound as render
            // target in feedback loop. Depth images are excluded because they can't be bound as
            // storage and feedback loop doesn't make sense for them
            if ((binding.force_general || binding.is_target) && !image.info.props.is_depth) {
                if (instance.IsAttachmentFeedbackLoopLayoutSupported() && image.binding.is_target) {
                    barrier |= runtime.Transit(
                        &image, vk::ImageLayout::eAttachmentFeedbackLoopOptimalEXT,
                        vk::PipelineStageFlagBits2::eAllGraphics, vk::AccessFlagBits2::eShaderRead);
                } else {
                    barrier |= runtime.Transit(
                        &image, vk::ImageLayout::eGeneral, vk::PipelineStageFlagBits2::eAllCommands,
                        vk::AccessFlagBits2::eShaderRead | vk::AccessFlagBits2::eShaderWrite);
                }
            } else {
                if (is_storage) {
                    barrier |= runtime.Transit(
                        &image, vk::ImageLayout::eGeneral, vk::PipelineStageFlagBits2::eAllCommands,
                        vk::AccessFlagBits2::eShaderRead | vk::AccessFlagBits2::eShaderWrite,
                        desc.view_info.range);
                } else {
                    const auto new_layout = image.info.props.is_depth
                                                ? vk::ImageLayout::eDepthStencilReadOnlyOptimal
                                                : vk::ImageLayout::eShaderReadOnlyOptimal;
                    barrier |= runtime.Transit(
                        &image, new_layout, vk::PipelineStageFlagBits2::eAllCommands,
                        vk::AccessFlagBits2::eShaderRead, desc.view_info.range);
                }
            }
            image.usage.storage |= is_storage;
            if (is_storage) {
                image.NoteGpuWritten(); // bbport BB_UMA
            }
            image.usage.texture |= !is_storage;
            if (FrameCapture::Active()) {
                FrameCapture::Sampled(image.info, is_storage);
            }

            vk::ImageView view = *image_view.image_view;
            vk::ImageLayout layout = image.backing->state.layout;
            if (upscaler->Enabled()) {
                // bbport: the display pass reads the upscaled frame (scaled presets).
                upscaler->RedirectSampled(image_id, image_view.info, view, layout);
            }
            image_infos.emplace_back(VK_NULL_HANDLE, view, layout);
            if (set_ok && binding_index < resolved.size()) {
                resolved[binding_index] = {image_id, *image_view.image_view, image.backing,
                                           desc.view_info.range};
                set_ok = !is_storage && !binding.force_general && !binding.is_target;
            }
        }
    }
    if (set_ok && image_bindings.size() == stage.images.size()) {
        // Remember the set: the same T#s resolve the same way while no image is (un)registered.
        set_slot->generation = texture_cache.RegistryGeneration();
        set_slot->scene_generation = scene_targets->Generation();
        set_slot->count = static_cast<u32>(stage.images.size());
        std::copy_n(resolved.begin(), set_slot->count, set_slot->entries.begin());
    } else if (set_slot) {
        set_slot->key = 0;
    }

    u32 image_info_idx = first_image_idx;
    u32 image_binding_idx = 0;
    for (u32 array_size : image_descriptor_array_sizes) {
        const auto& desc = *image_bindings[image_binding_idx].second;
        const bool is_storage = desc.type == VideoCore::TextureCache::BindingType::Storage;
        auto& set_write = set_writes[write_index++];
        set_write.dstSet = VK_NULL_HANDLE;
        set_write.dstBinding = binding.unified;
        set_write.dstArrayElement = 0;
        set_write.descriptorCount = array_size;
        set_write.descriptorType =
            is_storage ? vk::DescriptorType::eStorageImage : vk::DescriptorType::eSampledImage;
        set_write.pImageInfo = &image_infos[image_info_idx];

        image_info_idx += array_size;
        image_binding_idx += array_size;
        binding.unified += array_size;
    }

    BindSamplers(stage, prepared, binding, write_index);
}

// bbport: the PS4 build samples most scene textures with little or no anisotropic filtering.
// Behind the temporal upscaler the output shows the detail of the output's mip level, and
// surfaces seen at a grazing angle (stairs, floors, walls along the view) stay blurred.
// Mipmapped linear samplers of graphics draws get BB_ANISO (16; 0 = the game's) times.
void Rasterizer::ForceAnisotropy(AmdGpu::Sampler& sharp, bool is_depth) const {
    static const int forced = [] {
        const char* value = std::getenv("BB_ANISO");
        return value ? std::atoi(value) : title_is_bloodborne() ? 16 : 0;
    }();
    if (!is_depth && !pipeline_is_compute) {
        // The game's filters, once per kind: min filter, mip filter, ratio.
        static std::atomic<u64> seen{0};
        const u32 kind = u32(sharp.xy_min_filter.Value()) * 3 * 5 + u32(sharp.mip_filter.Value()) * 5 +
                         u32(sharp.max_aniso.Value());
        if (kind < 64 && !(seen.fetch_or(1ull << kind) & (1ull << kind))) {
            std::printf("Sampler: game uses min filter %u, mip filter %u, anisotropy %.0fx\n",
                        u32(sharp.xy_min_filter.Value()), u32(sharp.mip_filter.Value()),
                        sharp.MaxAniso());
        }
    }
    if (forced <= 1 || is_depth || pipeline_is_compute || BbToggle::Disabled(BbToggle::ForcedAniso) ||
        sharp.mip_filter == AmdGpu::MipFilter::None ||
        (sharp.xy_min_filter != AmdGpu::Filter::Bilinear &&
         sharp.xy_min_filter != AmdGpu::Filter::AnisoLinear)) {
        return;
    }
    const auto ratio = forced >= 16 ? AmdGpu::AnisoRatio::Sixteen
        : forced >= 8 ? AmdGpu::AnisoRatio::Eight
        : forced >= 4 ? AmdGpu::AnisoRatio::Four : AmdGpu::AnisoRatio::Two;
    if (AmdGpu::IsAnisoFilter(sharp.xy_min_filter) && sharp.MaxAniso() >= forced) {
        return;
    }
    sharp.xy_min_filter.Assign(AmdGpu::Filter::AnisoLinear);
    if (sharp.xy_mag_filter == AmdGpu::Filter::Bilinear) {
        sharp.xy_mag_filter.Assign(AmdGpu::Filter::AnisoLinear);
    }
    sharp.max_aniso.Assign(ratio);
}

void Rasterizer::BindSamplers(const Shader::Info& stage, const PreparedStage* prepared,
                              Shader::Backend::Bindings& binding, u32& write_index) {
    for (u32 sampler_index = 0; sampler_index < stage.samplers.size(); ++sampler_index) {
        const auto& sampler = stage.samplers[sampler_index];
        auto ssharp =
            prepared ? prepared->sampler_sharps[sampler_index] : sampler.GetSharp(stage);
        ForceAnisotropy(ssharp, sampler.is_depth);
        const auto vk_sampler = texture_cache.GetSampler(
            ssharp, Regs().ta_bc_base, sampler.is_depth, sampler.is_depth ? 0.0f : sampler_lod_bias);
        image_infos.emplace_back(vk_sampler, VK_NULL_HANDLE, vk::ImageLayout::eGeneral);
        auto& set_write = set_writes[write_index++];
        set_write.dstSet = VK_NULL_HANDLE;
        set_write.dstBinding = binding.unified++;
        set_write.dstArrayElement = 0;
        set_write.descriptorCount = 1;
        set_write.descriptorType = vk::DescriptorType::eSampler;
        set_write.pImageInfo = &image_infos.back();
    }
}

Rasterizer::BeginSignature Rasterizer::MakeBeginSignature(const GraphicsPipeline* pipeline) const {
    const auto& key = pipeline->GetGraphicsKey();
    const auto& regs = Regs();
    BeginSignature sig;
    const u32 num_color = std::bit_width(key.mrt_mask);
    for (u32 cb = 0; cb < num_color && cb < AmdGpu::NUM_COLOR_BUFFERS; ++cb) {
        sig.ids[cb] = cb_descs[cb].first;
        if (cb_descs[cb].first) {
            sig.views[cb] = cb_descs[cb].second.view_info;
        }
        sig.color_samples[cb] = key.color_samples[cb];
    }
    sig.ids[AmdGpu::NUM_COLOR_BUFFERS] = db_desc.first;
    if (db_desc.first) {
        sig.views[AmdGpu::NUM_COLOR_BUFFERS] = db_desc.second.view_info;
    }
    sig.mrt_mask = key.mrt_mask;
    sig.num_samples = key.num_samples;
    sig.motion = key.motion_vectors;
    sig.scene_started = scene_started;
    sig.raster_scaling = RasterScaling();
    sig.upscaler_state = upscaler->RedirectState();
    sig.generation = texture_cache.RegistryGeneration();
    std::memcpy(&sig.depth_control, &regs.depth_control, sizeof(u32));
    sig.depth_valid = regs.depth_buffer.DepthValid();
    sig.stencil_valid = regs.depth_buffer.StencilValid();
    return sig;
}

bool Rasterizer::BindTexturesFromSet(const Shader::Info& stage, const PreparedStage* prepared,
                                     u32 first_image_idx, bool& barrier, TextureSet*& slot) {
    const u32 count = static_cast<u32>(stage.images.size());
    if (!prepared || count == 0 || count > TextureSet::MaxImages ||
        BbToggle::Disabled(BbToggle::TextureSetMemo) || FrameCapture::Active() ||
        scene_debug_frame) { // every read is to be told
        return false;
    }
    for (const auto& image : stage.images) {
        if (image.is_written || image.mip_fallback_mode != Shader::MipStorageFallbackMode::None) {
            return false;
        }
    }
    u64 key = XXH3_64bits_withSeed(prepared->image_hashes, count * sizeof(u64),
                                   reinterpret_cast<u64>(&stage));
    key |= 1; // 0 marks an empty slot
    auto& set = texture_sets[key % texture_sets.size()];
    slot = &set;
    const u64 generation = texture_cache.RegistryGeneration();
    const bool match = set.key == key && set.stage == &stage && set.count == count &&
                       set.generation == generation &&
                       set.scene_generation == scene_targets->Generation() &&
                       std::equal(set.hashes.begin(), set.hashes.begin() + count,
                                  prepared->image_hashes);
    if (!match) {
        ++texture_set_why[set.key != key ? 0 : set.generation != generation ? 1 : 3];
        ++texture_set_misses;
        set.key = key;
        set.stage = &stage;
        set.count = 0;
        set.generation = ~0ull;
        std::copy_n(prepared->image_hashes, count, set.hashes.begin());
        return false;
    }
    const bool offsets_small = SmaaReadsSmall(stage); // PORT-PAD3 (its key may change between two frames)
    // Every image still has the backing its view belongs to and needs no refresh.
    for (u32 i = 0; i < count; ++i) {
        const auto& entry = set.entries[i];
        if (!entry.id) {
            continue;
        }
        const auto& image = texture_cache.GetImage(entry.id);
        // Proxy entries need a current proxy; native entries of a proxied image go through
        // BindTextures, which may sample the proxy instead.
        const bool proxies_on = !BbToggle::Disabled(BbToggle::SampleSceneProxies);
        if (image.backing != entry.backing || image.binding.needs_rebind ||
            image.binding.is_target || !texture_cache.IsUpToDate(entry.id) ||
            (entry.proxy ? !proxies_on || (stage.images[i].needs_native && !offsets_small) ||
                               !scene_targets->ProxyCurrent(image, entry.range.base.level,
                                                            entry.range.extent.levels)
                         : image.scene_proxy && proxies_on) ||
            (upscaler->Enabled() && upscaler->RedirectsSampled(entry.id))) {
            ++texture_set_why[2];
            ++texture_set_misses;
            set.generation = ~0ull;
            return false;
        }
    }
    ++texture_set_hits;
    slot = nullptr;
    for (u32 i = 0; i < count; ++i) {
        const auto& entry = set.entries[i];
        if (!entry.id) {
            image_infos.emplace_back(VK_NULL_HANDLE, VK_NULL_HANDLE, vk::ImageLayout::eGeneral);
            continue;
        }
        texture_cache.MarkFound(entry.id);
        auto& image = texture_cache.GetImage(entry.id);
        image.binding.is_bound = 1u;
        bound_images.emplace_back(entry.id);
        image.usage.texture = 1u;
        if (entry.proxy) {
            image_infos.emplace_back(VK_NULL_HANDLE, entry.view,
                                     scene_targets->PrepareSample(image, entry.range.base.level));
            ++proxy_samples;
            continue;
        }
        const auto new_layout = image.info.props.is_depth
                                    ? vk::ImageLayout::eDepthStencilReadOnlyOptimal
                                    : vk::ImageLayout::eShaderReadOnlyOptimal;
        barrier |= runtime.Transit(&image, new_layout, vk::PipelineStageFlagBits2::eAllCommands,
                                   vk::AccessFlagBits2::eShaderRead, entry.range);
        image_infos.emplace_back(VK_NULL_HANDLE, entry.view, image.backing->state.layout);
    }
    (void)first_image_idx;
    return true;
}

/// bbport: whether the draw may change the depth or stencil of its target. A reduced depth that is only read (the
/// effects after the scene test against it) does not make the game's full-size copy stale: no resolve for the next
/// reader. Bloodborne as before; BB_PROXY_DEPTH_READS=0 or depth_reads=0 by hand: every use counts as a write.
static bool DepthMayChange(const AmdGpu::Regs& regs, bool depth_clear, bool stencil_clear) {
    static const bool started = [] {
        const char* env = std::getenv("BB_PROXY_DEPTH_READS");
        return !(env && env[0] == '0') && !title_is_bloodborne();
    }();
    const int live = BbLive::depth_reads.load(std::memory_order_relaxed);
    if (live < 0 ? !started : live == 0) {
        return true;
    }
    return depth_clear || stencil_clear ||
           (regs.depth_control.depth_write_enable && regs.depth_buffer.DepthValid()) ||
           (regs.depth_control.stencil_enable && regs.depth_buffer.StencilValid());
}

std::optional<std::pair<SceneTargets::Target, vk::Extent2D>> Rasterizer::ShownProxy(
    const VideoCore::Image& image, const VideoCore::ImageViewInfo& info) {
    if (!title_upscaler || !title_upscaler->DrawnSmall()) {
        return std::nullopt;
    }
    const auto target = scene_targets->SampleProxy(image, info);
    if (!target) {
        return std::nullopt;
    }
    const auto size = scene_targets->ProxySize(image);
    return std::pair{*target, vk::Extent2D{size.width, size.height}};
}

RenderState Rasterizer::BeginRendering(const GraphicsPipeline* pipeline) {
    // PORT-PAD3: for every word, also when the render state below is the last draw's (the memo skips the full path).
    world_row_height = world_layer && world_layer->Rows() > 1 && IntoWorld(pipeline->GetGraphicsKey()) ? s32(world_layer->Size().height) : 0;
    world_row = 0;
    BB_SECTION(BeginRendering);
    // bbport: RenderStateMemo (see BeginMemo).
    const bool memo_on = !BbToggle::Disabled(BbToggle::RenderStateMemo) && !FrameCapture::Active();
    if (BbStats::enabled && ((begin_memo_hits + begin_memo_misses) & 0x3FFFF) == 0x3FFFF) {
        std::printf("Render state memo: %llu hits, %llu misses; texture sets: %llu hits, %llu "
                    "misses\n",
                    static_cast<unsigned long long>(begin_memo_hits),
                    static_cast<unsigned long long>(begin_memo_misses),
                    static_cast<unsigned long long>(texture_set_hits),
                    static_cast<unsigned long long>(texture_set_misses));
        std::printf("  texture set misses: other key %llu, generation %llu, image check %llu, "
                    "other %llu\n",
                    (unsigned long long)texture_set_why[0], (unsigned long long)texture_set_why[1],
                    (unsigned long long)texture_set_why[2], (unsigned long long)texture_set_why[3]);
        std::printf("  scene proxies sampled directly: %llu bindings\n",
                    static_cast<unsigned long long>(proxy_samples));
        proxy_samples = 0;
        texture_set_why = {};
        begin_memo_hits = begin_memo_misses = texture_set_hits = texture_set_misses = 0;
    }
    BeginSignature signature;
    if (memo_on) {
        signature = MakeBeginSignature(pipeline);
        const auto& regs = Regs();
        bool usable = begin_memo.valid && scheduler.IsRenderingWith(begin_memo.state) &&
                      !regs.depth_render_control.depth_clear_enable &&
                      !regs.depth_render_control.stencil_clear_enable &&
                      signature == begin_memo.signature;
        for (const auto id : signature.ids) {
            if (usable && id) {
                const auto& image = texture_cache.GetImage(id);
                usable = !image.binding.is_bound && !image.binding.needs_rebind;
            }
        }
        // A pass made for a depth that is only read is not taken over by a draw that writes it.
        if (usable && begin_memo.depth_read && DepthMayChange(regs, false, false)) {
            usable = false;
        }
        if (usable) {
            ++begin_memo_hits;
            attachment_feedback_loop = false;
            push_data.scene_size = begin_memo.scene_size;
            target_scale = begin_memo.target_scale;
            ui_placement = begin_memo.ui_placement;
            return begin_memo.state;
        }
        ++begin_memo_misses;
    }
    begin_memo.valid = false;
    proxy_depth_read = false;
    RenderState state = BeginRenderingFull(pipeline);
    if (memo_on && !attachment_feedback_loop) {
        // (is_clear of the depth attachment shares its bytes with has_depth.)
        bool clears = state.depth_stencil_attachment.depth_clear ||
                      state.depth_stencil_attachment.stencil_clear;
        for (u32 i = 0; i < state.num_color_attachments; ++i) {
            clears |= state.color_attachments[i].is_clear != 0;
        }
        if (!clears) {
            // Recomputed after the full path: it may have started the scene (scene_started).
            begin_memo = {true, MakeBeginSignature(pipeline), state, push_data.scene_size,
                          target_scale, ui_placement, proxy_depth_read};
        }
    }
    return state;
}

RenderState Rasterizer::BeginRenderingFull(const GraphicsPipeline* pipeline) {
    attachment_feedback_loop = false;
    using VulkanUpscalerTarget = TemporalUpscaler::Target;
    VulkanUpscalerTarget redirect{};
    bool color_redirected = false, depth_redirected = false;
    std::pair<u32, u32> guest_extent{1, 1};
    std::pair<vk::ImageView, vk::ImageLayout> original_color{};
    const auto& regs = Regs();
    const auto& key = pipeline->GetGraphicsKey();
    if (std::popcount(key.mrt_mask & 0x7f) >= 5 && db_desc.first &&
        scene_targets->EligibleScene(texture_cache.GetImage(db_desc.first))) scene_started = true;
    if (title_upscaler && title_upscaler->SceneStarted()) scene_started = true;
    // A proxy attachment cannot represent MSAA or a feedback loop that reads the
    // same image through the guest's native descriptor during this draw.
    // Below 1080p the whole frame is reduced without an upscaler, what follows the scene with one (bbport_output.h).
    const bool whole = title_upscaler && title_upscaler->DrawnSmall();
    bool reduced = BbOutput::Reduce(RasterScaling(), whole, scene_started, IntoWorld(key) ? 1 : key.num_samples);
    // BB_SCENE_DEBUG=<file>: once the file exists, why the passes of one frame keep the
    // native size (see NoteFrameStart).
    const bool debug_pass = scene_debug_frame && scene_started;
    std::string why;
    if (debug_pass) {
        why = fmt::format("pass vs {:08x} ps {:08x} mrt {:#x} samples {} raster_scaling {}:",
                          pipeline->GetStage(Shader::SwStage::Vertex).pgm_hash,
                          key.mrt_mask ? pipeline->GetStage(Shader::SwStage::Fragment).pgm_hash
                                       : 0,
                          key.mrt_mask, u32(key.num_samples), RasterScaling());
    }
    // Only this pass's attachments: slots past the mask's width keep earlier passes' targets,
    // often the G-buffer images the lighting passes sample (bound), which kept those native.
    const u32 num_attachments = BbToggle::Disabled(BbToggle::SceneAttachmentsOnly)
                                    ? u32(cb_descs.size())
                                    : u32(std::bit_width(key.mrt_mask));
    // All attachments of a reduced pass share one proxy size (scene or half resolution).
    std::optional<SceneResolution::Size> pass_size;
    const auto same_size = [&](const VideoCore::Image& image, u32 level) {
        const auto proxy = scene_targets->ProxySize(image, level);
        if (!pass_size) pass_size = proxy;
        return *pass_size == proxy;
    };
    for (u32 cb = 0; cb < num_attachments; ++cb) {
        const auto& [id, desc] = cb_descs[cb];
        if (id) {
            const auto& image = texture_cache.GetImage(id);
            // Mip levels of eligible chains have their own proxies (SceneTargets::Get).
            if (!scene_targets->Eligible(image) || image.binding.is_bound ||
                image.binding.needs_rebind || desc.view_info.range.base.layer ||
                !same_size(image, desc.view_info.range.base.level)) reduced = false;
            if (debug_pass) {
                why += fmt::format(" [{} {}x{} eligible {} bound {} rebind {} level {} layer {}]",
                                   vk::to_string(image.info.pixel_format), image.info.size.width,
                                   image.info.size.height, scene_targets->Eligible(image),
                                   u32(image.binding.is_bound), u32(image.binding.needs_rebind),
                                   desc.view_info.range.base.level,
                                   desc.view_info.range.base.layer);
            }
        }
    }
    if (db_desc.first && (!scene_targets->Eligible(texture_cache.GetImage(db_desc.first)) ||
                          !same_size(texture_cache.GetImage(db_desc.first), 0))) {
        reduced = false;
    }
    if (debug_pass) {
        if (db_desc.first) {
            const auto& depth = texture_cache.GetImage(db_desc.first);
            why += fmt::format(" depth [{} {}x{} eligible {} test {} write {} func {}]",
                               vk::to_string(depth.info.pixel_format), depth.info.size.width,
                               depth.info.size.height, scene_targets->Eligible(depth),
                               u32(regs.depth_control.depth_enable),
                               u32(regs.depth_control.depth_write_enable),
                               u32(regs.depth_control.depth_func));
        }
        std::printf("Scene pass: reduced %d %s\n", reduced, why.c_str());
    }
    // Nothing is drawn reduced between a title's upscale and its next scene: should a target
    // be, say which shader, at most once a second.
    if (reduced && !whole && title_upscaler && title_upscaler->AfterSceneEnd()) {
        static u32 told = ~0u;
        if (const u32 second = BbStats::coarse_second.load(std::memory_order_relaxed);
            second != told) {
            told = second;
            const auto* ps = pipeline->GetStages()[u32(Shader::SwStage::Fragment)];
            std::printf("Scene: a target after the scene end is reduced: vs %016llx ps %016llx\n",
                        (unsigned long long)pipeline->GetStage(Shader::SwStage::Vertex).pgm_hash,
                        (unsigned long long)(ps ? ps->pgm_hash : 0));
        }
    }
    push_data.scene_size = reduced ? SceneResolution::Pack(scene_targets->Size()) : 0;
    if (BbStats::enabled) {
        BbStats::reduced_draws.fetch_add(reduced, std::memory_order_relaxed);
        BbStats::scene_draws.fetch_add(scene_started, std::memory_order_relaxed);
    }
    RenderState state;
    state.width = instance.GetMaxFramebufferWidth();
    state.height = instance.GetMaxFramebufferHeight();
    state.num_layers = std::numeric_limits<u16>::max();
    // bbport: as many as the pipeline was made with (see PipelineCache::RefreshGraphicsKey).
    state.num_color_attachments =
        std::min<u32>(std::bit_width(key.mrt_mask), key.num_color_attachments);
    // bbport: the pass's area, known ahead: a deferred clear becomes its loadOp only for an image
    // the area covers whole.
    u32 area_width = ~0u, area_height = ~0u;
    for (u32 cb = 0; cb < state.num_color_attachments; ++cb) {
        if (const auto& [id, desc] = cb_descs[cb]; id) {
            const auto& size = texture_cache.GetImage(id).info.size;
            const u32 level = desc.view_info.range.base.level;
            area_width = std::min(area_width, std::max(size.width >> level, 1u));
            area_height = std::min(area_height, std::max(size.height >> level, 1u));
        }
    }
    if (db_desc.first) {
        const auto& size = texture_cache.GetImage(db_desc.first).info.size;
        area_width = std::min<u32>(area_width, size.width);
        area_height = std::min<u32>(area_height, size.height);
    }
    // bbport: colour targets this draw writes whole: their old content is not copied from the other size first.
    const u8 replaced = title_upscaler && area_width != ~0u && !db_desc.first
                            ? ReplacedTargets(pipeline, state.num_color_attachments, area_width, area_height, reduced)
                            : u8(0);
    for (auto cb = 0u; cb < state.num_color_attachments; ++cb) {
        auto& [image_id, desc] = cb_descs[cb];
        if (!image_id) {
            state.color_attachments[cb] = {};
            continue;
        }
        auto* image = &texture_cache.GetImage(image_id);
        if (image->binding.needs_rebind) {
            last_targets[cb].generation = ~0ULL; // FindImage may rewrite the description
            image_id = bound_images.emplace_back(texture_cache.FindImage(desc));
            image = &texture_cache.GetImage(image_id);
        }
        texture_cache.UpdateImage(image_id);
        runtime.SetBackingSamples(image, IntoWorld(key) ? 1 : key.color_samples[cb]); // PORT-PAD3 (the layer's own)
        const auto& image_view = texture_cache.FindRenderTarget(image_id, desc);
        const auto slice = image_view.info.range.base.layer;
        const auto mip = image_view.info.range.base.level;

        const auto& col_buf = regs.color_buffers[cb];
        bool is_clear = texture_cache.IsMetaCleared(col_buf.CmaskAddress(), slice);
        texture_cache.TouchMeta(col_buf.CmaskAddress(), slice, false);
        // bbport: the image's deferred clear (Image::pending_clear) as this pass's loadOp, when
        // the pass renders into the whole image in its own format (a zero clear is the same bytes
        // in every format) and does not sample it. Else Transit below records it.
        std::array<u32, 4> deferred_color{};
        bool deferred = false;
        // (A reduced pass clears the image's proxy, which covers the pass the same way.)
        if (image->pending_clear && !image->binding.is_bound && !upscaler->Enabled() &&
            !key.motion_vectors && mip == 0 && slice == 0 &&
            (reduced || (image->info.size.width == area_width &&
                         image->info.size.height == area_height)) &&
            (image_view.info.format == image->info.pixel_format ||
             image->pending_clear_color == std::array<u32, 4>{})) {
            deferred = runtime.TakePendingClear(*image, deferred_color);
            if (deferred) {
                scheduler.ForgetResume();
            }
        }

        if (reduced) {
            // The native image is resolved lazily when a shader/copy actually reads it.
        } else if (image->binding.is_bound) {
            ASSERT_MSG(!image->binding.force_general,
                       "Having image both as storage and render target is unsupported");
            runtime.FlushBarriers();
            needs_barrier |=
                runtime.Transit(image,
                                instance.IsAttachmentFeedbackLoopLayoutSupported()
                                    ? vk::ImageLayout::eAttachmentFeedbackLoopOptimalEXT
                                    : vk::ImageLayout::eGeneral,
                                vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                vk::AccessFlagBits2::eColorAttachmentWrite |
                                    vk::AccessFlagBits2::eColorAttachmentRead);
            attachment_feedback_loop = true;
        } else {
            if (replaced & (1u << cb)) {
                scene_targets->NativeOverwrite(*image); // else Transit would write its proxy back first
            }
            needs_barrier |= runtime.Transit(image, vk::ImageLayout::eColorAttachmentOptimal,
                                             vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                             vk::AccessFlagBits2::eColorAttachmentWrite |
                                                 vk::AccessFlagBits2::eColorAttachmentRead,
                                             desc.view_info.range);
        }

        state.width = std::min<u32>(state.width, std::max(image->info.size.width >> mip, 1u));
        state.height = std::min<u32>(state.height, std::max(image->info.size.height >> mip, 1u));
        state.num_layers = std::min<u32>(state.num_layers, image_view.info.range.extent.layers);

        auto clear_value =
            is_clear ? LiverpoolToVK::ColorBufferClearValue(col_buf) : vk::ClearValue{};
        if (deferred && !is_clear) { // (a fast clear registered since replaces it)
            std::memcpy(&clear_value.color, deferred_color.data(), 16);
            is_clear = true;
        }
        auto& attachment = state.color_attachments[cb];
        attachment.image_view = *image_view.image_view;
        attachment.image_layout = image->backing->state.layout;
        attachment.clear_value = clear_value.color.uint32;
        attachment.is_clear = is_clear;

        if (reduced) {
            const auto target = scene_targets->Attachment(image_id, desc.view_info,
                                                          deferred || (replaced & (1u << cb)));
            attachment.image_view = target.view;
            attachment.image_layout = target.layout;
        }
        image->usage.render_target = 1u;
        image->NoteGpuWritten(); // bbport BB_UMA
        if (cb == 0 && upscaler->Enabled()) {
            color_redirected = upscaler->RedirectColor(image_id, desc.view_info, redirect);
            if (color_redirected) {
                guest_extent = {image->info.size.width, image->info.size.height};
                original_color = {attachment.image_view, attachment.image_layout};
                attachment.image_view = redirect.view;
                attachment.image_layout = redirect.layout;
            }
        }
    }
    for (u32 cb = state.num_color_attachments; cb < state.color_attachments.size(); ++cb) {
        state.color_attachments[cb] = {};
    }

    if (auto image_id = db_desc.first; image_id) {
        auto& desc = db_desc.second;
        const auto htile_address = regs.depth_htile_data_base.GetAddress();
        const auto& image_view = texture_cache.FindDepthTarget(image_id, desc);
        auto& image = texture_cache.GetImage(image_id);

        const auto slice = image_view.info.range.base.layer;
        const bool is_depth_clear =
            (regs.depth_render_control.depth_clear_enable && regs.depth_control.depth_enable &&
             regs.depth_control.depth_write_enable) ||
            texture_cache.IsMetaCleared(htile_address, slice);
        const bool is_stencil_clear = regs.depth_render_control.stencil_clear_enable;
        texture_cache.TouchMeta(htile_address, slice, false);
        ASSERT(desc.view_info.range.extent.levels == 1 && !image.binding.needs_rebind);

        const bool has_stencil = image.info.props.has_stencil;
        // Stencil writes can be enabled while depth writes are off.
        const bool stencil_write =
            has_stencil && regs.depth_control.stencil_enable && !desc.view_info.is_storage;
        const auto new_layout = desc.view_info.is_storage
                                    ? has_stencil ? vk::ImageLayout::eDepthStencilAttachmentOptimal
                                                  : vk::ImageLayout::eDepthAttachmentOptimal
                                : stencil_write
                                    ? vk::ImageLayout::eDepthReadOnlyStencilAttachmentOptimal
                                : has_stencil ? vk::ImageLayout::eDepthStencilReadOnlyOptimal
                                              : vk::ImageLayout::eDepthReadOnlyOptimal;
        // bbport: a depth buffer attached read-only is only read. Named as written it made its
        // reduced proxy stale: the next reduced pass filled it again and resolved it again.
        const bool read_only = title_upscaler && image.scene_proxy && !is_depth_clear && !is_stencil_clear &&
                               (new_layout == vk::ImageLayout::eDepthStencilReadOnlyOptimal ||
                                new_layout == vk::ImageLayout::eDepthReadOnlyOptimal);
        vk::AccessFlags2 access = vk::AccessFlagBits2::eDepthStencilAttachmentRead;
        if (!read_only) {
            access |= vk::AccessFlagBits2::eDepthStencilAttachmentWrite;
        }
        if (!reduced) needs_barrier |= runtime.Transit(&image, new_layout,
                                         vk::PipelineStageFlagBits2::eEarlyFragmentTests |
                                             vk::PipelineStageFlagBits2::eLateFragmentTests,
                                         access, desc.view_info.range);

        state.width = std::min<u32>(state.width, image.info.size.width);
        state.height = std::min<u32>(state.height, image.info.size.height);
        state.num_layers = std::min<u32>(state.num_layers, image_view.info.range.extent.layers);

        auto& attachment = state.depth_stencil_attachment;
        attachment.image_view = *image_view.image_view;
        attachment.image_layout = image.backing->state.layout;
        attachment.clear_value = {};
        attachment.is_clear = 0;

        if (regs.depth_buffer.DepthValid()) {
            attachment.clear_value[0] = is_depth_clear ? std::bit_cast<u32>(regs.depth_clear) : 0u;
            attachment.has_depth = true;
            attachment.depth_clear = is_depth_clear;
        }
        if (regs.depth_buffer.StencilValid()) {
            attachment.clear_value[1] = is_stencil_clear ? regs.stencil_clear : 0u;
            attachment.has_stencil = true;
            attachment.stencil_clear = is_stencil_clear;
        }

        if (reduced) {
            const bool writes = DepthMayChange(regs, is_depth_clear, is_stencil_clear);
            const auto target = scene_targets->Attachment(image_id, desc.view_info, false, writes);
            attachment.image_view = target.view;
            attachment.image_layout = target.layout;
            proxy_depth_read = !writes;
        }
        image.usage.depth_target = true;
        image.NoteGpuWritten(); // bbport BB_UMA
        if (upscaler->Enabled()) {
            VulkanUpscalerTarget depth_redirect;
            depth_redirected = upscaler->RedirectDepth(image_id, depth_redirect);
            if (depth_redirected) {
                guest_extent = {image.info.size.width, image.info.size.height};
                attachment.image_view = depth_redirect.view;
                attachment.image_layout = depth_redirect.layout;
                redirect = depth_redirect;
            }
        }
    } else {
        state.depth_stencil_attachment = {};
    }

    // bbport: a pass drawn into the upscaler's output-size images (UI, display pass): every
    // attachment must be redirected, viewports and scissors are scaled.
    target_scale = {1.0f, 1.0f};
    ui_placement = {};
    if (color_redirected || depth_redirected) {
        u32 color_targets = 0;
        for (u32 cb = 0; cb < state.num_color_attachments; ++cb) {
            color_targets += state.color_attachments[cb].image_view ? 1 : 0;
        }
        const bool has_depth = bool(db_desc.first);
        if ((color_targets > 0 && !color_redirected) || (has_depth && !depth_redirected) ||
            color_targets > 1) {
            static u32 warned = 0;
            if (warned < 8) {
                ++warned;
                const auto describe = [&](VideoCore::ImageId id) {
                    if (!id) {
                        return std::string{"-"};
                    }
                    const auto& info = texture_cache.GetImage(id).info;
                    return fmt::format("{:#x} {}x{} {}", info.guest_address, info.size.width,
                                       info.size.height, vk::to_string(info.pixel_format));
                };
                std::printf("Upscaler: pass not redirected (color %s: %s, depth %s: %s, %u "
                            "targets)\n",
                            color_redirected ? "yes" : "no", describe(cb_descs[0].first).c_str(),
                            depth_redirected ? "yes" : "no", describe(db_desc.first).c_str(),
                            state.num_color_attachments);
            }
            if (color_redirected) {
                state.color_attachments[0].image_view = original_color.first;
                state.color_attachments[0].image_layout = original_color.second;
            }
            if (depth_redirected) {
                auto& depth_image = texture_cache.GetImage(db_desc.first);
                state.depth_stencil_attachment.image_view =
                    *texture_cache.FindDepthTarget(db_desc.first, db_desc.second).image_view;
                state.depth_stencil_attachment.image_layout = depth_image.backing->state.layout;
            }
        } else {
            state.width = redirect.width;
            state.height = redirect.height;
            // The UI movie viewport is now 1920x1080 even when the scene is 960x540.
            // A native viewport (or native window-space UI vertices) must not be doubled
            // again. The final display copy still uses the guest render-size coordinates.
            const auto& viewport = regs.viewports[0];
            const bool native_coordinates = redirect.native_ui &&
                (UiComposition::NativeViewport(viewport.xscale * 2, viewport.yscale * 2) ||
                 (regs.IsClipDisabled() && !regs.viewport_control.xscale_enable &&
                  !regs.viewport_control.yscale_enable));
            target_scale = UiComposition::Scale(guest_extent.first, guest_extent.second,
                                                redirect.width, redirect.height,
                                                native_coordinates);
            if (const auto edges = UiComposition::ScreenEdges(redirect.width, redirect.height);
                native_coordinates && (edges[0] < 1.0f || edges[1] < 1.0f)) {
                ui_placement = {edges[0], edges[1]};
            }
        }
    }

    if (state.num_layers == std::numeric_limits<u16>::max()) {
        state.num_layers = 1;
    }

    if (reduced) {
        // Half-resolution passes keep the scene's factor (proxy / native = scene / 1920).
        const auto size = scene_targets->Size();
        const auto proxy = pass_size.value_or(size);
        state.width = proxy.width;
        state.height = proxy.height;
        target_scale = {float(size.width) / 1920.0f, float(size.height) / 1080.0f};
        ui_placement = {};
    }
    if (FrameTargets::On()) {
        for (u32 cb = 0; cb < state.num_color_attachments; ++cb) {
            if (cb_descs[cb].first) {
                FrameTargets::Note(cb_descs[cb].first);
            }
        }
    }
    if (FrameCapture::Active()) {
        std::array<const VideoCore::ImageInfo*, AmdGpu::NUM_COLOR_BUFFERS> colors{};
        for (u32 cb = 0; cb < state.num_color_attachments; ++cb) {
            if (cb_descs[cb].first) {
                colors[cb] = &texture_cache.GetImage(cb_descs[cb].first).info;
            }
        }
        const auto* depth =
            db_desc.first ? &texture_cache.GetImage(db_desc.first).info : nullptr;
        FrameCapture::BeginPass(colors.data(), state.num_color_attachments, depth);
    }
    // bbport: object motion vector attachment of G-buffer pipelines.
    if (WithLayer(key)) { // PORT-PAD3
        native_fg->AttachLayer(state);
    } else if (IntoWorld(key)) {
        world_layer->Attach(state); // (of 1920x1080, or of the drawn size when nothing is upscaled)
        const auto one = world_layer->Size();
        target_scale = {float(one.width) / 1920.0f, float(one.height) / 1080.0f};
        push_data.scene_size = one.width == 1920 ? 0 : SceneResolution::Pack(one);
    } else if (key.motion_vectors) {
        object_motion->Attach(state, state.width, state.height);
        if (native_fg && WordWithVectors(key)) native_fg->NoteWord(); // PORT-PAD3
    }
    return state;
}

bool Rasterizer::Draws2D(const GraphicsPipeline* pipeline) {
    // Into the game's full screen: its pictures are 1920x1080 whatever size they are drawn at.
    const auto full = [&](VideoCore::ImageId id) {
        if (!id) return false;
        const auto& size = texture_cache.GetImage(id).info.size;
        return size.width == 1920 && size.height == 1080;
    };
    if (!full(cb_descs[0].first) && !full(db_desc.first)) {
        return false;
    }
    // The vertex programs of the game's sprites, text and fills (docs/mt/screen-shape.md).
    const u64 vs = pipeline->GetStage(Shader::SwStage::Vertex).pgm_hash;
    if (vs == 0x417ddd41 || vs == 0x6d18d3e3) {
        return true;
    }
    // A video's frame, from its planes.
    const auto* ps = pipeline->GetStages()[u32(Shader::SwStage::Fragment)];
    if (!ps || db_desc.first) {
        return false;
    }
    u32 textures = 0, planes = 0;
    bool large = false;
    for (const auto& image : ps->images) {
        const auto sharp = image.GetSharp(*ps);
        const auto format = sharp.GetDataFmt();
        ++textures;
        planes += format == AmdGpu::DataFormat::Format8 || format == AmdGpu::DataFormat::Format8_8;
        large |= format == AmdGpu::DataFormat::Format8 && u32(sharp.width) + 1 >= 640;
    }
    return BbUi2D::Video(textures, planes, large);
}

static AmdGpu::Scissor CombinedScissor(const AmdGpu::Regs& regs);

bool Rasterizer::UiBounds(const GraphicsPipeline* pipeline, bool is_indexed, u32 index_offset, BbUi2D::Box& box) {
    // The sprites' and text's vertex programs (417ddd41, 6d18d3e3): the position is a place on a canvas, and three
    // numbers of their constant block (dwords 4, 6, 7) bring it into clip space:
    //   x = attr.x / c6 - c4, y = c4 - attr.y / c7, w = c4.
    const auto* vs = pipeline->GetStages()[u32(Shader::SwStage::Vertex)];
    const auto& fetch = pipeline->GetFetchShader();
    const auto& regs = Regs();
    const u32 count = regs.num_indices;
    if (!vs || !fetch || fetch->attributes.empty() || count == 0 || count > 0x40000 || regs.IsClipDisabled()) {
        return false;
    }
    const auto readable = [&](VAddr address, u64 size) {
        return address && memory->IsValidGpuMapping(address, 0) && memory->ClampRangeSize(address, size) == size &&
               !buffer_cache.IsRegionGpuModified(address, size);
    };
    float c[8] = {};
    bool constants = false;
    for (const auto& resource : vs->buffers) {
        if (resource.IsSpecial()) continue;
        const auto sharp = resource.GetSharp(*vs);
        if (sharp.GetSize() >= sizeof(c) && readable(sharp.base_address, sizeof(c))) {
            std::memcpy(c, reinterpret_cast<const void*>(sharp.base_address), sizeof(c));
            constants = true;
        }
        break;
    }
    if (!constants || c[4] == 0.0f || c[6] == 0.0f || c[7] == 0.0f) {
        return false;
    }
    const auto& position = fetch->attributes[0];
    const AmdGpu::Buffer buffer = packet_vsharps.size() == fetch->attributes.size() ? packet_vsharps[0]
                                                                                     : position.GetSharp(*vs);
    const auto format = buffer.GetDataFmt();
    if (buffer.GetNumberFmt() != AmdGpu::NumberFormat::Float || buffer.GetStride() < 8 ||
        (format != AmdGpu::DataFormat::Format32_32 && format != AmdGpu::DataFormat::Format32_32_32 &&
         format != AmdGpu::DataFormat::Format32_32_32_32)) {
        return false;
    }
    const u32 index_size = regs.index_buffer_type.index_type == AmdGpu::IndexType::Index16 ? 2u : 4u;
    const VAddr indices = is_indexed ? regs.index_base_address.Address<VAddr>() + u64(index_offset) * index_size : 0;
    if (is_indexed && !readable(indices, u64(count) * index_size)) {
        return false;
    }
    const u32 first = GetDrawOffsets(regs, *vs, fetch).first;
    const auto& viewport = regs.viewports[0];
    for (u32 i = 0; i < count; ++i) {
        u64 vertex = i;
        if (is_indexed) {
            vertex = index_size == 2 ? reinterpret_cast<const u16*>(indices)[i]
                                     : reinterpret_cast<const u32*>(indices)[i];
            if (vertex == (index_size == 2 ? 0xFFFFu : 0xFFFFFFFFu)) continue; // a strip's restart
        }
        const VAddr address = buffer.base_address + (vertex + first) * buffer.GetStride();
        if (vertex + first >= buffer.num_records || !readable(address, 8)) {
            return false;
        }
        float at[2];
        std::memcpy(at, reinterpret_cast<const void*>(address), sizeof(at));
        const float x = (at[0] / c[6] - c[4]) / c[4], y = (c[4] - at[1] / c[7]) / c[4];
        box.Add(x * viewport.xscale + viewport.xoffset, y * viewport.yscale + viewport.yoffset);
    }
    return box.Known();
}

void Rasterizer::UiSqueeze(const GraphicsPipeline* pipeline, bool is_indexed, u32 index_offset) {
    ui_scissor = ui_viewport = {1.0f, 1.0f};
    ui_shift = {};
    const float k = BbOutput::Shape();
    if (k == 1.0f || pipeline->GetGraphicsKey().motion_vectors == 1 || !Draws2D(pipeline)) {
        return;
    }
    float sx = bb_shape_squeeze_x(k), sy = bb_shape_squeeze_y(k);
    const auto& regs = Regs();
    // Plain colour over the whole screen goes on covering it; whatever has a picture keeps its proportions.
    const auto* ps = pipeline->GetStages()[u32(Shader::SwStage::Fragment)];
    const auto& blend = pipeline->GetGraphicsKey().blend_controls[0];
    const bool plain = ps && ps->images.empty() && u32(VkColorComponentFlags(pipeline->GetGraphicsKey().write_masks[0])) != 0;
    BbUi2D::Box box;
    const bool known = index_offset != ~0u && UiBounds(pipeline, is_indexed, index_offset, box);
    if (known) {
        const auto factors = BbUi2D::Squeeze(box, plain, sx, sy);
        sx = factors[0], sy = factors[1];
    } else if (BbUi2D::Gradient(plain, regs.num_indices)) {
        sx = sy = 1.0f;
    }
    ui_scissor = {sx, sy};
    if (scene_debug_frame) [[unlikely]] {
        // One whole frame's 2D, for the rules above (BB_SCENE_DEBUG).
        const auto scissor = CombinedScissor(regs);
        std::printf("UI draw: vs %08llx ps %08llx count %u box%s %.0f %.0f %.0f %.0f blend %u %u %u write %#x scissor "
                    "%d %d %d %d plain %d factors %.3f %.3f textures",
                    (unsigned long long)pipeline->GetStage(Shader::SwStage::Vertex).pgm_hash,
                    (unsigned long long)(ps ? ps->pgm_hash : 0), regs.num_indices, known ? "" : " unknown",
                    box.left, box.top, box.right, box.bottom, u32(blend.enable), u32(blend.color_src_factor),
                    u32(blend.color_dst_factor), u32(VkColorComponentFlags(pipeline->GetGraphicsKey().write_masks[0])),
                    int(scissor.top_left_x), int(scissor.top_left_y), int(scissor.bottom_right_x),
                    int(scissor.bottom_right_y), int(plain), sx, sy);
        if (ps) {
            for (const auto& image : ps->images) {
                const auto sharp = image.GetSharp(*ps);
                std::printf(" %ux%u/%u", u32(sharp.width) + 1, u32(sharp.height) + 1, u32(sharp.GetDataFmt()));
            }
        }
        std::printf("\n");
    }
    if (regs.IsClipDisabled()) {
        // Window coordinates in the shader: squeezed about the middle of the screen as drawn.
        const float cx = 960.0f * target_scale[0], cy = 540.0f * target_scale[1];
        push_data.xoffset = cx + (push_data.xoffset * target_scale[0] - cx) * sx;
        push_data.yoffset = cy + (push_data.yoffset * target_scale[1] - cy) * sy;
        push_data.xoffset /= target_scale[0]; // (the caller applies target_scale)
        push_data.yoffset /= target_scale[1];
        push_data.xscale *= sx;
        push_data.yscale *= sy;
        return;
    }
    const auto& viewport = regs.viewports[0];
    const bool whole = std::fabs(std::fabs(viewport.xscale) - 960.0f) < 0.5f &&
                       std::fabs(std::fabs(viewport.yscale) - 540.0f) < 0.5f &&
                       std::fabs(viewport.xoffset - 960.0f) < 0.5f && std::fabs(viewport.yoffset - 540.0f) < 0.5f;
    if (!whole) {
        ui_viewport = {sx, sy};
        return;
    }
    // HUD panels go to the screen's real edges, as long as the last frame showed their arrangement. A draw is told by
    // where it lies; a mask that cuts one lies with it and moves with it.
    if (const u64 frame = BbStats::frame_number.load(std::memory_order_relaxed); frame != hud_frame) {
        const bool next = frame == hud_frame + 1;
        if (const auto seen = next ? hud_signs.Kind() : BbUi2D::Hud::None; seen != BbUi2D::Hud::None) {
            hud = seen;
            hud_up = 2;
        } else {
            hud_up = next && hud_up ? hud_up - 1 : 0;
        }
        hud_signs = {};
        hud_frame = frame;
    }
    if (known) {
        hud_signs.Note(box, ps && !ps->images.empty());
        if (hud_up) {
            ui_shift = BbUi2D::Shift(BbUi2D::Edge(hud, box), sx, sy);
        }
    }
    // With the draw's box unknown, fills are told by their corners in the shader instead.
    const bool fills = !known && plain;
    push_data.motion_param = u32(std::lround(sx * 65535.0f)) << 16 | u32(std::lround(sy * 32767.0f)) << 1 |
                             (fills ? 1u : 0u);
}

void Rasterizer::UiEdgeStretch(const GraphicsPipeline* pipeline) {
    // Every vertex shader but the motion vectors' has the corner snap (EmitUiEdgeStretch). A picture
    // over the whole screen (the title's: 2048x1024) keeps its proportions, and so does text (its
    // glyph sheet is 2048x2048). Masked content (Scaleform's masks are stencil tests: the HUD's item
    // icons slide in a strip much taller than their slot) and the masks stay.
    const auto& regs = Regs();
    if (ui_placement.edge_x == 0.0f || regs.IsClipDisabled() ||
        pipeline->GetGraphicsKey().motion_vectors == 1 ||
        (regs.depth_control.stencil_enable && regs.depth_buffer.StencilValid())) {
        return;
    }
    const auto* ps = pipeline->GetStages()[u32(Shader::SwStage::Fragment)];
    if (ps && !ps->images.empty()) {
        const auto texture = ps->images[0].GetSharp(*ps);
        if (u32(texture.width) + 1 >= 2048 || u32(texture.height) + 1 >= 2048) {
            return;
        }
    }
    push_data.motion_param = UiComposition::EdgeParam(ui_placement.edge_x, ui_placement.edge_y,
                                                       regs.viewports[0].yscale > 0.0f);
}

void Rasterizer::Resolve() {
    const auto& mrt0_hint = CbExtent(0);
    const auto& mrt1_hint = CbExtent(1);
    VideoCore::TextureCache::ImageDesc mrt0_desc{Regs().color_buffers[0], mrt0_hint};
    VideoCore::TextureCache::ImageDesc mrt1_desc{Regs().color_buffers[1], mrt1_hint};
    auto& mrt0_image = texture_cache.GetImage(texture_cache.FindImage(mrt0_desc, true));
    auto& mrt1_image = texture_cache.GetImage(texture_cache.FindImage(mrt1_desc, true));

    ScopeMarkerBegin(fmt::format("Resolve:MRT0={:#x}:MRT1={:#x}",
                                 Regs().color_buffers[0].Address(),
                                 Regs().color_buffers[1].Address()));
    runtime.ResolveImage(&mrt0_image, &mrt1_image, mrt0_desc.view_info.range,
                         mrt1_desc.view_info.range);
    ScopeMarkerEnd();
}

void Rasterizer::DepthStencilCopy(bool is_depth, bool is_stencil) {
    auto& regs = Regs();

    auto read_desc = VideoCore::TextureCache::ImageDesc(
        regs.depth_buffer, regs.depth_view, regs.depth_control,
        regs.depth_htile_data_base.GetAddress(), DbExtent(), false);
    auto write_desc = VideoCore::TextureCache::ImageDesc(
        regs.depth_buffer, regs.depth_view, regs.depth_control,
        regs.depth_htile_data_base.GetAddress(), DbExtent(), true);

    auto& read_image = texture_cache.GetImage(texture_cache.FindImage(read_desc));
    auto& write_image = texture_cache.GetImage(texture_cache.FindImage(write_desc));

    VideoCore::SubresourceRange sub_range;
    sub_range.base.layer = Regs().depth_view.slice_start;
    sub_range.extent.layers = Regs().depth_view.NumSlices() - sub_range.base.layer;

    ScopeMarkerBegin(fmt::format(
        "DepthStencilCopy:DR={:#x}:SR={:#x}:DW={:#x}:SW={:#x}", regs.depth_buffer.DepthAddress(),
        regs.depth_buffer.StencilAddress(), regs.depth_buffer.DepthWriteAddress(),
        regs.depth_buffer.StencilWriteAddress()));

    runtime.CopyDepthStencil(&read_image, &write_image, sub_range);

    ScopeMarkerEnd();
}

namespace {
// bbport BB_UMA: whether a DMA into [dst, dst + size) lands in a shared granule: counted once the
// path is known (BbUma::NoteSharedDma; the "DMA into shared" figures of the UMA status line).
bool UmaDmaShared(VAddr dst, u64 size) {
    return VideoCore::UmaActive() && VideoCore::BufferCache::UmaAnyShared(dst, size);
}
} // namespace

void Rasterizer::FillBuffer(VAddr address, u32 num_bytes, u32 value, bool is_gds) {
    const BbWriteLog::Scope writer{"fill (dma)"};
    DrainDrawPipe();
    if (address % 4 != 0 || num_bytes % 4 != 0) {
        BB_ODD_STATE("fill not in whole words, cut to them", num_bytes);
        const VAddr from = (address + 3) & ~VAddr{3};
        const VAddr to = (address + num_bytes) & ~VAddr{3};
        if (to <= from) {
            return;
        }
        address = from;
        num_bytes = u32(to - from);
    }
    bool shared = false;
    if (!is_gds) {
        texture_cache.ClearMeta(address);
        shared = UmaDmaShared(address, num_bytes);
        // bbport BB_GUEST_IN_PLACE: memory the GPU uses in place is filled by the GPU in stream order
        // (a fill on the CPU now would land before earlier draws read the old data). Elsewhere
        // (VRAM copies, unbound memory: shader code, descriptors this thread reads) on the CPU in
        // decode order, as before; the VRAM copy follows through write tracking.
        // bbport BB_UMA: over a shared granule the CPU fills, like copy mode (DmaDstInPlace): the
        // game reads what a DMA wrote with the CPU, and a GPU-only fill (the arena's copy) left its
        // memory stale: the game's fatal error while streaming an area. Trade-off: draws recorded
        // before that read the granule live through its buffer may see the new bytes early (a
        // possible visual glitch, no corrupted CPU data); a CPU write into an armed block hits the
        // UmaWatch trap and the block goes back to copies. BB_UMA_DMA_GPU=1: the old path, the GPU
        // fills the arena's copy in stream order and the range is GPU-modified until the CPU's next
        // access brings it back.
        if (!buffer_cache.DmaDstInPlace(address, num_bytes) &&
            !buffer_cache.IsRegionGpuModified(address, num_bytes) &&
            !VideoCore::BufferCache::LayerMirrored(address, num_bytes)) {
            BbFreeCheck::Check(address, num_bytes, &value, BbFreeCheck::DmaFill);
            u32* buffer = std::bit_cast<u32*>(address);
            std::fill(buffer, buffer + (num_bytes / sizeof(u32)), value);
            BbWriteLog::Note(address, buffer, num_bytes, BbWriteLog::Dma);
            if (!VideoCore::WriteTracking()) {
                NoteAssetWrite(address, num_bytes);
            }
            if (shared) {
                BbUma::NoteSharedDma(address, num_bytes, true, true);
            }
            return;
        }
        if (shared) {
            BbUma::NoteSharedDma(address, num_bytes, true, false);
        }
    }
    const auto [buffer, offset] = [&] -> std::pair<const VideoCore::Buffer*, u64> {
        if (is_gds) {
            return {buffer_cache.GetGdsBuffer(), address};
        }
        return buffer_cache.ObtainBuffer(address, num_bytes, true);
    }();
    runtime.FillBuffer(buffer, offset, num_bytes, value);
}

bool Rasterizer::DmaMayWriteOnCpu(VAddr dst, u32 num_bytes) {
    // The first condition of both: false only where they record a GPU fill or copy. The model
    // of 0.3 keeps its waits (the new memory and translation model only).
    if (!VideoCore::GuestInPlace()) {
        return true;
    }
    return !buffer_cache.DmaDstInPlace(dst, num_bytes) &&
           !buffer_cache.IsRegionGpuModified(dst, num_bytes) &&
           !VideoCore::BufferCache::LayerMirrored(dst, num_bytes);
}

void Rasterizer::CopyBuffer(VAddr dst, VAddr src, u32 num_bytes, bool dst_gds, bool src_gds) {
    const BbWriteLog::Scope writer{"copy (dma)"};
    DrainDrawPipe();
    // bbport BB_GUEST_IN_PLACE: see FillBuffer (in place: the GPU, in stream order; BB_UMA: a
    // shared granule is the CPU's too, unless BB_UMA_DMA_GPU=1).
    const bool shared = !dst_gds && UmaDmaShared(dst, num_bytes);
    if (!dst_gds && !buffer_cache.DmaDstInPlace(dst, num_bytes) &&
        !buffer_cache.IsRegionGpuModified(dst, num_bytes) &&
        !VideoCore::BufferCache::LayerMirrored(dst, num_bytes)) {
        // bbport BB_LAYER_MEMORY: a VRAM copy of the source may hold newer data than the game's memory.
        if (!src_gds && !buffer_cache.IsRegionGpuModified(src, num_bytes) &&
            !VideoCore::BufferCache::LayerMirrored(src, num_bytes) &&
            !texture_cache.FindImageFromRange(src, num_bytes)) {
            // Both buffers were not transferred to GPU yet. Can safely copy in host memory.
            BbFreeCheck::Check(dst, num_bytes, std::bit_cast<const void*>(src), BbFreeCheck::DmaCopy);
            std::memcpy(std::bit_cast<void*>(dst), std::bit_cast<void*>(src), num_bytes);
            BbWriteLog::Note(dst, std::bit_cast<const void*>(dst), num_bytes, BbWriteLog::Dma);
            if (!VideoCore::WriteTracking()) {
                NoteAssetWrite(dst, num_bytes);
            }
            if (shared) {
                BbUma::NoteSharedDma(dst, num_bytes, false, true);
            }
            return;
        }
    }
    if (shared) {
        BbUma::NoteSharedDma(dst, num_bytes, false, false);
    }
    texture_cache.InvalidateMemoryFromGPU(dst, num_bytes);
    if (!dst_gds) {
        texture_cache.GpuCopiedOver(dst, num_bytes);
    }
    const auto* gds_buffer = buffer_cache.GetGdsBuffer();
    const auto [src_buffer, src_offset] = [&] -> std::pair<const VideoCore::Buffer*, u64> {
        if (src_gds) {
            return {gds_buffer, src};
        }
        // bbport BB_UMA: a DMA source in a shared granule (IsAnyInPlace) is a CPU snapshot taken
        // now, as the copy of copy mode was, without arena residency for it. Not when GPU data or
        // an image is there: copy mode's path (the arena's copy, brought up to date there).
        if (VideoCore::UmaActive() && buffer_cache.IsAnyInPlace(src, num_bytes) &&
            !buffer_cache.IsRegionGpuModified(src, num_bytes) &&
            !texture_cache.FindImageFromRange(src, num_bytes)) {
            return buffer_cache.ObtainSnapshot(src, num_bytes);
        }
        return buffer_cache.ObtainBuffer(src, num_bytes, false, true);
    }();
    const auto [dst_buffer, dst_offset] = [&] -> std::pair<const VideoCore::Buffer*, u64> {
        if (dst_gds) {
            return {gds_buffer, dst};
        }
        return buffer_cache.ObtainBuffer(dst, num_bytes, true, true);
    }();
    const vk::BufferCopy copy = {
        .srcOffset = src_offset,
        .dstOffset = dst_offset,
        .size = num_bytes,
    };
    runtime.CopyBuffer(src_buffer, dst_buffer, std::span{&copy, 1});
}

u32 Rasterizer::ReadDataFromGds(u32 gds_offset) {
    DrainDrawPipe();
    auto* gds_buf = buffer_cache.GetGdsBuffer();
    u32 value;
    std::memcpy(&value, gds_buf->mapped_data.data() + gds_offset, sizeof(u32));
    return value;
}

bool Rasterizer::InvalidateMemory(VAddr addr, u64 size, bool assume_locks) {
    DrainDrawPipe();
    return InvalidateMemoryUndrained(addr, size, assume_locks);
}

bool Rasterizer::InvalidateMemoryUndrained(VAddr addr, u64 size, bool assume_locks,
                                           bool protected_write) {
    if (!IsMapped(addr, size)) {
        // Not GPU mapped memory, can skip invalidation logic entirely.
        return false;
    }
    if (mesh_lod) {
        mesh_lod->Written(addr, size);
    }
    buffer_cache.InvalidateMemory(addr, size, assume_locks);
    // bbport: a write that faulted on protection (or was announced for protected pages) on pages
    // no tracked image watches needs nothing from the texture cache, nor its lock (WatchedPages).
    bool texture = true;
    if (protected_write) {
        BbFault::texture_checks.fetch_add(1, std::memory_order_relaxed);
        texture = texture_cache.MayWatch(addr, size);
        if (!texture) {
            BbFault::texture_skips.fetch_add(1, std::memory_order_relaxed);
        }
    }
    if (texture) {
        texture_cache.InvalidateMemory(addr, size);
    }
    return true;
}

void Rasterizer::NoteAssetWrite(VAddr addr, u64 size) {
    if (mesh_lod) {
        mesh_lod->Written(addr, size);
    }
    // bbport BB_UMA: file reads and loaders (before the data lands too): blocks bound in place
    // there are dynamic from now on, their write traps lifted before the kernel's copy.
    if (VideoCore::UmaActive()) {
        page_manager.UmaNoteWrite(addr, size);
    }
    buffer_cache.NoteAssetWrite(addr, size);
    InvalidateAfterWrite(addr, size);
}

void Rasterizer::InvalidateAfterWrite(VAddr addr, u64 size) {
    if (VideoCore::WriteTracking() || !buffer_cache.IsRegionGpuModified(addr, size)) {
        InvalidateMemory(addr, size);
        return;
    }
    // GPU data beside the bytes the CPU wrote lives in VRAM: an invalidation would read it back
    // (a 512 KiB window, whole pages) and upload pages over what the GPU writes meanwhile.
    // Exactly the CPU's bytes go into VRAM instead; images over them are refreshed.
    DrainDrawPipe();
    buffer_cache.NotePreciseUpload(addr, size);
    texture_cache.InvalidateMemory(addr, size);
}

void Rasterizer::NoteCommandWrite(VAddr addr, const void* data, u64 size, bool recording_thread) {
    if (VideoCore::WriteTracking() || !IsMapped(addr, size)) {
        return; // tracking catches it, or the GPU does not use it
    }
    if (!recording_thread) {
        DrainDrawPipe();
    }
    buffer_cache.DropShadows(addr, size);
    // An invalidation would read the GPU's data back over these bytes first (a readback).
    if (!buffer_cache.UpdateGpuWritten(addr, std::span{static_cast<const u8*>(data), size})) {
        buffer_cache.InvalidateMemory(addr, size, recording_thread);
    }
    texture_cache.InvalidateMemory(addr, size);
}

void Rasterizer::OnCpuWrite(VAddr addr, u64 size) {
    if (mesh_lod) {
        mesh_lod->Written(addr, size);
    }
    // bbport BB_UMA: a libc copy about to land on pages with write traps
    // (runtime_memory_prepare_cpu_write): UmaWatch traps go first, the block becomes dynamic.
    if (VideoCore::UmaActive()) {
        page_manager.UmaNoteWrite(addr, size);
    }
    BbStats::cpu_write_notes.fetch_add(1, std::memory_order_relaxed);
    BbStats::cpu_write_note_bytes.fetch_add(size, std::memory_order_relaxed);
    if (IsMapped(addr, size)) {
        InvalidateAfterWrite(addr, size);
        buffer_cache.NoteCpuWriteRange(addr, size);
    }
}

bool Rasterizer::OnWriteFault(VAddr addr, bool assume_locks, u64 guest_rip) {
    BbFault::FaultScope fault_scope;
    DrainForCpuWrite(Common::AlignDown(addr, 4_KB), 4_KB);
    if (!InvalidateMemoryUndrained(addr, 8, assume_locks, true)) {
        return false;
    }
    buffer_cache.ExtendWriteFault(addr, guest_rip);
    return true;
}

void Rasterizer::OnCpuWritePrepare(VAddr addr, u64 size) {
    if (size == 0 || addr + size < addr) {
        return;
    }
    const auto start_time = std::chrono::steady_clock::now();
    BbFault::FaultScope fault_scope;
    constexpr u64 Page = 4_KB;
    const VAddr first = Common::AlignDown(addr, Page);
    const VAddr end = Common::AlignUp(addr + size, Page);
    // The protected pages of the range (a lock-free read of the page manager's counts).
    VAddr first_protected = 0, last_protected_end = 0;
    for (VAddr page = first; page < end; page += Page) {
        if (page_manager.IsWriteProtected(page)) {
            if (first_protected == 0) {
                first_protected = page;
            }
            last_protected_end = page + Page;
        }
    }
    if (first_protected == 0) {
        return; // stale bits: nothing to do
    }
    // One wait at most, for the whole range (GPU command thread only).
    DrainForCpuWrite(first_protected, last_protected_end - first_protected);
    const bool assume_locks = IsGpuSideThread();
    const u64 window = VideoCore::BufferCache::FaultWindowBytes();
    u64 pages = 0;
    VAddr run_begin = 0, run_end = 0;
    VAddr window_base = ~VAddr{0};
    bool window_touched = false;
    const auto flush_run = [&] {
        if (run_end > run_begin) {
            InvalidateMemoryUndrained(run_begin, run_end - run_begin, assume_locks, true);
        }
        run_begin = run_end = 0;
    };
    const auto close_window = [&] {
        if (window_touched) {
            // As after each fault: the unprotected window around the writes.
            buffer_cache.ExtendWriteFault(window_base, 0);
        }
        window_touched = false;
    };
    for (VAddr page = first_protected; page < last_protected_end; page += Page) {
        const VAddr base = Common::AlignDown(page, window);
        if (base != window_base) {
            flush_run();
            close_window();
            window_base = base;
        }
        // The write may have unprotected it (the window of an earlier page): no fault there.
        if (!page_manager.IsWriteProtected(page)) {
            continue;
        }
        ++pages;
        window_touched = true;
        if (buffer_cache.IsRegionGpuModified(page, Page)) {
            // The GPU's data on it is read back (or twinned) as the fault of the first write to
            // the page would: only that page, not the run before and after it.
            flush_run();
            InvalidateMemoryUndrained(page, 8, assume_locks, true);
        } else if (run_end == page) {
            run_end += Page;
        } else {
            flush_run();
            run_begin = page;
            run_end = page + Page;
        }
    }
    flush_run();
    close_window();
    if (pages != 0) {
        BbFault::prepare_ranges.fetch_add(1, std::memory_order_relaxed);
        BbFault::prepare_pages.fetch_add(pages, std::memory_order_relaxed);
    }
    BbFault::prepare_ns.fetch_add(
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() -
                                                             start_time)
            .count(),
        std::memory_order_relaxed);
}

void Rasterizer::DrainForCpuWrite(VAddr addr, u64 size) {
    if (!draw_pipe || !OnStageA() || draw_pipe->Idle()) {
        return; // DrainDrawPipe does nothing off the GPU command thread, or with nothing queued
    }
    if (BbFault::DrainAlways() || !UseDrawPipe()) {
        BbFault::drains_done.fetch_add(1, std::memory_order_relaxed);
        DrainDrawPipe();
        return;
    }
    if (!fault_tracking) {
        // From here on the packets list what they read; the ones queued until now do not: this
        // fault waits for them.
        fault_tracking = true;
        BbFault::drains_done.fetch_add(1, std::memory_order_relaxed);
        DrainDrawPipe();
        return;
    }
    // Correctness first: ranges too large for the granule tables wait.
    u64 newest = fault_unknown_packet;
    if (size <= 16_MB) {
        newest = std::max(newest, fault_reads.Newest(addr, size));
    } else {
        newest = draw_pipe->NextPacket();
    }
    if (draw_pipe->ReachedPacket(newest)) {
        BbFault::drains_skipped.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    BbFault::drains_done.fetch_add(1, std::memory_order_relaxed);
    DrainDrawPipe();
}

void Rasterizer::NoteFaultRead(VAddr address, u64 size) {
    if (!fault_tracking || size == 0 || !draw_pipe || !OnStageA()) {
        return;
    }
    if (size > 256_MB || address + size < address) {
        fault_unknown_packet = draw_pipe->NextPacket();
        return;
    }
    fault_reads.Note(address, size, draw_pipe->NextPacket());
}

void Rasterizer::NoteFaultImage(const AmdGpu::Image& sharp) {
    const VAddr address = sharp.Address();
    if (address == 0) {
        return; // BindTextures binds a null image
    }
    const auto format = sharp.GetDataFmt();
    if (format == AmdGpu::DataFormat::FormatInvalid) {
        return; // as above
    }
    u32 bits = 128;
    if (static_cast<u32>(format) <= static_cast<u32>(AmdGpu::DataFormat::FormatBc7)) {
        bits = AmdGpu::NumBitsPerElement(format);
        if (bits == 0 || bits > 128) {
            bits = 128;
        }
    }
    const auto type = sharp.GetType();
    const bool one_d = type == AmdGpu::ImageType::Color1D || type == AmdGpu::ImageType::Color1DArray;
    // An upper bound of the image's bytes in guest memory (padded dimensions, mips, slices, samples).
    const u64 width = Common::AlignUp<u64>(std::max<u64>(sharp.width + 1, sharp.Pitch()), 256);
    const u64 height = one_d ? sharp.height + 1 : Common::AlignUp<u64>(sharp.height + 1, 256);
    const u64 slices = type == AmdGpu::ImageType::Color3D
                           ? u64(sharp.depth) + 1
                           : std::max<u64>(sharp.NumLayers(), 1);
    u64 bytes = width * height * slices * sharp.NumSamples() * bits / 8;
    if (sharp.NumLevels() > 1) {
        bytes *= 2;
    }
    constexpr u64 Slack = 64_KB; // swizzle bits of the base address, tails
    const VAddr from = address > Slack ? address - Slack : 0;
    NoteFaultRead(from, address - from + bytes + Slack * (1 + u64(sharp.NumLevels())));
}

void Rasterizer::NoteFaultStageReads(const Shader::Info& stage) {
    if (stage.uses_dma) {
        fault_unknown_packet = draw_pipe->NextPacket(); // reads anywhere
        return;
    }
    for (const auto& desc : stage.buffers) {
        if (desc.IsSpecial()) {
            continue;
        }
        const auto vsharp = desc.GetSharp(stage);
        if (vsharp.base_address != 0 && vsharp.GetSize() != 0) {
            NoteFaultRead(vsharp.base_address, vsharp.GetSize());
        }
    }
    for (const auto& desc : stage.images) {
        NoteFaultImage(desc.GetSharp(stage));
    }
    for (const auto& desc : stage.fmasks) {
        NoteFaultImage(desc.GetSharp(stage));
    }
}

void Rasterizer::NoteFaultTargets() {
    const auto& regs = liverpool->regs;
    constexpr u64 Meta = 8_MB;
    for (const auto& cb : regs.color_buffers) {
        if (!cb) {
            continue;
        }
        // At most 16 bytes per element: an upper bound of a slice.
        const u64 slice = u64(cb.slice.tile_max + 1) * 64 * 16 * cb.NumSamples();
        NoteFaultRead(cb.Address(), slice * cb.NumSlices());
        if (cb.CmaskAddress() != 0) {
            NoteFaultRead(cb.CmaskAddress(), Meta);
        }
        if (cb.FmaskAddress() != 0) {
            NoteFaultRead(cb.FmaskAddress(), Meta);
        }
    }
    const auto& depth = regs.depth_buffer;
    const u64 depth_slice = u64(depth.depth_slice.tile_max + 1) * 64 * 4 * depth.NumSamples();
    const u64 depth_bytes = depth_slice * regs.depth_view.NumSlices();
    for (const u64 address : {depth.DepthAddress(), depth.DepthWriteAddress(),
                              depth.StencilAddress(), depth.StencilWriteAddress()}) {
        if (address != 0) {
            NoteFaultRead(address, depth_bytes);
        }
    }
    if (const VAddr htile = regs.depth_htile_data_base.GetAddress(); htile != 0) {
        NoteFaultRead(htile, Meta);
    }
}

bool Rasterizer::ReadMemory(VAddr addr, u64 size, bool assume_locks) {
    DrainDrawPipe();
    if (!IsMapped(addr, size)) {
        // Not GPU mapped memory, can skip invalidation logic entirely.
        return false;
    }
    buffer_cache.ReadMemory(addr, size, false, assume_locks);
    return true;
}

void Rasterizer::ProcessDownloadImages() {
    DrainDrawPipe();
    texture_cache.ProcessDownloadImages();
}

bool Rasterizer::IsMapped(VAddr addr, u64 size) {
    if (size == 0) {
        // There is no memory, so not mapped.
        return false;
    }
    if (static_cast<u64>(addr) > std::numeric_limits<u64>::max() - size) {
        // Memory range wrapped the address space, cannot be mapped.
        return false;
    }
    const auto range = decltype(mapped_ranges)::interval_type::right_open(addr, addr + size);

    Common::RecursiveSharedLock lock{mapped_ranges_mutex};
    return boost::icl::contains(mapped_ranges, range);
}

void Rasterizer::MapMemory(VAddr addr, u64 size) {
    // bbport BB_UMA: a new mapping starts without traps (the runtime forgot them): without marks.
    BbUma::Dynamic::Forget(addr, size);
    {
        std::scoped_lock lock{mapped_ranges_mutex};
        mapped_ranges += decltype(mapped_ranges)::interval_type::right_open(addr, addr + size);
    }
    buffer_cache.NotePreuploadMapping(addr, size, true);
}

void Rasterizer::RegisterMemory(VAddr addr, u64 size) {
    page_manager.OnGpuMap(addr, size);
}

void Rasterizer::UnmapMemory(VAddr addr, u64 size) {
    if (mesh_lod) {
        mesh_lod->Written(addr, size); // its watches go before the mapping does
    }
    BbUma::Dynamic::Forget(addr, size); // bbport BB_UMA: the traps go with the mapping
    buffer_cache.NotePreuploadMapping(addr, size, false);
    buffer_cache.UnmapInPlace(addr, size);
    buffer_cache.DropTwins(addr, size);
    DrainDrawPipe();
    buffer_cache.InvalidateMemory(addr, size);
    texture_cache.UnmapMemory(addr, size);
    {
        std::scoped_lock lock{mapped_ranges_mutex};
        mapped_ranges -= decltype(mapped_ranges)::interval_type::right_open(addr, addr + size);
    }
}

void Rasterizer::UpdateDynamicState(const GraphicsPipeline* pipeline, const bool is_indexed) const {
    BB_SECTION(UpdateDynamicState);
    UpdateViewportScissorState();
    UpdateDepthStencilState();
    UpdatePrimitiveState(is_indexed);
    UpdateRasterizationState();
    UpdateColorBlendingState(pipeline);

    auto& dynamic_state = scheduler.GetDynamicState();
    if (PassProbe::Enabled() && GameTargets(pipeline->GetGraphicsKey()) >= 4) {
        PassProbe::Apply(dynamic_state, instance.IsDynamicColorWriteMaskSupported());
    }
    dynamic_state.CommitWith(instance.IsDepthBoundsSupported(),
                             instance.IsDynamicColorWriteMaskSupported(),
                             instance.IsAttachmentFeedbackLoopLayoutSupported(),
                             [&](auto&& command) { scheduler.Record(std::move(command)); });
}

static AmdGpu::Scissor CombinedScissor(const AmdGpu::Regs& regs);

u8 Rasterizer::OverwrittenTargets(const GraphicsPipeline* pipeline, const RenderState& state,
                                  bool is_indexed, u32 index_offset) {
    static const bool on = BbPassLoad::Switch("BB_PASS_DISCARD");
    static const bool log = std::getenv("BB_PASS_LOG") != nullptr;
    if (!on) {
        return 0;
    }
    const auto& regs = Regs();
    const auto& key = pipeline->GetGraphicsKey();
    const auto& stages = pipeline->GetStages();
    const auto* vs = stages[u32(Shader::SwStage::Vertex)];
    const auto* ps = stages[u32(Shader::SwStage::Fragment)];
    const u32 count = regs.num_indices;
    // Only draws that could be a full-screen rectangle or triangle.
    if (!vs || !ps || (count != 3 && count != 4) || regs.num_instances.NumInstances() == 0) {
        return 0;
    }
    const auto no = [&](const char* why) -> u8 {
        if (log || scene_debug_frame) {
            static std::set<std::tuple<u64, u64, const char*>> told;
            // (A BB_SCENE_DEBUG frame tells every draw.)
            if (scene_debug_frame || (told.size() < 500 && told.emplace(vs->pgm_hash, ps->pgm_hash, why).second)) {
                std::printf("Pass load kept: vs %016llx ps %016llx %ux%u: %s\n",
                            (unsigned long long)vs->pgm_hash, (unsigned long long)ps->pgm_hash,
                            u32(state.width), u32(state.height), why);
            }
        }
        return 0;
    };
    // Every condition below is needed for "each pixel of the render area gets a value that does
    // not depend on its old one".
    for (const auto* info : stages) {
        if (info && info != vs && info != ps) {
            return no("geometry or tessellation stage"); // they may move or drop primitives
        }
    }
    // One layer, one sample, no upscaler redirect, jitter or UI stretching, which move the
    // corners. A reduced scene pass scales viewport, scissor and clip-disabled corners alike by
    // target_scale: it is judged in the guest's coordinates, against the guest's target size.
    if (state.num_layers != 1 || key.num_samples > 1 || key.motion_vectors ||
        upscaler->Enabled() || !(target_scale[0] > 0.0f && target_scale[1] > 0.0f) ||
        (BbOutput::Shape() != 1.0f && Draws2D(pipeline)) ||
        draw_jitter[0] != 0.0f || draw_jitter[1] != 0.0f || ui_placement.edge_x != 0.0f) {
        return no("layers, samples or redirected targets");
    }
    // The draw reads a target it writes: the old contents are its input.
    if (attachment_feedback_loop) {
        return no("samples its own target");
    }
    // No depth, stencil or bounds test can reject a pixel: none is attached.
    if (db_desc.first) {
        return no("depth or stencil test");
    }
    // The shader cannot drop a pixel or a sample (unknown for shaders from an older cache: false).
    if (!ps->covers_pixels) {
        return no("discard or sample mask in the fragment shader");
    }
    using Prim = AmdGpu::PrimitiveType;
    BbPassLoad::Shape shape;
    switch (key.prim_type) {
    case Prim::RectList:
        shape = BbPassLoad::Shape::RectList;
        break;
    case Prim::TriangleStrip:
        shape = BbPassLoad::Shape::TriangleStrip;
        break;
    case Prim::TriangleList:
        shape = BbPassLoad::Shape::TriangleList;
        break;
    case Prim::QuadList:
    case Prim::TriangleFan:
        shape = BbPassLoad::Shape::Ring;
        break;
    default:
        return no("primitive type");
    }
    // Rect lists are never culled. A strip or a triangle may be, by the way it winds: checked on its corners below
    // (bbport: this game leaves culling on for its full-screen strips, so none was ever proven). BB_PASS_WINDING=0 or
    // pass_winding=0 by hand: as before, culling has to be off. A ring's winding is not checked.
    if (key.polygon_mode != AmdGpu::PolygonMode::Fill) {
        return no("not filled");
    }
    const bool culls = key.prim_type != Prim::RectList &&
                       (regs.polygon_control.cull_front || regs.polygon_control.cull_back);
    static const bool winding_started = BbPassLoad::Switch("BB_PASS_WINDING");
    const int winding_live = BbLive::pass_winding.load(std::memory_order_relaxed);
    if (culls && (shape == BbPassLoad::Shape::Ring || !(winding_live < 0 ? winding_started : winding_live != 0))) {
        return no("culling");
    }
    if (regs.color_control.mode != AmdGpu::ColorControl::OperationMode::Normal) {
        return no("color control mode");
    }
    // The corners are the vertex data: read them.
    const auto& fetch = pipeline->GetFetchShader();
    const u32* code = reinterpret_cast<const u32*>(vs->ProgramBase());
    if (!fetch || !code || !BbPassLoad::PassThroughPosition(code)) {
        return no("vertex shader does not pass its position through");
    }
    const Shader::Gcn::VertexAttribute* position = nullptr;
    u32 position_index = 0;
    for (u32 i = 0; i < fetch->attributes.size(); ++i) {
        if (fetch->attributes[i].dest_vgpr == 4) {
            position = &fetch->attributes[i];
            position_index = i;
        }
    }
    if (!position || u32(position->GetStepRate()) != 0 || position->num_elements > 4) {
        return no("no plain position attribute");
    }
    // As GraphicsPipeline::GetVertexInputs takes the V#s.
    const AmdGpu::Buffer buffer = packet_vsharps.size() == fetch->attributes.size()
                                      ? packet_vsharps[position_index]
                                      : position->GetSharp(*vs);
    const auto format = buffer.GetDataFmt();
    const auto select = buffer.DstSelect();
    const u32 components = format == AmdGpu::DataFormat::Format32_32 ? 2
                           : format == AmdGpu::DataFormat::Format32_32_32 ? 3
                           : format == AmdGpu::DataFormat::Format32_32_32_32 ? 4
                                                                             : 0;
    if (!components || buffer.GetNumberFmt() != AmdGpu::NumberFormat::Float ||
        buffer.GetStride() < components * 4 || select.r != AmdGpu::CompSwizzle::Red ||
        select.g != AmdGpu::CompSwizzle::Green) {
        return no("position format");
    }
    const bool z_data = select.b == AmdGpu::CompSwizzle::Blue && components >= 3 &&
                        position->num_elements >= 3;
    if (!z_data && select.b != AmdGpu::CompSwizzle::Zero &&
        select.b != AmdGpu::CompSwizzle::One) {
        return no("position depth swizzle");
    }
    // Readable here: in the game's memory and not newer on the GPU.
    const auto readable = [&](VAddr address, u64 size) {
        return address && memory->IsValidGpuMapping(address, 0) &&
               memory->ClampRangeSize(address, size) == size &&
               !buffer_cache.IsRegionGpuModified(address, size);
    };
    const u32 index_size =
        regs.index_buffer_type.index_type == AmdGpu::IndexType::Index16 ? 2u : 4u;
    VAddr indices = 0;
    if (is_indexed) {
        indices = regs.index_base_address.Address<VAddr>() + u64(index_offset) * index_size;
        if (regs.enable_primitive_restart != 0 || !readable(indices, u64(count) * index_size)) {
            return no("indices");
        }
    }
    const u32 first = GetDrawOffsets(regs, *vs, fetch).first;
    const auto& viewport = regs.viewports[0];
    const auto& control = regs.viewport_control;
    const float x_offset = control.xoffset_enable ? viewport.xoffset : 0.f;
    const float x_scale = control.xscale_enable ? viewport.xscale : 1.f;
    const float y_offset = control.yoffset_enable ? viewport.yoffset : 0.f;
    const float y_scale = control.yscale_enable ? viewport.yscale : 1.f;
    std::array<BbPassLoad::Point, 4> corners{};
    for (u32 i = 0; i < count; ++i) {
        u64 vertex = i;
        if (is_indexed) {
            vertex = index_size == 2 ? reinterpret_cast<const u16*>(indices)[i]
                                     : reinterpret_cast<const u32*>(indices)[i];
        }
        const VAddr address = buffer.base_address + (vertex + first) * buffer.GetStride();
        const u32 bytes = z_data ? 12 : 8;
        if (vertex + first >= buffer.num_records || !readable(address, bytes)) {
            return no("vertex data");
        }
        float v[3] = {0.f, 0.f, select.b == AmdGpu::CompSwizzle::One ? 1.f : 0.f};
        std::memcpy(v, reinterpret_cast<const void*>(address), bytes);
        // Depth inside both clip ranges, so that nothing is clipped away.
        if (!(v[2] >= 0.f && v[2] <= 1.f)) {
            return no("depth of a corner");
        }
        // The same transform for both kinds: the viewport's, or the clip-disabled shader's.
        corners[i] = {v[0] * x_scale + x_offset, v[1] * y_scale + y_offset};
    }
    const float width = float(state.width) / target_scale[0];
    const float height = float(state.height) / target_scale[1];
    if (!BbPassLoad::CoversTarget(shape, {corners.data(), count}, width, height)) {
        return no("does not cover the target");
    }
    if (culls && !BbPassLoad::FacingKept({corners.data(), count}, regs.polygon_control.cull_front,
                                         regs.polygon_control.cull_back,
                                         regs.polygon_control.front_face == AmdGpu::FrontFace::CounterClockwise)) {
        return no("culled by its winding");
    }
    // Clipping cuts primitives at the viewport's edges, and the scissors cut pixels.
    if (!regs.IsClipDisabled() &&
        (viewport.xscale == 0 || x_offset - std::fabs(x_scale) > 0.25f ||
         x_offset + std::fabs(x_scale) < width - 0.25f ||
         y_offset - std::fabs(y_scale) > 0.25f ||
         y_offset + std::fabs(y_scale) < height - 0.25f)) {
        return no("viewport smaller than the target");
    }
    AmdGpu::Scissor scissor = CombinedScissor(regs);
    if (regs.mode_control.vport_scissor_enable) {
        const auto& own = regs.viewport_scissors[0];
        scissor.top_left_x = std::max<s32>(scissor.top_left_x, s16(own.top_left_x));
        scissor.top_left_y = std::max<s32>(scissor.top_left_y, s16(own.top_left_y));
        scissor.bottom_right_x = std::min<s32>(AmdGpu::Scissor::Clamp(scissor.bottom_right_x),
                                               own.bottom_right_x);
        scissor.bottom_right_y = std::min<s32>(AmdGpu::Scissor::Clamp(scissor.bottom_right_y),
                                               own.bottom_right_y);
    }
    if (scissor.top_left_x > 0 || scissor.top_left_y > 0 ||
        float(scissor.bottom_right_x) < width - 0.25f ||
        float(scissor.bottom_right_y) < height - 0.25f) {
        return no("scissor");
    }
    // Per attachment: written whole (every component it has), and not combined with the old
    // value (no blending, plain copy).
    if (key.logic_op != AmdGpu::ColorControl::LogicOp::Copy) {
        return no("logic op");
    }
    u8 mask = 0;
    for (u32 cb = 0; cb < state.num_color_attachments; ++cb) {
        if (!state.color_attachments[cb].image_view || !cb_descs[cb].first ||
            !(ps->mrt_mask & (1u << cb)) || key.blend_controls[cb].enable) {
            continue;
        }
        const auto& image = texture_cache.GetImage(cb_descs[cb].first);
        const vk::Format vk_format = image.info.pixel_format;
        const u32 has = vk::componentCount(vk_format);
        const u32 needed = has >= 4 ? 0xFu : (1u << has) - 1;
        if ((u32(VkColorComponentFlags(key.write_masks[cb])) & needed) != needed ||
            image.backing->num_samples != 1) {
            continue;
        }
        mask |= u8(1u << cb);
    }
    if (!mask) {
        return no("blended or partly written");
    }
    if (log) {
        static std::set<std::pair<u64, u64>> told;
        if (told.size() < 500 && told.emplace(vs->pgm_hash, ps->pgm_hash).second) {
            std::printf("Pass load left out: vs %016llx ps %016llx %ux%u mask %#x\n",
                        (unsigned long long)vs->pgm_hash, (unsigned long long)ps->pgm_hash,
                        u32(state.width), u32(state.height), u32(mask));
        }
    }
    return mask;
}

u8 Rasterizer::ReplacedTargets(const GraphicsPipeline* pipeline, u32 targets, u32 width, u32 height,
                               bool reduced) {
    static const bool started = BbPassLoad::Switch("BB_SCENE_OVERWRITE");
    const int live = BbLive::scene_overwrite.load(std::memory_order_relaxed);
    if (!direct_draw || (live < 0 ? !started : live == 0)) {
        return 0;
    }
    RenderState probe{};
    probe.width = width;
    probe.height = height;
    probe.num_layers = 1;
    probe.num_color_attachments = targets;
    u8 whole = 0; // targets that the pass's area covers and that are one picture
    bool saves = false;
    for (u32 cb = 0; cb < targets; ++cb) {
        const auto& [id, desc] = cb_descs[cb];
        if (!id) {
            continue;
        }
        const auto& image = texture_cache.GetImage(id);
        const u32 level = desc.view_info.range.base.level;
        probe.color_attachments[cb].image_view = vk::ImageView(reinterpret_cast<VkImageView>(1));
        if (image.binding.is_bound || image.binding.needs_rebind || desc.view_info.range.base.layer ||
            std::max(image.info.size.width >> level, 1u) != width ||
            std::max(image.info.size.height >> level, 1u) != height ||
            (!reduced && (image.info.resources.levels != 1 || image.info.resources.layers != 1))) {
            continue;
        }
        whole |= u8(1u << cb);
        saves |= reduced ? scene_targets->WouldCopy(image, level) : scene_targets->NativeStale(image);
    }
    // (The proof reads the draw's corners: only where there is a copy to leave out.)
    if (!saves) {
        return 0;
    }
    // As the draw will be made, in the game's own coordinates.
    target_scale = {1.0f, 1.0f};
    ui_placement = {};
    draw_jitter = title_upscaler ? title_upscaler->Jitter() : std::array<float, 2>{};
    return whole & OverwrittenTargets(pipeline, probe, direct_draw->first, direct_draw->second);
}

// bbport: screen, window and generic scissor together (also OverwrittenTargets).
static AmdGpu::Scissor CombinedScissor(const AmdGpu::Regs& regs) {
    const auto combined_scissor_value_tl = [](s16 scr, s16 win, s16 gen, s16 win_offset) {
        return std::max({scr, s16(win + win_offset), s16(gen + win_offset)});
    };
    const auto combined_scissor_value_br = [](s16 scr, s16 win, s16 gen, s16 win_offset) {
        return std::min({scr, s16(win + win_offset), s16(gen + win_offset)});
    };
    const bool enable_offset = !regs.window_scissor.window_offset_disable;

    AmdGpu::Scissor scsr{};
    scsr.top_left_x = combined_scissor_value_tl(
        regs.screen_scissor.top_left_x, s16(regs.window_scissor.top_left_x),
        s16(regs.generic_scissor.top_left_x),
        enable_offset ? regs.window_offset.window_x_offset : 0);
    scsr.top_left_y = combined_scissor_value_tl(
        regs.screen_scissor.top_left_y, s16(regs.window_scissor.top_left_y),
        s16(regs.generic_scissor.top_left_y),
        enable_offset ? regs.window_offset.window_y_offset : 0);
    scsr.bottom_right_x = combined_scissor_value_br(
        regs.screen_scissor.bottom_right_x, regs.window_scissor.bottom_right_x,
        regs.generic_scissor.bottom_right_x,
        enable_offset ? regs.window_offset.window_x_offset : 0);
    scsr.bottom_right_y = combined_scissor_value_br(
        regs.screen_scissor.bottom_right_y, regs.window_scissor.bottom_right_y,
        regs.generic_scissor.bottom_right_y,
        enable_offset ? regs.window_offset.window_y_offset : 0);
    return scsr;
}

void Rasterizer::UpdateViewportScissorState() const {
    const auto& regs = Regs();
    const AmdGpu::Scissor scsr = CombinedScissor(regs);

    boost::container::static_vector<vk::Viewport, AmdGpu::NUM_VIEWPORTS> viewports;
    boost::container::static_vector<vk::Rect2D, AmdGpu::NUM_VIEWPORTS> scissors;

    if (regs.polygon_control.enable_window_offset &&
        (regs.window_offset.window_x_offset != 0 || regs.window_offset.window_y_offset != 0)) {
        LOG_ERROR(Render_Vulkan,
                  "PA_SU_SC_MODE_CNTL.VTX_WINDOW_OFFSET_ENABLE support is not yet implemented.");
    }

    const auto& vp_ctl = regs.viewport_control;
    for (u32 i = 0; i < AmdGpu::NUM_VIEWPORTS; i++) {
        const auto& vp = regs.viewports[i];
        const auto& vp_d = regs.viewport_depths[i];
        if (vp.xscale == 0) {
            continue;
        }

        const auto zoffset = vp_ctl.zoffset_enable ? vp.zoffset : 0.f;
        const auto zscale = vp_ctl.zscale_enable ? vp.zscale : 1.f;

        vk::Viewport viewport{};

        // https://gitlab.freedesktop.org/mesa/mesa/-/blob/209a0ed/src/amd/vulkan/radv_pipeline_graphics.c#L688-689
        // https://gitlab.freedesktop.org/mesa/mesa/-/blob/209a0ed/src/amd/vulkan/radv_cmd_buffer.c#L3103-3109
        // When the clip space is ranged [-1...1], the zoffset is centered.
        // By reversing the above viewport calculations, we get the following:
        if (regs.clipper_control.clip_space == AmdGpu::ClipSpace::MinusWToW) {
            viewport.minDepth = zoffset - zscale;
            viewport.maxDepth = zoffset + zscale;
        } else {
            viewport.minDepth = zoffset;
            viewport.maxDepth = zoffset + zscale;
        }

        if (!instance.IsDepthRangeUnrestrictedSupported()) {
            // Unrestricted depth range not supported by device. Restrict to valid range.
            viewport.minDepth = std::max(viewport.minDepth, 0.f);
            viewport.maxDepth = std::min(viewport.maxDepth, 1.f);
        }

        if (regs.IsClipDisabled()) {
            // In case if clipping is disabled we patch the shader to convert vertex position
            // from screen space coordinates to NDC by defining a render space as full hardware
            // window range [0..16383, 0..16383] and setting the viewport to its size.
            viewport.x = 0.f;
            viewport.y = 0.f;
            viewport.width = float(std::min<u32>(instance.GetMaxViewportWidth(), 16_KB));
            viewport.height = float(std::min<u32>(instance.GetMaxViewportHeight(), 16_KB));
        } else {
            const auto xoffset = vp_ctl.xoffset_enable ? vp.xoffset : 0.f;
            const auto xscale = vp_ctl.xscale_enable ? vp.xscale : 1.f;
            const auto yoffset = vp_ctl.yoffset_enable ? vp.yoffset : 0.f;
            const auto yscale = vp_ctl.yscale_enable ? vp.yscale : 1.f;

            // bbport: sub-pixel jitter of scene geometry for the temporal upscaler; the same
            // shift as jittering the projection.
            // bbport: a part of the screen the 2D draws into moves towards the middle with it.
            const float left = 960.0f + (xoffset - xscale - 960.0f) * ui_viewport[0];
            const float top = 540.0f + (yoffset - yscale - 540.0f) * ui_viewport[1];
            viewport.x = ((ui_viewport[0] == 1.0f ? xoffset - xscale : left) + ui_shift[0]) * target_scale[0] +
                         draw_jitter[0];
            viewport.y = ((ui_viewport[1] == 1.0f ? yoffset - yscale : top) + ui_shift[1]) * target_scale[1] +
                         draw_jitter[1];
            viewport.width = xscale * 2.0f * target_scale[0] * ui_viewport[0];
            viewport.height = yscale * 2.0f * target_scale[1] * ui_viewport[1];
        }

        viewports.push_back(viewport);

        auto vp_scsr = scsr;
        if (regs.mode_control.vport_scissor_enable) {
            vp_scsr.top_left_x =
                std::max(vp_scsr.top_left_x, s16(regs.viewport_scissors[i].top_left_x));
            vp_scsr.top_left_y =
                std::max(vp_scsr.top_left_y, s16(regs.viewport_scissors[i].top_left_y));
            vp_scsr.bottom_right_x = std::min(AmdGpu::Scissor::Clamp(vp_scsr.bottom_right_x),
                                              regs.viewport_scissors[i].bottom_right_x);
            vp_scsr.bottom_right_y = std::min(AmdGpu::Scissor::Clamp(vp_scsr.bottom_right_y),
                                              regs.viewport_scissors[i].bottom_right_y);
        }
        // bbport: a scissor of the 2D goes with it; an edge on or past the screen's stays there (fills).
        if (ui_scissor[0] != 1.0f || ui_scissor[1] != 1.0f) {
            const auto towards = [](s32 v, s32 full, float by) {
                return v <= 0 || v >= full ? v : s32(std::lround(full / 2 + (v - full / 2) * by));
            };
            const s32 x0 = towards(vp_scsr.top_left_x, 1920, ui_scissor[0]);
            const s32 y0 = towards(vp_scsr.top_left_y, 1080, ui_scissor[1]);
            vp_scsr.bottom_right_x = towards(vp_scsr.bottom_right_x, 1920, ui_scissor[0]);
            vp_scsr.bottom_right_y = towards(vp_scsr.bottom_right_y, 1080, ui_scissor[1]);
            vp_scsr.top_left_x = x0;
            vp_scsr.top_left_y = y0;
        }
        // bbport: and with a panel that moves to an edge.
        if (ui_shift[0] != 0.0f || ui_shift[1] != 0.0f) {
            const auto moved = [](s32 v, s32 full, float by) {
                return v <= 0 || v >= full ? v : std::clamp(v + s32(std::lround(by)), 0, full);
            };
            vp_scsr.top_left_x = moved(vp_scsr.top_left_x, 1920, ui_shift[0]);
            vp_scsr.top_left_y = moved(vp_scsr.top_left_y, 1080, ui_shift[1]);
            vp_scsr.bottom_right_x = moved(vp_scsr.bottom_right_x, 1920, ui_shift[0]);
            vp_scsr.bottom_right_y = moved(vp_scsr.bottom_right_y, 1080, ui_shift[1]);
        }
        if (target_scale[0] != 1.0f || target_scale[1] != 1.0f) {
            const auto scale = [](s32 v, float f) { return s32(std::lround(float(v) * f)); };
            const s32 x0 = scale(vp_scsr.top_left_x, target_scale[0]);
            const s32 y0 = scale(vp_scsr.top_left_y, target_scale[1]);
            const s32 x1 = scale(vp_scsr.top_left_x + s32(vp_scsr.GetWidth()), target_scale[0]);
            const s32 y1 = scale(vp_scsr.top_left_y + s32(vp_scsr.GetHeight()), target_scale[1]);
            scissors.push_back({
                .offset = {x0, y0},
                .extent = {u32(std::max(x1 - x0, 0)), u32(std::max(y1 - y0, 0))},
            });
        } else {
            scissors.push_back({
                .offset = {vp_scsr.top_left_x, vp_scsr.top_left_y},
                .extent = {vp_scsr.GetWidth(), vp_scsr.GetHeight()},
            });
        }
    }

    if (viewports.empty()) {
        // Vulkan requires providing at least one viewport.
        constexpr vk::Viewport empty_viewport = {
            .x = -1.0f,
            .y = -1.0f,
            .width = 1.0f,
            .height = 1.0f,
            .minDepth = 0.0f,
            .maxDepth = 1.0f,
        };
        constexpr vk::Rect2D empty_scissor = {
            .offset = {0, 0},
            .extent = {1, 1},
        };
        viewports.push_back(empty_viewport);
        scissors.push_back(empty_scissor);
    }

    if (world_row_height) { // PORT-PAD3: one of the two pictures in the words' target, nothing of it in the other
        const s32 top = world_row * world_row_height;
        for (auto& viewport : viewports) viewport.y += float(top);
        for (auto& scissor : scissors) {
            const s32 from = std::clamp(scissor.offset.y, 0, world_row_height);
            const s32 to = std::clamp(scissor.offset.y + s32(std::min<u32>(scissor.extent.height, 16384)), from, world_row_height);
            scissor.offset.y = top + from;
            scissor.extent.height = u32(to - from);
        }
    }

    auto& dynamic_state = scheduler.GetDynamicState();
    dynamic_state.SetViewports(viewports);
    dynamic_state.SetScissors(scissors);
}

void Rasterizer::UpdateDepthStencilState() const {
    const auto& regs = Regs();
    auto& dynamic_state = scheduler.GetDynamicState();

    const auto depth_test_enabled =
        regs.depth_control.depth_enable && regs.depth_buffer.DepthValid();
    dynamic_state.SetDepthTestEnabled(depth_test_enabled);
    if (depth_test_enabled) {
        dynamic_state.SetDepthWriteEnabled(regs.depth_control.depth_write_enable &&
                                           !regs.depth_render_control.depth_clear_enable);
        dynamic_state.SetDepthCompareOp(LiverpoolToVK::CompareOp(regs.depth_control.depth_func));
    }

    const auto depth_bounds_test_enabled = regs.depth_control.depth_bounds_enable;
    dynamic_state.SetDepthBoundsTestEnabled(depth_bounds_test_enabled);
    if (depth_bounds_test_enabled) {
        dynamic_state.SetDepthBounds(regs.depth_bounds_min, regs.depth_bounds_max);
    }

    const auto depth_bias_enabled = regs.polygon_control.NeedsBias();
    dynamic_state.SetDepthBiasEnabled(depth_bias_enabled);
    if (depth_bias_enabled) {
        const bool front = regs.polygon_control.enable_polygon_offset_front;
        dynamic_state.SetDepthBias(
            front ? regs.poly_offset.front_offset : regs.poly_offset.back_offset,
            regs.poly_offset.depth_bias,
            (front ? regs.poly_offset.front_scale : regs.poly_offset.back_scale) / 16.f);
    }

    const auto stencil_test_enabled =
        regs.depth_control.stencil_enable && regs.depth_buffer.StencilValid();
    dynamic_state.SetStencilTestEnabled(stencil_test_enabled);
    if (stencil_test_enabled) {
        const StencilOps front_ops{
            .fail_op = LiverpoolToVK::StencilOp(regs.stencil_control.stencil_fail_front),
            .pass_op = LiverpoolToVK::StencilOp(regs.stencil_control.stencil_zpass_front),
            .depth_fail_op = LiverpoolToVK::StencilOp(regs.stencil_control.stencil_zfail_front),
            .compare_op = LiverpoolToVK::CompareOp(regs.depth_control.stencil_ref_func),
        };
        const StencilOps back_ops = regs.depth_control.backface_enable ? StencilOps{
            .fail_op = LiverpoolToVK::StencilOp(regs.stencil_control.stencil_fail_back),
            .pass_op = LiverpoolToVK::StencilOp(regs.stencil_control.stencil_zpass_back),
            .depth_fail_op = LiverpoolToVK::StencilOp(regs.stencil_control.stencil_zfail_back),
            .compare_op = LiverpoolToVK::CompareOp(regs.depth_control.stencil_bf_func),
        } : front_ops;
        dynamic_state.SetStencilOps(front_ops, back_ops);

        const bool stencil_clear = regs.depth_render_control.stencil_clear_enable;
        const auto front = regs.stencil_ref_front;
        const auto back =
            regs.depth_control.backface_enable ? regs.stencil_ref_back : regs.stencil_ref_front;
        // GCN REPLACE_OP writes DB_STENCILREFMASK.STENCILOPVAL, so a face whose stencil ops
        // include ReplaceOp takes its Vulkan reference from op_val.
        const auto& sc = regs.stencil_control;
        const auto uses_op_val = [](AmdGpu::StencilFunc fail, AmdGpu::StencilFunc zpass,
                                    AmdGpu::StencilFunc zfail) {
            return fail == AmdGpu::StencilFunc::ReplaceOp ||
                   zpass == AmdGpu::StencilFunc::ReplaceOp ||
                   zfail == AmdGpu::StencilFunc::ReplaceOp;
        };
        const bool front_op =
            uses_op_val(sc.stencil_fail_front, sc.stencil_zpass_front, sc.stencil_zfail_front);
        const bool back_op =
            regs.depth_control.backface_enable
                ? uses_op_val(sc.stencil_fail_back, sc.stencil_zpass_back, sc.stencil_zfail_back)
                : front_op;
        const auto ref_conflict = [](AmdGpu::CompareFunc func, const AmdGpu::StencilRefMask& ref) {
            return func != AmdGpu::CompareFunc::Always && func != AmdGpu::CompareFunc::Never &&
                   ref.stencil_test_val != ref.stencil_op_val;
        };
        if ((front_op && ref_conflict(regs.depth_control.stencil_ref_func, front)) ||
            (back_op && regs.depth_control.backface_enable &&
             ref_conflict(regs.depth_control.stencil_bf_func, back))) {
            LOG_WARNING(Render_Vulkan, "Stencil test requires test_val while ReplaceOp requires "
                                       "op_val; the stencil test will use op_val");
        }
        dynamic_state.SetStencilReferences(front_op ? front.stencil_op_val : front.stencil_test_val,
                                           back_op ? back.stencil_op_val : back.stencil_test_val);
        dynamic_state.SetStencilWriteMasks(!stencil_clear ? front.stencil_write_mask : 0U,
                                           !stencil_clear ? back.stencil_write_mask : 0U);
        dynamic_state.SetStencilCompareMasks(front.stencil_mask, back.stencil_mask);
    }
}

void Rasterizer::UpdatePrimitiveState(const bool is_indexed) const {
    const auto& regs = Regs();
    auto& dynamic_state = scheduler.GetDynamicState();

    const auto is_list_topology = [](const AmdGpu::PrimitiveType type) {
        const auto topology = LiverpoolToVK::PrimitiveType(type);
        return topology == vk::PrimitiveTopology::ePointList ||
               topology == vk::PrimitiveTopology::eLineList ||
               topology == vk::PrimitiveTopology::eTriangleList ||
               topology == vk::PrimitiveTopology::eLineListWithAdjacency ||
               topology == vk::PrimitiveTopology::eTriangleListWithAdjacency;
    };
    const auto is_patch_list_topology = [](const AmdGpu::PrimitiveType type) {
        // Quad and rect lists are emulated using tessellation.
        return type == AmdGpu::PrimitiveType::PatchPrimitive ||
               type == AmdGpu::PrimitiveType::QuadList || type == AmdGpu::PrimitiveType::RectList;
    };

    const auto prim_restart =
        (regs.enable_primitive_restart & 1) != 0 &&
        (instance.IsListRestartSupported() || !is_list_topology(regs.primitive_type)) &&
        (instance.IsPatchListRestartSupported() || !is_patch_list_topology(regs.primitive_type));
    if (is_indexed && prim_restart && regs.primitive_restart_index != 0xFFFF &&
        regs.primitive_restart_index != 0xFFFFFFFF) {
        BB_ODD_STATE("primitive restart index other than -1", regs.primitive_restart_index);
    }

    const auto cull_mode = LiverpoolToVK::IsPrimitiveCulled(regs.primitive_type)
                               ? LiverpoolToVK::CullMode(regs.polygon_control.CullingMode())
                               : vk::CullModeFlagBits::eNone;
    const auto front_face = LiverpoolToVK::FrontFace(regs.polygon_control.front_face);

    dynamic_state.SetPrimitiveRestartEnabled(prim_restart);
    dynamic_state.SetRasterizerDiscardEnabled(regs.clipper_control.dx_rasterization_kill);
    dynamic_state.SetCullMode(cull_mode);
    dynamic_state.SetFrontFace(front_face);
}

void Rasterizer::UpdateRasterizationState() const {
    const auto& regs = Regs();
    auto& dynamic_state = scheduler.GetDynamicState();
    dynamic_state.SetLineWidth(regs.line_control.Width());
}

void Rasterizer::UpdateColorBlendingState(const GraphicsPipeline* pipeline) const {
    const auto& regs = Regs();
    auto& dynamic_state = scheduler.GetDynamicState();
    dynamic_state.SetBlendConstants(regs.blend_constants);
    dynamic_state.SetColorWriteMasks(pipeline->GetGraphicsKey().write_masks);
    dynamic_state.SetAttachmentFeedbackLoopEnabled(attachment_feedback_loop);
}

void Rasterizer::ScopeMarkerBegin(const std::string_view& str, bool from_guest) {
    DrainDrawPipe();
    if ((from_guest && !EmulatorSettings.IsVkGuestMarkersEnabled()) ||
        (!from_guest && !EmulatorSettings.IsVkHostMarkersEnabled())) {
        return;
    }
    const auto cmdbuf = scheduler.CommandBuffer();
    cmdbuf.beginDebugUtilsLabelEXT(vk::DebugUtilsLabelEXT{
        .pLabelName = str.data(),
    });
}

void Rasterizer::ScopeMarkerEnd(bool from_guest) {
    DrainDrawPipe();
    if ((from_guest && !EmulatorSettings.IsVkGuestMarkersEnabled()) ||
        (!from_guest && !EmulatorSettings.IsVkHostMarkersEnabled())) {
        return;
    }
    const auto cmdbuf = scheduler.CommandBuffer();
    cmdbuf.endDebugUtilsLabelEXT();
}

void Rasterizer::ScopedMarkerInsert(const std::string_view& str, bool from_guest) {
    DrainDrawPipe();
    if ((from_guest && !EmulatorSettings.IsVkGuestMarkersEnabled()) ||
        (!from_guest && !EmulatorSettings.IsVkHostMarkersEnabled())) {
        return;
    }
    const auto cmdbuf = scheduler.CommandBuffer();
    cmdbuf.insertDebugUtilsLabelEXT(vk::DebugUtilsLabelEXT{
        .pLabelName = str.data(),
    });
}

void Rasterizer::ScopedMarkerInsertColor(const std::string_view& str, const u32 color,
                                         bool from_guest) {
    DrainDrawPipe();
    if ((from_guest && !EmulatorSettings.IsVkGuestMarkersEnabled()) ||
        (!from_guest && !EmulatorSettings.IsVkHostMarkersEnabled())) {
        return;
    }
    const auto cmdbuf = scheduler.CommandBuffer();
    cmdbuf.insertDebugUtilsLabelEXT(vk::DebugUtilsLabelEXT{
        .pLabelName = str.data(),
        .color = std::array<f32, 4>(
            {(f32)((color >> 16) & 0xff) / 255.0f, (f32)((color >> 8) & 0xff) / 255.0f,
             (f32)(color & 0xff) / 255.0f, (f32)((color >> 24) & 0xff) / 255.0f})});
}

std::thread::id Rasterizer::GetGpuCommandProcessorThread() {
    return liverpool->GetGpuCommandProcessorThread();
}

#ifdef __linux__
u32 Rasterizer::GetGpuCommandProcessorThreadId() {
    return liverpool->GetGpuCommandProcessorThreadId();
}
#endif

} // namespace Vulkan

namespace Vulkan {

bool Rasterizer::BindNeeded(vk::Pipeline handle) {
    // Turnip has no early return for the pipeline that is bound already: every bind marks the
    // programs, constants and descriptor state to be sent again with the next draw.
    static const bool skip = BbPassLoad::Switch("BB_BIND_SKIP");
    if (skip && handle == bound_pipeline && scheduler.BindEpoch() == bound_epoch) {
        return false;
    }
    bound_pipeline = handle;
    bound_epoch = scheduler.BindEpoch();
    return true;
}

void Rasterizer::CountDraw(vk::Pipeline handle) {
    BbPerf::Add(BbPerf::Draws);
    if (handle != counted_pipeline) {
        counted_pipeline = handle;
        BbPerf::Add(BbPerf::PipelineBinds);
    }
}

void Rasterizer::CountDispatch(vk::Pipeline handle) {
    BbPerf::Add(BbPerf::Dispatches);
    if (handle != counted_pipeline) {
        counted_pipeline = handle;
        BbPerf::Add(BbPerf::PipelineBinds);
    }
}

void Rasterizer::MarkPass(const GraphicsPipeline* pipeline, const RenderState& state) {
    auto* profiler = GpuProfiler::Get();
    if (!profiler || !scheduler.WillBeginRendering(state)) {
        return;
    }
    const auto& vs = pipeline->GetStage(Shader::SwStage::Vertex);
    const auto* ps = pipeline->GetStages()[u32(Shader::SwStage::Fragment)];
    std::array<u64, AmdGpu::NUM_COLOR_BUFFERS + 6> parts{};
    parts[0] = state.width | u64(state.height) << 32;
    parts[1] = vs.pgm_hash;
    parts[2] = ps ? ps->pgm_hash : 0;
    parts[3] = db_desc.first ? u64(texture_cache.GetImage(db_desc.first).info.pixel_format) : 0;
    for (u32 cb = 0; cb < state.num_color_attachments && cb < AmdGpu::NUM_COLOR_BUFFERS; ++cb) {
        parts[4 + cb] = cb_descs[cb].first
                            ? u64(texture_cache.GetImage(cb_descs[cb].first).info.pixel_format) + 1
                            : 0;
    }
    const u64 key = XXH3_64bits(parts.data(), sizeof(parts));
    profiler->Mark(key, [&] {
        std::string targets;
        for (u32 cb = 0; cb < state.num_color_attachments; ++cb) {
            targets += cb_descs[cb].first
                           ? vk::to_string(texture_cache.GetImage(cb_descs[cb].first).info.pixel_format)
                           : std::string{"-"};
            targets += ' ';
        }
        return fmt::format("pass {}x{} [{}] depth {} vs {:016x} ps {:016x}", state.width,
                           state.height, targets,
                           db_desc.first ? vk::to_string(
                                               texture_cache.GetImage(db_desc.first).info.pixel_format)
                                         : std::string{"-"},
                           vs.pgm_hash, ps ? ps->pgm_hash : 0);
    });
    CountPass(state);
}

// bbport (measuring mode): what a pass that begins reads into tile memory and writes back.
void Rasterizer::CountPass(const RenderState& state) {
    BbPerf::Add(BbPerf::Passes);
    if (attachment_feedback_loop) {
        BbPerf::Add(BbPerf::FeedbackPasses);
    }
    const auto bytes = [&](const VideoCore::Image& image) {
        return u64(state.width) * state.height * state.num_layers * image.backing->num_samples *
               image.info.num_bits / 8;
    };
    for (u32 cb = 0; cb < state.num_color_attachments && cb < AmdGpu::NUM_COLOR_BUFFERS; ++cb) {
        if (!cb_descs[cb].first || !state.color_attachments[cb].image_view) {
            continue;
        }
        const u64 size = bytes(texture_cache.GetImage(cb_descs[cb].first));
        if (!state.color_attachments[cb].is_clear && !(pass_discard & (1u << cb))) {
            BbPerf::Add(BbPerf::LoadBytes, size);
        }
        BbPerf::Add(BbPerf::StoreBytes, size);
    }
    if (const auto& depth = state.depth_stencil_attachment; db_desc.first && depth.image_view) {
        const u64 size = bytes(texture_cache.GetImage(db_desc.first));
        const bool cleared = depth.depth_clear;
        const bool skipped = scheduler.DepthStoreNone(depth.image_layout, cleared);
        if (!cleared) {
            BbPerf::Add(BbPerf::LoadBytes, size);
        }
        BbPerf::Add(skipped ? BbPerf::NoStoreBytes : BbPerf::StoreBytes, size);
        BbPerf::DepthPass(reinterpret_cast<u64>(&texture_cache.GetImage(db_desc.first)), cleared, skipped ? 0 : size);
    }
}

namespace {
/// bbport BB_NAN_SCAN: the float color images among a pass's attachments.
NanScan::Targets NanTargets(VideoCore::TextureCache& texture_cache, const RenderState& state,
                            const auto& cb_descs) {
    NanScan::Targets targets;
    for (u32 cb = 0; cb < state.num_color_attachments; ++cb) {
        const auto& [id, desc] = cb_descs[cb];
        const auto& attachment = state.color_attachments[cb];
        if (!id || !attachment.image_view || !NanScan::FloatFormat(desc.view_info.format)) {
            continue;
        }
        const auto& image = texture_cache.GetImage(id);
        if (image.info.num_samples > 1) {
            continue;
        }
        const u32 level = desc.view_info.range.base.level;
        const u32 width = std::max(image.info.size.width >> level, 1u);
        targets.push_back({.image = image.GetImage(),
                           .format = desc.view_info.format,
                           .layout = attachment.image_layout,
                           .level = level,
                           .layer = desc.view_info.range.base.layer,
                           .width = width,
                           .height = std::max(image.info.size.height >> level, 1u),
                           .address = image.info.guest_address,
                           .cleared = attachment.is_clear != 0,
                           .proxy = state.width < width});
    }
    return targets;
}
} // namespace

void Rasterizer::NanScanBeforePass(const GraphicsPipeline* pipeline, const RenderState& state) {
    if (!nan_scan->Scanning()) {
        return;
    }
    nan_new_pass = scheduler.WillBeginRendering(state);
    if (!nan_new_pass) {
        return;
    }
    scheduler.EndRendering(); // as BeginRendering would: the pass before is scanned here
    const auto* ps = pipeline->GetStages()[u32(Shader::SwStage::Fragment)];
    nan_scan->BeforePass(true, pipeline->GetStage(Shader::SwStage::Vertex).pgm_hash,
                         ps ? ps->pgm_hash : 0, NanTargets(texture_cache, state, cb_descs));
}

void Rasterizer::NanScanAfterDraw(const GraphicsPipeline* pipeline, const RenderState& state) {
    if (!nan_scan->Scanning()) {
        return;
    }
    const auto* ps = pipeline->GetStages()[u32(Shader::SwStage::Fragment)];
    if (nan_scan->AfterDraw(pipeline->GetStage(Shader::SwStage::Vertex).pgm_hash,
                            ps ? ps->pgm_hash : 0, NanTargets(texture_cache, state, cb_descs),
                            nan_new_pass)) {
        scheduler.EndRendering();
    }
}

void Rasterizer::NanScanDispatch(u64 cs) {
    if (!nan_scan->Scanning()) {
        return;
    }
    NanScan::Targets targets;
    for (const auto& [id, desc] : image_bindings) {
        if (!id || desc->type != VideoCore::TextureCache::BindingType::Storage ||
            !NanScan::FloatFormat(desc->view_info.format) || targets.size() == targets.capacity()) {
            continue;
        }
        const auto& image = texture_cache.GetImage(id);
        const u32 level = desc->view_info.range.base.level;
        targets.push_back({.image = image.GetImage(),
                           .format = desc->view_info.format,
                           .layout = image.backing->state.layout,
                           .level = level,
                           .layer = desc->view_info.range.base.layer,
                           .width = std::max(image.info.size.width >> level, 1u),
                           .height = std::max(image.info.size.height >> level, 1u),
                           .address = image.info.guest_address});
    }
    nan_scan->OnDispatch(cs, targets);
}

void Rasterizer::NoteFrameStart() {
    const u64 frame = BbStats::gpu_frames.fetch_add(1, std::memory_order_relaxed) + 1;
    // BB_BUFFER_STATS=1: how many earlier frames the GPU has not finished when the GPU thread
    // starts a frame — the lag that decides whether guest memory can be read in place.
    static const bool stats = [] {
        const char* value = std::getenv("BB_BUFFER_STATS");
        return value && value[0] == '1';
    }();
    if (!stats) {
        return;
    }
    static std::array<u64, 16> frame_ticks{};
    static std::array<u64, 17> lag_histogram{};
    u32 lag = 0;
    for (u32 back = 1; back < frame_ticks.size() && back < frame; ++back) {
        const u64 tick = frame_ticks[(frame - back) % frame_ticks.size()];
        if (tick && !scheduler.IsFree(tick)) {
            lag = back;
        }
    }
    ++lag_histogram[lag];
    frame_ticks[frame % frame_ticks.size()] = scheduler.CurrentTick();
    if (frame % 600 == 0) {
        std::printf("GPU lag at frame start (frames not finished: count):");
        for (u32 i = 0; i < lag_histogram.size(); ++i) {
            if (lag_histogram[i]) {
                std::printf(" %u:%llu", i, static_cast<unsigned long long>(lag_histogram[i]));
            }
        }
        std::printf("\n");
        lag_histogram = {};
    }
}

} // namespace Vulkan

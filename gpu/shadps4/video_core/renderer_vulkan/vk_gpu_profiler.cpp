// SPDX-License-Identifier: GPL-2.0-or-later

#include <fmt/format.h>

#include "bbport_cpu.h"
#include "bbport_power.h"
#include "bbport_sections.h"
#include "bbport_title.h"
#include "bbport_toggles.h"
#include "video_core/renderer_vulkan/vk_gpu_profiler.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"

namespace Vulkan {
namespace {
constexpr u64 FrameStartKey = 0xF7A3E5ull;
constexpr u32 SectionWindow = 60;
} // namespace

void GpuProfiler::Init(const Instance& instance, Scheduler& scheduler) {
    if (instance_ptr) {
        return;
    }
    const auto config = BbPerf::Config::FromEnv(!title_is_bloodborne());
    if (!config.on) {
        return;
    }
    if (instance.GetPhysicalDevice().getProperties().limits.timestampPeriod <= 0) {
        std::printf("Measuring: off, the GPU has no timestamps\n");
        return;
    }
    instance_ptr = new GpuProfiler(instance, scheduler, config);
}

GpuProfiler::GpuProfiler(const Instance& instance, Scheduler& scheduler_,
                         const BbPerf::Config& config_)
    : device{instance.GetDevice()}, scheduler{scheduler_}, config{config_}, report{config_} {
    const vk::QueryPoolCreateInfo info = {
        .queryType = vk::QueryType::eTimestamp,
        .queryCount = NumSlices * SliceQueries,
    };
    pool = Check<"create timestamp query pool">(device.createQueryPoolUnique(info));
    device.resetQueryPool(*pool, 0, NumSlices * SliceQueries);
    period_ns = instance.GetPhysicalDevice().getProperties().limits.timestampPeriod;
    std::printf("Measuring: on, one frame in %u, a report every %.0f s in %s (make %s for one "
                "frame in full)\n",
                config.sample, config.seconds, config.log.c_str(), config.trigger.c_str());
}

void GpuProfiler::Poll() {
    const u32 frame = BbStats::frame_number.load(std::memory_order_relaxed);
    if (frame != frame_seen) {
        frame_seen = frame;
        BeginFrame();
    }
}

void GpuProfiler::Stamp() {
    auto& now = slices[slice];
    const u32 query = slice * SliceQueries + now.used++;
    scheduler.Record([pool = *pool, query](vk::CommandBuffer cmdbuf) {
        cmdbuf.writeTimestamp2(vk::PipelineStageFlagBits2::eAllCommands, pool, query);
    });
}

void GpuProfiler::WriteTimestamp(u64 key) {
    auto& now = slices[slice];
    current = key;
    if (now.used + 1 >= SliceQueries) {
        return; // the frame's slice is full: the rest of the frame goes to the last label
    }
    // Outside render passes: radv_CmdWriteTimestamp2 crashed inside some. Marks sit where a
    // pass, dispatch or submission ends anyway.
    scheduler.EndRendering();
    if (!now.counts.empty()) {
        now.counts.back() = BbPerf::Take();
    }
    now.keys.push_back(key);
    now.counts.emplace_back();
    Stamp();
}

void GpuProfiler::BeginFrame() {
    const auto time = std::chrono::steady_clock::now();
    if (sampling) {
        // Close the sampled frame: one more timestamp without a label.
        auto& done = slices[slice];
        if (!done.counts.empty()) {
            done.counts.back() = BbPerf::Take();
            scheduler.EndRendering();
            Stamp();
            done.pending = true;
        }
        sampling = false;
        BbPerf::counting.store(false, std::memory_order_relaxed);
        slice = (slice + 1) % NumSlices;
    }
    // Results of earlier sampled frames; the slice about to be written has to be free.
    for (u32 i = 0; i < NumSlices; ++i) {
        const u32 at = (slice + i) % NumSlices;
        if (slices[at].pending) {
            Collect(at);
        }
    }
    if (frame_start != std::chrono::steady_clock::time_point{}) {
        Sections();
        report.Frame(std::chrono::duration<double, std::milli>(time - frame_start).count(), time);
    }
    frame_start = time;
    if (++frames % config.sample != 0 || slices[slice].pending) {
        return;
    }
    auto& next = slices[slice];
    if (next.used) {
        device.resetQueryPool(*pool, slice * SliceQueries, next.used);
    }
    next.used = 0;
    next.keys.clear();
    next.counts.clear();
    BbPerf::Take(); // what was counted before the frame began
    sampling = true;
    BbPerf::counting.store(true, std::memory_order_relaxed);
    if (!report.Known(FrameStartKey)) {
        report.Name(FrameStartKey, "(frame start: before the first pass)");
    }
    WriteTimestamp(FrameStartKey);
}

void GpuProfiler::Collect(u32 which) {
    auto& done = slices[which];
    std::vector<u64> stamps(done.used);
    const auto result = device.getQueryPoolResults(
        *pool, which * SliceQueries, done.used, done.used * sizeof(u64), stamps.data(), sizeof(u64),
        vk::QueryResultFlagBits::e64);
    if (result != vk::Result::eSuccess) {
        return; // not there yet: asked again next frame, and no new sample takes its place
    }
    double worked = 0;
    for (u32 i = 0; i + 1 < done.used && i < done.keys.size(); ++i) {
        const double ms =
            std::max(0.0, double(static_cast<s64>(stamps[i + 1] - stamps[i]))) * period_ns / 1e6;
        report.Segment(done.keys[i], ms, done.counts[i]);
        if (done.keys[i] != BetweenSubmissionsKey) {
            worked += ms;
        }
    }
    // The marks go from one frame's start to the next, so all of them together are the frame's
    // length, not the chip's work.
    BbPower::chip.Note(worked, std::chrono::steady_clock::now().time_since_epoch().count());
    report.SampledFrame();
    done.pending = false;
}

// A full report also times the draw thread's parts of a draw (bbport_sections.h) for a while;
// they are written with the report after that.
void GpuProfiler::Sections() {
    if (section_frames == 0) {
        if (!report.DumpWanted()) {
            section_cycles.clear(); // ready for the next request
            return;
        }
        if (!section_cycles.empty()) {
            return; // timed for this request already
        }
        BbSections::requested.store(true, std::memory_order_relaxed);
        section_cycles.resize(BbSections::Count);
        for (u32 s = 0; s < BbSections::Count; ++s) {
            section_cycles[s] = BbSections::cycles[s].load(std::memory_order_relaxed);
        }
        section_frames = SectionWindow;
        return;
    }
    if (--section_frames != 0) {
        return;
    }
    BbSections::requested.store(false, std::memory_order_relaxed);
    const double per_ms = double(BbCpu::MicrosToCycles(1000));
    for (u32 s = 0; s < BbSections::Count; ++s) {
        const u64 spent =
            BbSections::cycles[s].load(std::memory_order_relaxed) - section_cycles[s];
        if (spent) {
            report.Extra(fmt::format("X\t{:.4f}\t{}", spent / per_ms / SectionWindow,
                                     BbSections::Names[s]));
        }
    }
}

} // namespace Vulkan

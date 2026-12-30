// SPDX-License-Identifier: GPL-2.0-or-later
// bbport: the measuring mode's GPU side (shim/bbport_perf.h has the settings and the log). A
// timestamp is written where each render pass, dispatch group and image transfer starts; the time
// to the next one is charged to its label, with the draws, barriers, loads, stores and copies
// counted in between. Only one frame in BB_PERF_SAMPLE is stamped: a timestamp may wait for the
// work before it (a guess about the driver), so stamping every frame could slow what is measured.

#pragma once

#include <array>
#include <chrono>
#include <string>
#include <vector>

#include "bbport_perf.h"
#include "common/types.h"
#include "video_core/renderer_vulkan/vk_common.h"

namespace Vulkan {

class Instance;
class Scheduler;

class GpuProfiler {
public:
    /// The profiler when the measuring mode is on, else null.
    static GpuProfiler* Get() noexcept {
        return instance_ptr;
    }
    static void Init(const Instance& instance, Scheduler& scheduler);

    /// Notices the start of a new frame (BbStats::frame_number); cheap. Called before each Mark.
    void Poll();

    /// Starts a segment labelled `key`; `describe` names it the first time the key is seen.
    template <typename Describe>
    void Mark(u64 key, Describe&& describe) {
        Poll();
        if (!sampling) {
            current = key;
            return;
        }
        if (!report.Known(key)) {
            report.Name(key, describe());
        }
        WriteTimestamp(key);
    }

    /// As Mark, but a segment of the same key that is open goes on (a run of dispatches: a
    /// timestamp between two would keep them from overlapping).
    template <typename Describe>
    void MarkRun(u64 key, Describe&& describe) {
        Poll();
        if (current != key) {
            Mark(key, std::forward<Describe>(describe));
        }
    }

    /// The label of the open segment, for Resume after a nested segment (transfers).
    [[nodiscard]] u64 Current() const noexcept {
        return current;
    }
    /// From the end of a submission to the next one's first mark: the chip has nothing to do.
    static constexpr u64 BetweenSubmissionsKey = 0x5B317ull;
    /// Continues the segment of `key` (a label seen before) where a nested one ends.
    void Resume(u64 key) {
        if (sampling && report.Known(key)) {
            WriteTimestamp(key);
        } else {
            current = key;
        }
    }

    /// Whether `other` is the scheduler it records into (the presenter has its own).
    [[nodiscard]] bool Records(const Scheduler* other) const noexcept {
        return other == &scheduler;
    }

private:
    GpuProfiler(const Instance& instance, Scheduler& scheduler, const BbPerf::Config& config);
    void BeginFrame();
    void WriteTimestamp(u64 key);
    void Stamp();
    void Collect(u32 which);
    void Sections();

    static constexpr u32 NumSlices = 4;
    static constexpr u32 SliceQueries = 4096;
    static inline GpuProfiler* instance_ptr = nullptr;

    struct Slice {
        std::vector<u64> keys;              ///< label of each timestamp but the last
        std::vector<BbPerf::Counts> counts; ///< of the segment each of them starts
        u32 used = 0;                       ///< timestamps written
        bool pending = false;               ///< closed, results not read yet
    };

    vk::Device device;
    Scheduler& scheduler;
    vk::UniqueQueryPool pool;
    double period_ns = 1.0;
    BbPerf::Config config;
    BbPerf::Report report;
    std::array<Slice, NumSlices> slices;
    u32 slice = 0;
    bool sampling = false;
    u64 current = 0;
    u32 frame_seen = 0;
    u64 frames = 0;
    std::chrono::steady_clock::time_point frame_start{};
    u32 section_frames = 0; ///< frames left to time the draw thread's sections over
    std::vector<u64> section_cycles;
};

/// Labels a stretch of the renderer's own work (upscalers) as segments of their own; where it ends,
/// the segment it interrupted goes on. Nothing without the profiler or on another scheduler.
class GpuStages {
public:
    explicit GpuStages(const Scheduler& scheduler) : profiler{GpuProfiler::Get()} {
        if (profiler && !profiler->Records(&scheduler)) {
            profiler = nullptr;
        }
        resume = profiler ? profiler->Current() : 0;
    }
    ~GpuStages() {
        if (profiler && resume) {
            profiler->Resume(resume);
        }
    }
    GpuStages(const GpuStages&) = delete;
    GpuStages& operator=(const GpuStages&) = delete;

    /// `name` must be a string literal: its address is the key.
    void operator()(const char* name) {
        if (profiler) {
            profiler->Mark(reinterpret_cast<std::uintptr_t>(name) ^ 0x57A6'0000'0000'0000ull,
                           [name] { return std::string{name}; });
        }
    }

private:
    GpuProfiler* profiler;
    u64 resume = 0;
};

} // namespace Vulkan

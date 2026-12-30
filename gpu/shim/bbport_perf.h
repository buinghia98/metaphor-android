// SPDX-License-Identifier: GPL-2.0-or-later
// bbport: the measuring mode (BB_PERF). Time on the GPU per guest render pass and compute dispatch
// group with what was done in it, frame times and CPU time by thread, written every few seconds to
// a log; one frame in full on request (a trigger file). tools/perf_report.py turns the log into a
// ranked table. No Vulkan here: tests/test_bbperf.cpp runs it on the host; the timestamps are in
// video_core/renderer_vulkan/vk_gpu_profiler.cpp.
//
//   BB_PERF=1|0        on / off (default: on, off for Bloodborne; BB_GPU_PROFILE=1 is on as well)
//   BB_PERF_SEC=5      seconds per report
//   BB_PERF_SAMPLE=8   timestamps and counters in one frame of this many (1: every frame)
//   BB_PERF_LOG=path   default: perf.log in BB_GPU_USER_DIR
//   BB_PERF_TRIGGER=path  default: perf.dump next to the log; make the file for a full report
#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>
#include <unordered_map>
#include <vector>

namespace BbPerf {

enum Counter : std::uint32_t {
    Draws,
    Dispatches,
    PipelineBinds,  ///< draws and dispatches whose pipeline differs from the one before
    Passes,         ///< render passes begun
    PassRepeats,    ///< the same pass begun again (cut by something in its middle)
    BreakBarrier,   ///< render passes ended by a barrier
    BreakCopy,      ///< render passes ended by a buffer or image transfer
    Barriers,       ///< pipeline barrier commands
    ImageBarriers,  ///< image transitions in them
    Copies,         ///< buffer and image copy commands
    CopyBytes,
    Uploads,        ///< guest memory to images
    UploadBytes,
    LoadBytes,      ///< attachments read back into tile memory at a pass's start
    StoreBytes,     ///< attachments written out at its end
    NoStoreBytes,   ///< read-only depth/stencil whose store was left out
    DeadDepthBytes, ///< depth stored, then cleared with nothing having read it
    FeedbackPasses, ///< passes that sample their own target
    Compiles,       ///< pipelines compiled while the draw waited or was left out
    SkippedDraws,
    Indices, ///< indices or vertices the draws name, times instances (indirect draws not counted)
    LodSaved, ///< indices left out by BB_MESH_LOD (not in Indices)
    CulledIndices, ///< indices of draws left out by BB_VIEW_CULL (not in Indices)
    ClusterOutside, ///< indices in runs outside the view (before neighbours are joined)
    ClusterLeftOut, ///< indices not drawn by BB_CLUSTER_CULL
    ClusterRanges,  ///< ranges drawn instead of the draws they are cut from
    CounterCount,
};
const char* CounterName(std::uint32_t counter);

using Counts = std::array<std::uint64_t, CounterCount>;

/// Set while the current frame is sampled: Add counts.
inline std::atomic<bool> counting{false};
inline std::array<std::atomic<std::uint64_t>, CounterCount> current{};

inline void Add(Counter counter, std::uint64_t n = 1) {
    if (counting.load(std::memory_order_relaxed)) {
        current[counter].fetch_add(n, std::memory_order_relaxed);
    }
}
/// What was counted since the last call.
Counts Take();

/// Depth targets: whether what a pass stored was needed. `image` any stable id.
void DepthPass(std::uint64_t image, bool cleared, std::uint64_t bytes);
/// Something other than that depth target's own writes reads the image.
void DepthRead(std::uint64_t image);

struct Config {
    bool on = false;
    double seconds = 5;
    std::uint32_t sample = 8;
    std::string log, trigger;
    using GetEnv = const char* (*)(const char*);
    static Config FromEnv(bool default_on, GetEnv get_env = nullptr);
};

/// Collects segments and frames and writes the reports. Used from one thread.
class Report {
public:
    using Clock = std::chrono::steady_clock;
    explicit Report(const Config& config_) : config{config_} {}

    /// Names a segment's key once.
    bool Known(std::uint64_t key) const {
        return labels.contains(key);
    }
    void Name(std::uint64_t key, std::string label) {
        labels.emplace(key, std::move(label));
    }
    /// One segment of a sampled frame, in the frame's order.
    void Segment(std::uint64_t key, double ms, const Counts& counts);
    /// The sampled frame whose segments were just given is complete.
    void SampledFrame();
    /// Every frame: its time; returns whether a report was written.
    bool Frame(double frame_ms, Clock::time_point now = Clock::now());
    /// A line of the next report ("X" section times and the like).
    void Extra(std::string line) {
        extras.push_back(std::move(line));
    }
    /// The trigger file was there: the next sampled frame is written in full.
    bool DumpWanted() const {
        return dump_wanted;
    }

private:
    struct Total {
        double ms = 0;
        std::uint64_t segments = 0;
        Counts counts{};
    };
    struct Item {
        std::uint64_t key;
        double ms;
        Counts counts;
    };
    void Write(double seconds);

    Config config;
    std::unordered_map<std::uint64_t, std::string> labels;
    std::unordered_map<std::uint64_t, Total> totals;
    std::vector<Item> frame_items, dump_items;
    std::vector<double> frame_ms;
    std::vector<std::string> extras;
    std::unordered_map<std::string, std::pair<std::uint64_t, std::uint64_t>> threads;
    std::uint64_t sampled = 0;
    bool dump_wanted = false, dump_ready = false, header = false;
    Clock::time_point window{}, trigger_checked{};
    Clock::time_point start = Clock::now();
};

} // namespace BbPerf

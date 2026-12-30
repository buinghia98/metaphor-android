// SPDX-License-Identifier: GPL-2.0-or-later
// bbport: a timeline of the frame's way to the GPU (guest submissions and waits, decoding, Vulkan
// submissions, GPU completion, flips), to see where the GPU waits for work and on whom. Touch
// <user>/timeline.go while the game runs: BB_TIMELINE_SECONDS (5) later <user>/timeline.txt holds
// "ns event arg arg2" per line (tools/mt/timeline_report.py reads it). BB_TIMELINE=<file> instead
// records once, from BB_TIMELINE_START seconds (30) on. Off, a note costs one atomic load.
#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <thread>

namespace BbTimeline {

/// New events go at the end: the report knows them by number.
enum Event : std::uint32_t {
    GuestSubmit,       ///< arg: queue (0 graphics), arg2: submission number
    GuestSubmitDone,   ///< arg: frame
    GuestWaitBegin,    ///< the guest waits for the previous frame
    GuestWaitEnd,
    DecodeBegin,       ///< arg: queue, arg2: decoded submissions so far
    DecodeEnd,
    PipeTask,          ///< arg: 0 signals flush, 1 frame retired, 2 idle signal, 3 end of frame
    VulkanSubmit,      ///< arg: tick, arg2: 1 on the recording thread
    GpuDone,           ///< arg: tick the GPU has reached
    FrameRetired,      ///< arg: frame
    DecoderIdleBegin,  ///< the GPU command thread has nothing to decode
    DecoderIdleEnd,
    LockWaitBegin,     ///< a guest thread waits for the submission lock (GPU "idle")
    LockWaitEnd,
    FlipRequest,       ///< arg: buffer
    FlipDone,          ///< arg: buffer; the present thread took it
    LabelWaitBegin,    ///< the command stream waits for memory; arg: 1 a flip label
    LabelWaitEnd,
    PresentWaitBegin,  ///< the flipping thread waits for the GPU to finish the frame before
    PresentWaitEnd,
    RecorderSleepBegin, ///< the draw recording thread ran out of packets
    RecorderSleepEnd,
    DrainBegin,        ///< the command thread waits for the recording thread; arg: reason
    DrainEnd,
    FlushReason,       ///< arg: tick, arg2: library offset of Rasterizer::Flush's caller
};

struct Entry {
    std::uint64_t ns;
    std::uint32_t event;
    std::uint32_t arg;
    std::uint64_t arg2;
};

inline constexpr std::uint64_t Capacity = 400000;

struct State {
    std::atomic<bool> active{false};
    std::atomic<std::uint64_t> next{0};
    std::unique_ptr<Entry[]> entries; ///< made at the first Arm, kept
};

inline State& Get() {
    static State state;
    return state;
}

inline bool Active() {
    return Get().active.load(std::memory_order_acquire);
}

inline void Arm() {
    auto& s = Get();
    if (!s.entries) {
        s.entries = std::make_unique<Entry[]>(Capacity);
    }
    s.next.store(0);
    s.active.store(true, std::memory_order_release);
}

/// Stops recording and writes what was recorded; the number of events, 0 when the file failed.
inline std::uint64_t Dump(const char* path) {
    auto& s = Get();
    s.active.store(false, std::memory_order_release);
    // A note already past the check finishes first.
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    const std::uint64_t count = std::min<std::uint64_t>(s.next.load(), Capacity);
    FILE* f = std::fopen(path, "w");
    if (!f) {
        return 0;
    }
    for (std::uint64_t i = 0; i < count; ++i) {
        const auto& e = s.entries[i];
        std::fprintf(f, "%llu %u %u %llu\n", (unsigned long long)e.ns, e.event, e.arg,
                     (unsigned long long)e.arg2);
    }
    std::fclose(f);
    return count;
}

inline void Note(Event event, std::uint64_t arg = 0, std::uint64_t arg2 = 0) {
    auto& s = Get();
    if (!s.active.load(std::memory_order_acquire)) {
        return;
    }
    const std::uint64_t index = s.next.fetch_add(1, std::memory_order_relaxed);
    if (index < Capacity) {
        const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
        s.entries[index] = {std::uint64_t(now), std::uint32_t(event), std::uint32_t(arg), arg2};
    }
}

/// Begin now, end when the scope is left.
struct Span {
    Event end;
    Span(Event begin, Event end_, std::uint64_t arg = 0) : end{end_} {
        Note(begin, arg);
    }
    ~Span() {
        Note(end);
    }
};

} // namespace BbTimeline

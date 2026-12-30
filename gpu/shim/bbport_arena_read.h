// SPDX-License-Identifier: GPL-2.0-or-later
// PORT-PAD3: how data the GPU wrote gets back into the game's memory when the game writes beside it (the buffer cache's
// ReadMemory and DownloadMemory). A driver with one queue only (Turnip) has no readback queue: the copy then went to the
// end of all recorded work and the command thread waited for the whole of it (Scheduler::Finish, 20 to 30 ms in Grand
// Trad), while the writer, the game's heap allocator, stood in its fault. An arena in memory the processor sees can be
// read as soon as the submission that wrote the bytes is done.
//   BB_ARENA_READ (at the start), arena_read in graphics.state (live):
//     0  as before (default)
//     1  read directly; the command thread waits for the writing submission
//     2  read directly; the writing thread waits for it first, as before, and the command thread goes on meanwhile
// (tests/test_arena_read.cpp; docs/mt/memory.md)
#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib>

namespace BbArenaRead {

inline int FromEnv() {
    const char* env = std::getenv("BB_ARENA_READ");
    return env && (env[0] == '1' || env[0] == '2') && env[1] == 0 ? env[0] - '0' : 0;
}
inline std::atomic<int> mode{FromEnv()};
inline bool On() {
    return mode.load(std::memory_order_relaxed) != 0;
}
inline bool WriterWaits() {
    return mode.load(std::memory_order_relaxed) != 1;
}

/// The memory may be slow to read (not cached): the window around the page comes along only up to so many bytes.
inline constexpr std::uint64_t WindowBytes = 64 * 1024;

/// The submission to wait for. `written`: the tick noted when the write was bound; `current`: the tick being recorded.
/// One more than noted, as a submission between the binding and the command would have moved the command into the next
/// one; never past the current one, which a wait submits, but nothing would ever signal the one after it.
inline std::uint64_t TickToWait(std::uint64_t written, std::uint64_t current) {
    return std::min(written + 1, current);
}

/// Submissions that still get a barrier towards the processor at their end: the one that is recorded and the next.
inline std::atomic<int> host_barriers{0};
inline std::atomic<const void*> arena_scheduler{nullptr}; ///< the arenas' (there are others: the presenter's)
/// The first tick whose writes got their barrier; 0: none. Older ones, from before a live change, take the old way.
inline std::atomic<std::uint64_t> covered_from{0};
inline void NoteGpuWrite(std::uint64_t tick) {
    if (!On()) {
        if (covered_from.load(std::memory_order_relaxed) != 0) {
            covered_from.store(0, std::memory_order_relaxed);
        }
        return;
    }
    if (covered_from.load(std::memory_order_relaxed) == 0) {
        covered_from.store(tick + 1, std::memory_order_relaxed); // this submission had writes before the change
    }
    host_barriers.store(2, std::memory_order_relaxed);
}
inline bool Covered(std::uint64_t written) {
    const auto from = covered_from.load(std::memory_order_relaxed);
    return On() && from != 0 && written >= from;
}
/// At the end of a submission of `scheduler`: whether it gets one.
inline bool TakeHostBarrier(const void* scheduler) {
    if (scheduler != arena_scheduler.load(std::memory_order_relaxed)) {
        return false;
    }
    int left = host_barriers.load(std::memory_order_relaxed);
    while (left > 0) {
        if (host_barriers.compare_exchange_weak(left, left - 1, std::memory_order_relaxed)) {
            return true;
        }
    }
    return false;
}

/// Told once a minute ("Growth readbacks"), whichever way is on.
struct Times {
    std::atomic<std::uint64_t> count{0}, bytes{0}, ns{0}, longest{0}, over10{0};
    void Note(std::uint64_t size, std::uint64_t took) {
        count.fetch_add(1, std::memory_order_relaxed);
        bytes.fetch_add(size, std::memory_order_relaxed);
        ns.fetch_add(took, std::memory_order_relaxed);
        over10.fetch_add(took > 10'000'000, std::memory_order_relaxed);
        auto max = longest.load(std::memory_order_relaxed);
        while (took > max && !longest.compare_exchange_weak(max, took, std::memory_order_relaxed)) {
        }
    }
};
inline Times direct;   ///< the command thread, reading an arena directly (its wait included)
inline Times finished; ///< the command thread, by a copy at the end of all work
inline Times writers;  ///< the game's threads, from the fault to the data being there (bytes: none)

} // namespace BbArenaRead

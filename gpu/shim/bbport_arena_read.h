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

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <vector>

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

/// The first tick whose writes got their barrier; 0: none. Older ones, from before a live change, take the old way.
inline std::atomic<std::uint64_t> covered_from{0};
inline std::atomic<const void*> arena_scheduler{nullptr}; ///< the arenas' (there are others: the presenter's)
/// Something was written since the last submission of it that got a barrier.
inline std::atomic<bool> written{false};

/// A write is noted with a tick. Whether it is to be noted by its exact pages too.
inline bool NoteGpuWrite(std::uint64_t tick) {
    if (!On()) {
        if (covered_from.load(std::memory_order_relaxed) != 0) {
            covered_from.store(0, std::memory_order_relaxed);
        }
        return false;
    }
    if (covered_from.load(std::memory_order_relaxed) == 0) {
        covered_from.store(tick + 1, std::memory_order_relaxed); // this submission had writes before the change
    }
    written.store(true, std::memory_order_release);
    return true;
}
/// Whether a write noted with this tick has its barrier (0: not known, no).
inline bool Covered(std::uint64_t tick) {
    const auto from = covered_from.load(std::memory_order_relaxed);
    return On() && from != 0 && tick >= from;
}

/// The bindings the GPU writes whose command is not known to be recorded yet. A tick is noted when a buffer is bound, but
/// any number of submissions may go out before the draw or dispatch itself is recorded (a full stream buffer, a texture
/// brought home). So each is noted once more, with the tick of then, when the packet is done; until then every submission
/// may be the one with the command in it, and gets the barrier.
class OpenWrites {
public:
    void Add(std::uint64_t address, std::uint64_t size, std::uint64_t tick) {
        const std::scoped_lock lk{mutex};
        list.push_back({address, size, tick});
        any.store(true, std::memory_order_release);
    }
    /// `note(address, size, tick)` for those noted with an older tick than `current`. `done`: the packet is recorded, they
    /// are forgotten; else (a readback, perhaps in the middle of a packet) they stay.
    template <typename F>
    void Settle(std::uint64_t current, bool done, F&& note) {
        if (!any.load(std::memory_order_acquire)) {
            return;
        }
        const std::scoped_lock lk{mutex};
        for (auto& w : list) {
            if (w.tick != current) {
                w.tick = current;
                note(w.address, w.size, current);
            }
        }
        if (done) {
            list.clear();
            any.store(false, std::memory_order_release);
        }
    }
    [[nodiscard]] bool Any() const {
        return any.load(std::memory_order_acquire);
    }

private:
    struct Write {
        std::uint64_t address, size, tick;
    };
    std::mutex mutex;
    std::vector<Write> list;
    std::atomic<bool> any{false};
};
inline OpenWrites open;

/// At the end of a submission of `scheduler`: whether it gets a barrier towards the processor.
inline bool TakeHostBarrier(const void* scheduler) {
    if (scheduler != arena_scheduler.load(std::memory_order_relaxed)) {
        return false;
    }
    const bool noted = written.exchange(false, std::memory_order_acq_rel);
    return open.Any() || noted;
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
inline std::atomic<std::uint64_t> direct_submits{0}; ///< of the direct ones: the write was not submitted yet
inline Times direct;   ///< the command thread, reading an arena directly (its wait included)
inline Times finished; ///< the command thread, by a copy at the end of all work
inline Times writers;  ///< the game's threads, from the fault to the data being there (bytes: none)

} // namespace BbArenaRead

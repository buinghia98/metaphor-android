// SPDX-License-Identifier: GPL-2.0-or-later
// bbport: see bb_framegen_scene.h.
#ifdef __ANDROID__
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include "bb_framegen_pace.h"
#include "bb_framegen_scene.h"

// The runtime's (bb-probe, src/runtime_file.c) observer of the game's file reads. Weak: a host without
// it (a test program) has no movie detection.
extern "C" __attribute__((weak)) void (*runtime_read_observer)(const void* data, std::size_t size);

namespace BbFramegen {
namespace {

std::atomic<int> flip_rate{0};
std::atomic<std::int64_t> movie_seen_ms{0};

std::int64_t NowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

void Observe(const void* data, std::size_t size) {
    // A block of a movie that is already known to play needs no look for a while.
    const std::int64_t now = NowMs();
    if (now - movie_seen_ms.load(std::memory_order_relaxed) < 250) {
        return;
    }
    if (HasMovieVideo(data, size)) {
        movie_seen_ms.store(now, std::memory_order_relaxed);
    }
}

} // namespace

void NoteFlipRate(int rate) {
    flip_rate.store(rate, std::memory_order_relaxed);
}

int FlipRate() {
    return flip_rate.load(std::memory_order_relaxed);
}

void WatchMovies(bool on) {
    if (&runtime_read_observer) {
        __atomic_store_n(&runtime_read_observer, on ? &Observe : nullptr, __ATOMIC_RELEASE);
    }
}

bool MoviePlaying() {
    const std::int64_t seen = movie_seen_ms.load(std::memory_order_relaxed);
    return seen != 0 && NowMs() - seen < static_cast<std::int64_t>(MovieHoldMs);
}

} // namespace BbFramegen
#endif // __ANDROID__

// SPDX-License-Identifier: GPL-2.0-or-later
// bbport: levers of the processor's work, by hand in graphics.state while the game runs (docs/mt/cpu-power.md). Each is off
// until it is measured. Set by bbport_live.cpp. (tests/test_power.cpp)
#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>

namespace BbPower {

/// cpu_hint: the performance hint session (bbport_adpf.cpp).
enum class Hint : int { Now, Honest, Off };
inline std::atomic<Hint> hint{Hint::Now};
/// submit_reuse: a submission's copies in memory that is used again (bbport_blocks.h).
inline std::atomic<bool> submit_reuse{false};
/// draw_prep: the speculative draw preparation; false: its threads get nothing.
inline std::atomic<bool> draw_prep{true};
/// wake_batch_us: how long the drawing and recording threads leave new work lying before they sleep for real; 0: they are
/// woken at once.
inline std::atomic<int> wake_batch_us{0};

/// What the chip worked on a frame, without the time it had nothing to do (vk_gpu_profiler.cpp, one frame in some).
class ChipTime {
public:
    void Note(double ms, std::int64_t now_ns) {
        if (!(ms > 0.0) || ms > 1000.0) return;
        const std::int64_t ns = std::int64_t(ms * 1e6), before = smooth.load(std::memory_order_relaxed);
        const bool old = now_ns - at.load(std::memory_order_relaxed) > Stale;
        smooth.store(before == 0 || old ? ns : before + (ns - before) / 4, std::memory_order_relaxed);
        at.store(now_ns, std::memory_order_relaxed);
    }
    /// 0: not known (the profiler is off, or nothing was drawn for a while).
    [[nodiscard]] std::int64_t Ns(std::int64_t now_ns) const {
        return now_ns - at.load(std::memory_order_relaxed) > Stale ? 0 : smooth.load(std::memory_order_relaxed);
    }

private:
    static constexpr std::int64_t Stale = 3'000'000'000;
    std::atomic<std::int64_t> smooth{0}, at{-2 * Stale};
};
inline ChipTime chip;

/// The time a frame has: the limit's, or the chip's when that is longer, as no processor clock makes the frame shorter
/// then. A twentieth is left for the way to the chip. When the processor is what takes long the chip's time is short, so
/// the hint still asks for more.
inline std::int64_t HonestTarget(std::int64_t limit_ns, std::int64_t chip_ns) {
    return std::max(limit_ns, chip_ns - chip_ns / 20);
}
/// Whether a new target is worth telling the system (a call to another process): 4 % away.
inline bool WorthTelling(std::int64_t told_ns, std::int64_t now_ns) {
    const std::int64_t away = now_ns > told_ns ? now_ns - told_ns : told_ns - now_ns;
    return away * 25 > told_ns;
}

} // namespace BbPower

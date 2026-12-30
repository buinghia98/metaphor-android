// SPDX-License-Identifier: GPL-3.0-or-later
// bbport: pipelines made ahead of their use. No Vulkan here: the order of compiles, the list kept
// for the next start and the counters are tested on the host (tests/test_pipeline_ahead.cpp).

#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <span>
#include <string>
#include <unordered_set>
#include <vector>

namespace Vulkan {

/// Who is waiting for a compile: nobody (the warm-up in the background), a draw that was left out,
/// or the GPU thread itself.
enum class CompileLevel : std::uint8_t { Background = 0, Soon = 1, Draw = 2 };
using CompileLevelRef = std::atomic<std::uint8_t>;

/// A level only goes up: the GPU thread may start to wait for a job any time.
inline void RaiseLevel(CompileLevelRef& level, CompileLevel to) {
    std::uint8_t seen = level.load();
    while (seen < std::uint8_t(to) && !level.compare_exchange_weak(seen, std::uint8_t(to))) {
    }
}

/// One compile at a time (Turnip loses the device otherwise). Not a plain mutex: with the warm-up
/// compiling in the background, the GPU thread must get the next turn, not whoever the OS picks.
class CompileGate {
public:
    void lock(const CompileLevelRef& level) {
        std::unique_lock lk{mutex};
        waiting.push_back(&level);
        cv.wait(lk, [&] {
            if (held) {
                return false;
            }
            for (const CompileLevelRef* other : waiting) {
                if (other->load() > level.load()) {
                    return false;
                }
            }
            return true;
        });
        std::erase(waiting, &level);
        held = true;
    }
    bool try_lock() {
        std::scoped_lock lk{mutex};
        if (held || !waiting.empty()) {
            return false;
        }
        held = true;
        return true;
    }
    void unlock() {
        {
            std::scoped_lock lk{mutex};
            held = false;
        }
        cv.notify_all();
    }
    /// A waiter's level was raised.
    void Poke() {
        { std::scoped_lock lk{mutex}; }
        cv.notify_all();
    }
    std::size_t Waiting() {
        std::scoped_lock lk{mutex};
        return waiting.size();
    }

private:
    std::mutex mutex;
    std::condition_variable cv;
    std::vector<const CompileLevelRef*> waiting;
    bool held = false;
};

/// The pipelines drawn with, for the next start's warm-up: this session's in the order of their
/// first draw (the menus' come first), then the last session's that were not drawn with yet.
inline std::vector<std::uint64_t> RecentList(std::span<const std::uint64_t> used,
                                             std::span<const std::uint64_t> previous,
                                             std::size_t max) {
    std::vector<std::uint64_t> out;
    std::unordered_set<std::uint64_t> seen;
    for (const auto list : {used, previous}) {
        for (const std::uint64_t hash : list) {
            if (out.size() >= max) {
                return out;
            }
            if (seen.insert(hash).second) {
                out.push_back(hash);
            }
        }
    }
    return out;
}

/// Counted from the start of the game; printed as one line so that two runs can be compared.
struct PipelineStats {
    std::atomic<std::uint64_t> ahead_planned{0}; ///< stored pipelines to build at this start
    std::atomic<std::uint64_t> ahead_made{0};
    std::atomic<std::uint64_t> ahead_used{0};    ///< of those, drawn with so far
    std::atomic<std::uint64_t> play_waited{0};   ///< new in play, built while the GPU thread stood
    std::atomic<std::uint64_t> play_background{0}; ///< new in play, built off the GPU thread
    std::atomic<std::uint64_t> late{0};          ///< a draw came before its warm-up build ended
    std::atomic<std::uint64_t> left_out{0};      ///< draws without their pipeline
    std::atomic<std::uint64_t> translated{0};    ///< shaders translated in play
    std::atomic<std::uint64_t> translate_ns{0};
    std::atomic<std::uint64_t> translate_max_ns{0};
    std::atomic<std::uint64_t> wait_ns{0};       ///< the GPU thread standing for a pipeline
    std::atomic<std::uint64_t> wait_max_ns{0};
    std::atomic<std::uint64_t> wait_max_recent_ns{0}; ///< since the last line

    static void Max(std::atomic<std::uint64_t>& max, std::uint64_t value) {
        std::uint64_t seen = max.load();
        while (seen < value && !max.compare_exchange_weak(seen, value)) {
        }
    }
    void NoteWait(std::chrono::nanoseconds took) {
        const auto ns = std::uint64_t(took.count());
        wait_ns += ns;
        Max(wait_max_ns, ns);
        Max(wait_max_recent_ns, ns);
    }
    void NoteTranslated(std::chrono::nanoseconds took) {
        const auto ns = std::uint64_t(took.count());
        ++translated;
        translate_ns += ns;
        Max(translate_max_ns, ns);
    }
    /// Changes when there is something new to print.
    std::uint64_t Activity() const {
        return ahead_made + ahead_used + play_waited + play_background + late + left_out +
               translated;
    }
    std::string Line() {
        const auto ms = [](std::uint64_t ns) { return double(ns) / 1e6; };
        const auto n = [](const std::atomic<std::uint64_t>& v) {
            return static_cast<unsigned long long>(v.load());
        };
        char line[512];
        std::snprintf(
            line, sizeof(line),
            "GPU: pipelines: ahead %llu of %llu (%llu drawn with); in play %llu waited for, %llu in "
            "the background, %llu before their warm-up, %llu draws left out; longest wait %.1f ms "
            "(%.1f since the last line), %.0f ms in all; %llu shaders translated in %.0f ms "
            "(longest %.1f)",
            n(ahead_made), n(ahead_planned), n(ahead_used), n(play_waited), n(play_background),
            n(late), n(left_out), ms(wait_max_ns), ms(wait_max_recent_ns.exchange(0)), ms(wait_ns),
            n(translated), ms(translate_ns), ms(translate_max_ns));
        return line;
    }
};

} // namespace Vulkan

// SPDX-License-Identifier: GPL-2.0-or-later
// bbport: when frame generation (vk_lsfg.h) makes frames, how many and how far apart, what counts as a
// movie, and the guard that lowers the flow scale. Plain logic with no Vulkan or Android in it, so that
// it is tested on the build machine (tests/mt_framegen).
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>

namespace BbFramegen {

/// The real frames a second the game aims at: its flip rate (sceVideoOutSetFlipRate: 0 60, 1 30, 2 20)
/// and the port's frame limit (0: none).
inline double TargetFps(int flip_rate, unsigned frame_limit) {
    const double game = 60.0 / (std::clamp(flip_rate, 0, 2) + 1);
    return frame_limit ? (flip_rate > 0 ? std::min<double>(game, frame_limit) : frame_limit) : game;
}

/// Frames to generate between two real ones: at most multiplier - 1, and no more than the screen can
/// show. The count in use (`current`) is kept up to 1.3 times the screen's rate, a higher one is taken
/// only up to 1.2 times (a frame rate at the edge does not flip it). A little over the screen's rate is
/// allowed: the FIFO then holds the game to screen / (count + 1), which is even.
inline std::uint32_t GeneratedCount(std::uint32_t multiplier, double fps, double screen_hz,
                                    std::uint32_t current) {
    std::uint32_t count = multiplier >= 2 ? multiplier - 1 : 0;
    while (count > 0 && fps * (count + 1) > screen_hz * (count <= current ? 1.3 : 1.2)) {
        --count;
    }
    return count;
}

struct Decision {
    bool feed{};            ///< hand the frame to the framegen (false: present it as without generation)
    std::uint32_t count{};  ///< frames to generate before it (0 with feed: only its history advances)
    double spacing_ms{};    ///< between two hand-overs to the display
    double interval_ms{};   ///< since the real frame before, 0 when that says nothing (a gap, a restart)
};

/// Follows the real frames. A gap (loading, a standstill, a stutter) is not interpolated across; a
/// movie, a gap of a second or a rate that leaves no room for a generated frame stops the framegen, and
/// its history fills again before it generates.
class Pacer {
public:
    static constexpr std::uint32_t Warmup = 4;  ///< frames that only fill the history after a stop
    static constexpr std::uint32_t Settle = 3;  ///< regular frames wanted after a gap
    static constexpr double GapMs = 100.0;      ///< at least this long, and 2.5 periods: a gap
    static constexpr double LongGapMs = 1000.0; ///< the history is worthless

    /// The history is stale (the frame was not handed to the framegen).
    void Stop() {
        warm = Warmup;
    }

    Decision Next(double now_ms, double target_fps, std::uint32_t multiplier, double screen_hz,
                  bool movie) {
        const double interval = seen ? now_ms - last_ms : 0.0;
        last_ms = now_ms;
        seen = true;
        Decision out;
        const bool gap = interval > std::max(GapMs, 2.5 * PeriodMs());
        if (interval > LongGapMs) {
            Stop();
        }
        if (gap) {
            settle = Settle;
        } else if (interval > 0.0) {
            recent[next++ % recent.size()] = interval;
            filled = std::min(filled + 1, recent.size());
            out.interval_ms = interval;
        }
        const double fps = target_fps > 0.0 ? target_fps : 1000.0 / PeriodMs();
        chosen = GeneratedCount(multiplier, fps, screen_hz, chosen);
        if (movie || chosen == 0) {
            Stop();
            out.interval_ms = 0.0;
            return out;
        }
        out.feed = true;
        out.spacing_ms = std::clamp(PeriodMs() / (chosen + 1), 2.0, 60.0);
        if (warm > 0) {
            --warm;
            out.interval_ms = 0.0;
        } else if (gap) {
            out.interval_ms = 0.0;
        } else if (settle > 0) {
            --settle;
        } else {
            out.count = chosen;
        }
        return out;
    }

    /// The median of the last real intervals (gaps left out): follows a change of 30 to 60 in 5 frames.
    double PeriodMs() const {
        if (filled == 0) {
            return 1000.0 / 30.0;
        }
        auto sorted = recent;
        std::sort(sorted.begin(), sorted.begin() + filled);
        return sorted[filled / 2];
    }

private:
    std::array<double, 8> recent{};
    std::size_t next{}, filled{};
    std::uint32_t warm{Warmup}, settle{}, chosen{};
    double last_ms{};
    bool seen{};
};

/// When to hand the first frame of a cycle over: one spacing after the last hand-over, so that the
/// distances stay even when a frame arrives early, and never more than one spacing from now.
inline double FirstHandMs(double now_ms, double last_hand_ms, double spacing_ms) {
    return std::clamp(last_hand_ms + spacing_ms, now_ms, now_ms + spacing_ms);
}

/// PORT-PAD3 Native FG: the same from the moment the last frame was due, not from when the sleep ended: a thread always
/// wakes a little late, and measured from there every cycle was longer than the game's period (29.94 of 30). A frame that
/// waits longer than RestMs goes a fiftieth of the rest earlier, so that the delay of one late frame is worn off in a few
/// seconds and does not stay. Never before now, never more than one spacing from now; after a gap, now.
inline double NextDueMs(double now_ms, double last_due_ms, double spacing_ms) {
    constexpr double RestMs = 2.0;
    const double due = FirstHandMs(now_ms, last_due_ms, spacing_ms);
    return due - std::max(0.0, due - now_ms - RestMs) / 50.0;
}

/// PORT-PAD3 Native FG: whether a real frame keeps its place in the cycle. One that got no generated frame before it is
/// shown a spacing late, so that a single refusal does not break the rhythm; when nothing is generated for long (menus,
/// no scene) that is only delay: after `Most` refusals in a row frames go out at once, until `Back` in a row were made.
class Rhythm {
public:
    static constexpr int Most = 10, Back = 3;
    /// One real frame of a cycle; `made`: a frame was generated for it. True: keep the cycle's times.
    bool Next(bool made) {
        run = made == last ? run + 1 : 1;
        last = made;
        if (run >= (made ? Back : Most)) {
            keeping = made;
        }
        return keeping;
    }
    /// The pacer stopped the generation (a movie): there is nothing to wait for.
    bool Stop() {
        run = 0;
        return last = keeping = false;
    }
    void Reset() {
        *this = Rhythm{};
    }

private:
    int run{};
    bool last{true}, keeping{true};
};

/// PORT-PAD3 Native FG: after a late frame every picture waits one refresh longer before the screen, and as many come as are
/// shown, so it stays: 26 ms from finished to shown became 43 and 59. One generated picture left out ends that.
class Drain {
public:
    static constexpr int Steady = 20, Rest = 40, RestMost = 1280, Calm = 600;
    /// Before each cycle: the pictures the app still has, and how many are none too many (0: never leave one out,
    /// below: one now).
    bool Skip(unsigned standing, int most) {
        if (most < 0) {
            return std::exchange(by_hand, most) != most;
        }
        by_hand = 0;
        calm = most > 0 && int(standing) <= most ? calm + 1 : 0;
        if (calm == Calm) { // what made the tries useless is over
            pause = Rest;
            rest = std::min(rest, 1);
            before = 99;
        }
        if (rest > 0) {
            if (--rest == 0 && int(least) >= before) {
                pause = std::min(pause * 2, RestMost); // it was no use
                rest = pause;
                before = 99;
            }
            least = rest == Rest / 2 ? standing : std::min(least, standing);
            return false;
        }
        run = most > 0 && int(standing) > most ? run + 1 : 0;
        if (run < Steady) {
            return false;
        }
        before = int(standing);
        run = 0;
        rest = Rest;
        least = standing;
        return true;
    }

private:
    int run{}, rest{}, pause{Rest}, before{99}, by_hand{}, calm{};
    unsigned least{};
};

/// While frames are generated and the real ones stay below their goal for SlowSeconds, the flow scale
/// goes down a step (the framegen's GPU time falls with it). A step that brings no more real frames is the
/// last one: the game itself is what is slow, and every step stops the picture while the framegen starts
/// again. It never goes back up by itself: a change of the settings starts over.
class Guard {
public:
    static constexpr int SlowSeconds = 5;
    static constexpr int RestSeconds = 10; ///< after a step, before the next one
    static constexpr double Gain = 1.04; ///< what a step has to bring for another one
    static constexpr std::array<float, 7> Steps{0.75f, 0.65f, 0.5f, 0.4f, 0.35f, 0.3f, 0.25f};

    struct Result {
        float flow{};      ///< the new flow scale, 0: no change
        bool at_floor{};   ///< still slow, and lowering further is no use or not possible (said once)
        double fps{};      ///< the real frames a second of the last second
    };

    void Reset() {
        *this = Guard{};
    }
    /// A gap, a movie or a stop: the seconds counted so far do not add up.
    void Interrupt() {
        sum_ms = 0.0;
        frames = slow = 0;
    }
    /// One regular real frame made with generation on.
    Result Frame(double interval_ms, double goal_fps, float flow) {
        Result result;
        sum_ms += interval_ms;
        ++frames;
        if (sum_ms < 1000.0) {
            return result;
        }
        result.fps = frames * 1000.0 / sum_ms;
        sum_ms = 0.0;
        frames = 0;
        if (rest > 0) {
            --rest;
            return result;
        }
        slow_fps = slow == 0 ? result.fps : slow_fps + result.fps;
        slow = result.fps < 0.93 * goal_fps ? slow + 1 : 0;
        if (slow < SlowSeconds) {
            return result;
        }
        slow = 0;
        const double mean = slow_fps / SlowSeconds;
        no_use = no_use || (before > 0.0 && mean < before * Gain);
        before = mean;
        for (const float step : Steps) {
            if (!no_use && step < flow - 0.001f) {
                result.flow = step;
                rest = RestSeconds;
                return result;
            }
        }
        result.at_floor = !floor_said;
        floor_said = true;
        return result;
    }

private:
    double sum_ms{};
    int frames{}, slow{}, rest{};
    double slow_fps{}; ///< sum over the slow seconds in a row
    double before{};   ///< mean real frames a second before the last step
    bool no_use{}, floor_said{};
};

/// Whether a block the game read holds CRI movie (USM) video: a chunk "@SFV", its big-endian size,
/// data offset 0x18, and, when it lies in the block, another chunk right after it. (Metaphor plays its
/// movies itself from inside its CPK archives, without sceAvPlayer.)
inline bool HasMovieVideo(const void* data, std::size_t size) {
    const auto* bytes = static_cast<const unsigned char*>(data);
    const auto* end = bytes + size;
    for (const unsigned char* at = bytes; end - at >= 32; ++at) {
        at = static_cast<const unsigned char*>(std::memchr(at, '@', end - at - 31));
        if (!at) {
            return false;
        }
        if (std::memcmp(at, "@SFV", 4) != 0) {
            continue;
        }
        const std::size_t length = (std::size_t{at[4]} << 24) | (at[5] << 16) | (at[6] << 8) | at[7];
        if (length < 0x18 || length > (16u << 20) || at[9] != 0x18) {
            continue;
        }
        if (length + 12 <= static_cast<std::size_t>(end - at)) {
            const unsigned char* follower = at + 8 + length;
            if (std::memcmp(follower, "@SF", 3) != 0 && std::memcmp(follower, "@SBT", 4) != 0 &&
                std::memcmp(follower, "@CUE", 4) != 0 && std::memcmp(follower, "@ALP", 4) != 0 &&
                std::memcmp(follower, "CRID", 4) != 0) {
                continue;
            }
        }
        return true;
    }
    return false;
}

/// A movie counts as playing this long after its last video block was read (the game reads ahead in
/// blocks; a guess).
constexpr double MovieHoldMs = 2000.0;

} // namespace BbFramegen

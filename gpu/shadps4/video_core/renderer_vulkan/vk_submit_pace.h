// SPDX-License-Identifier: GPL-2.0-or-later
// bbport BB_SUBMIT_EVERY: when to hand the recorded work to the chip in the middle of a frame
// (tests/test_submit_pace.cpp). A frame went out in two submissions, so the chip started on it only when
// nearly all of it was recorded and ran dry meanwhile. Asked only where no render pass is torn: before a
// dispatch, and where a draw's targets differ from the draw before (a new pass begins there anyway).
#pragma once

#include <atomic>
#include <cstdint>
#include <cstdlib>

namespace SubmitPace {

/// Switched while the game runs (bbport_live.h): -1 as started, 0 off, 1 on.
inline std::atomic<int> live_on{-1};

/// What a draw costs the chip, roughly, in small draws: its indices (8192 take about as long as a small
/// draw's set-up, from 0.39 ms a million and 3.4 us a draw on the Thor) and, for a full-screen triangle or
/// rectangle, its pixels (a 1080p pass of 0.2 to 0.7 ms; 32 is the low end).
inline float DrawCost(uint32_t elements, uint32_t instances) {
    if (elements <= 6 && instances <= 1) {
        return 32.0f;
    }
    return 1.0f + float(elements) * float(instances ? instances : 1) / 8192.0f;
}

struct Settings {
    float most = 0;   ///< submit at this much waiting; 0: never (the pacing is off)
    float hungry = 0; ///< with the chip idle, submit at this much; 0: not asked
    bool by_cost = true;

    /// `every`, `hungry`, `work`: the values of BB_SUBMIT_EVERY, BB_SUBMIT_HUNGRY, BB_SUBMIT_WORK (null:
    /// unset). BB_SUBMIT_WORK=0 counts draws and dispatches instead, 300 of them (measured on the Thor).
    static Settings From(const char* every, const char* hungry_, const char* work, bool other_title) {
        Settings s;
        s.by_cost = other_title && !(work && work[0] == '0');
        if (!other_title) {
            s.most = every ? float(std::atof(every)) : 0.0f;
            return s;
        }
        s.most = every ? float(std::atof(every)) : s.by_cost ? 1200.0f : 300.0f;
        s.hungry = hungry_ ? float(std::atof(hungry_)) : s.by_cost ? 150.0f : 0.0f;
        if (!(s.most > 0)) {
            s.most = s.hungry = 0;
        }
        return s;
    }
};

class Pace {
public:
    explicit Pace(const Settings& s = {}) : settings{s} {}
    void Draw(uint32_t elements, uint32_t instances) {
        waiting += settings.by_cost ? DrawCost(elements, instances) : 1.0f;
    }
    void Dispatch() {
        waiting += 1.0f;
    }
    /// The work went out (any submission).
    void Submitted() {
        waiting = 0;
    }
    /// At a place where a submission tears nothing. `idle`: whether the chip has finished all it was given
    /// (a system call: asked at every fourth place with enough waiting).
    template <typename Idle>
    bool Due(Idle&& idle) {
        const int live = live_on.load(std::memory_order_relaxed);
        if (live == 0) {
            return false;
        }
        float most = settings.most, hungry = settings.hungry;
        if (!(most > 0)) {
            if (live != 1) {
                return false;
            }
            most = settings.by_cost ? 1200.0f : 300.0f; // started off: the usual values
            hungry = settings.by_cost ? 150.0f : 0.0f;
        }
        if (waiting >= most) {
            return true;
        }
        return hungry > 0 && waiting >= hungry && (++asked & 3) == 0 && idle();
    }
    [[nodiscard]] float Waiting() const {
        return waiting;
    }

private:
    Settings settings;
    float waiting = 0;
    uint32_t asked = 0;
};

} // namespace SubmitPace

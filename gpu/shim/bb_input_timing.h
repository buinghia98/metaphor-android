// SPDX-License-Identifier: GPL-2.0-or-later
// PORT-PAD3: when the game may read the pad. Metaphor reads it right after it has handed a frame over, and what it makes of
// it then stands in line: behind the frame before in the game itself, for the command thread, for the chip (not measured here,
// bb_input_live.h), for the frame limit's slot, before the screen. That waiting is moved to before the read: the pictures come at the same moments and know
// newer input. Plain logic, tests/mt_framegen/input_timing_test.cpp (with a model of the game's threads).
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <deque>
#include <utility>

namespace BbInput {

/// All times in ms. For each frame of the game: Waited (any number of times), Submitted, then Taken and Ready; Before and
/// Read around each read of the pad.
class Timing {
public:
    static constexpr double Margin = 5.0;      ///< waiting that is left, for frames that take longer than the last ones
    static constexpr double ReadyMargin = 2.0; ///< and between the finished picture and its turn
    static constexpr double LongestSleep = 50.0;
    static constexpr double SlowFrame = 60.0;  ///< a frame this late: loading, a hitch
    static constexpr std::size_t Look = 12;    ///< frames the least waiting is taken of
    static constexpr int Feedback = 5;         ///< frames until a change is seen in what is measured

    /// The waiting that is left (ms): more of it hides more of the game's own late frames and costs as much latency.
    void SetReserve(double ms) {
        reserve = ms;
    }
    /// The game's thread waited to hand over.
    void Waited(double ms) {
        waited += ms;
    }
    void Submitted() {
        pending.push_back(std::exchange(waited, 0.0));
        if (pending.size() > 8) pending.pop_front();
        reads_due = std::min(reads_due + 1, 2);
    }
    /// A frame's first picture was finished so long before its turn (below 0: after it).
    void Ready(double before) {
        ready = std::min(ready, before);
    }
    /// The frame limit took a frame of the game. `blocked`: what the command thread waited for a free frame;
    /// `slot_wait`: what the frame waited for its slot. `off`: reads are not to wait.
    void Taken(double now, double blocked, double slot_wait, bool off) {
        double game = 0.0;
        if (!pending.empty()) {
            game = pending.front();
            pending.pop_front();
        }
        const double before = std::exchange(ready, Unknown);
        const double took = now - std::exchange(slot, now);
        if (off || took > SlowFrame) {
            phase = off ? 0.0 : std::max(0.0, phase - 4.0);
            on = !off && phase > 0.0;
            extra = 0.0;
            Forget();
            return;
        }
        period += (took - period) / 16.0;
        // Late for the slot: everything that waits counts. Room for more: the chip's work moves with the read once nothing
        // waits for it any more, so only as far as finished pictures wait as well.
        whole = game + blocked + slot_wait;
        const double room = game + blocked + std::min(slot_wait, std::max(0.0, before - ReadyMargin));
        recent[next++ % Look] = room;
        filled = std::min(filled + 1, Look);
        if (rest > 0) {
            --rest;
            return;
        }
        if (whole < reserve) {
            phase = std::max(0.0, phase - std::min(reserve - whole + 1.0, 8.0)); // back at once
            Forget();
            return;
        }
        if (filled < Look) return;
        const double least = *std::min_element(recent.begin(), recent.end());
        if (least > reserve + period + 2.0) {
            // A whole frame stands in line: one read a whole frame later takes it out, for good.
            Start();
            extra = period;
            Forget();
        } else if (least > reserve + 1.0) {
            Start();
            // (After a hitch the reads may stand in the next slot's row: only the place within a row counts, no end here.)
            phase += std::min((least - reserve) / 6.0, 1.0);
            if (phase > 2.0 * period) phase -= period;
        }
    }
    /// How long this read is to wait. `fixed` >= 0: until so many ms after the last slot, by hand. Once for each frame handed
    /// over: another read of the same frame would wait for the next slot's turn, a whole frame more.
    double Before(double now, double fixed = -1.0) {
        counts = reads_due > 0;
        if (!counts) return 0.0;
        --reads_due;
        natural = now - slot;
        double wait = 0.0;
        if (slot > 0.0 && natural < 2.5 * period) {
            if (fixed >= 0.0) {
                wait = slot + fixed - now;
            } else if (on) {
                // The beat of the slots, one read to each: the last slot's or the next one's.
                double at = slot + phase;
                last = std::max(last, slot - 2.0 * period); // (none yet, or long ago)
                while (at - period > last + 0.6 * period) at -= period;
                while (at < last + 0.6 * period) at += period;
                wait = at - now + std::exchange(extra, 0.0);
            }
        }
        return std::clamp(wait, 0.0, LongestSleep);
    }
    /// The pad is read now.
    void Read(double now) {
        if (counts) last = now;
    }
    double Phase() const {
        return on ? phase : 0.0;
    }
    double Whole() const {
        return whole;
    }

private:
    static constexpr double Unknown = 1000.0;
    void Start() {
        if (!on) phase = std::clamp(natural, 0.0, period);
        on = true;
    }
    void Forget() {
        filled = next = 0;
        rest = Feedback;
    }
    double reserve{Margin};
    double waited{}, slot{}, last{}, phase{}, natural{}, extra{}, whole{}, period{1000.0 / 30.0}, ready{Unknown};
    bool on{}, counts{};
    int reads_due{};
    std::deque<double> pending;
    std::array<double, Look> recent{};
    std::size_t next{}, filled{};
    int rest{};
};

} // namespace BbInput

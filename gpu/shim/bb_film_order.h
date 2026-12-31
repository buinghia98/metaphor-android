// SPDX-License-Identifier: GPL-2.0-or-later
// PORT-PAD3: the order and the beat of pre-rendered films (tests/mt_framegen).
//
// The game writes a film's pictures in turn into two sets of planes and draws one of them each frame. When a picture
// comes due in the middle of a frame, the frame draws the next set before the picture is in it: the one from two pictures
// ago is seen again. A film starts on a frame of the game, so with as many frames a second as the film has pictures
// (limit 30) it can stay at that point for minutes: pictures left out, held, and shown out of order.
//  - Watch tells such a frame, so that the presenter shows the last picture again instead of an older one.
//  - Beat moves the game's frames by a part of a period against the film until pictures come one a frame.
#pragma once
#include <atomic>
#include <cstdint>
#include <mutex>
#include "bbport_live.h"

namespace BbFilm {

enum Part { Hold = 1, Shift = 2 };

inline bool On(Part part) { // graphics.state film_order; both unless told otherwise
    const int live = BbLive::film_order.load(std::memory_order_relaxed);
    return live < 0 || (live & part);
}

struct Seen {
    bool film{};  ///< a film plays
    bool fresh{}; ///< with a new picture in this frame
    bool stale{}; ///< it draws an older picture than the frame before
};

/// One frame of the game after the other, by the planes it draws (their content's age is the number of a frame).
class Watch {
public:
    static constexpr std::uint32_t Over = 30; ///< frames without a new picture: no film
    void Drawn(std::uint32_t filled_in) {
        any = true;
        if (std::int32_t(filled_in - drawn) > 0 || !had) drawn = filled_in;
        had = true;
    }
    void Filled(std::uint32_t now) {
        newest = now;
        started = fresh = true;
    }
    Seen Next(std::uint32_t now) {
        Seen out;
        out.film = started && now - newest < Over;
        out.fresh = out.film && fresh;
        out.stale = out.film && any && !fresh && std::int32_t(newest - drawn) > 0;
        any = had = fresh = false;
        if (!out.film) started = false;
        return out;
    }

private:
    std::uint32_t newest{}, drawn{};
    bool started{}, any{}, had{}, fresh{};
};

/// When the frames are to be moved against the film, in parts of a period.
class Beat {
public:
    static constexpr int Settle = 8;   ///< frames until a move is felt
    static constexpr int Tries = 5;    ///< moves, then a rest: a film of 24 a second has no better place
    static constexpr int Rest = 600;   ///< frames
    static constexpr int Calm = 300;   ///< frames since the last move: it was a good place, count anew
    static constexpr double Step = 1.0 / 3.0;

    double Next(const Seen& seen) {
        if (!seen.film) {
            *this = Beat{};
            return 0.0;
        }
        ++at;
        if (seen.fresh) return 0.0;
        const int apart = at - last, before = last - older;
        older = last;
        last = at;
        if (at < ready) return 0.0;
        // Older pictures, or pictures missing without a rule (24 a second miss every fifth).
        const bool uneven = before > 0 && apart + before < 24 && (apart > before + 1 || before > apart + 1);
        if (!seen.stale && !uneven) return 0.0;
        if (at - moved > Calm) tries = 0;
        moved = at;
        if (++tries > Tries) {
            tries = 0;
            ready = at + Rest;
            return 0.0;
        }
        ready = at + Settle;
        older = last = at - 1000; // (what came before the move says nothing)
        return Step;
    }

private:
    int at{}, last{-1000}, older{-2000}, ready{Settle}, tries{}, moved{};
};

/// Between the threads: the draws (Drawn, Filled), the frame's end (Next), the presenting thread's slots (TakeShift).
inline std::mutex mutex;
inline Watch watch;
inline Beat beat;
inline std::atomic<int> shift_us{0};

inline void Drawn(std::uint32_t filled_in) {
    std::scoped_lock lock{mutex};
    watch.Drawn(filled_in);
}
inline void Filled(std::uint32_t now) {
    std::scoped_lock lock{mutex};
    watch.Filled(now);
}
/// `period_us`: of the game's frames under the limit; 0 or short: the film has frames to spare.
inline Seen Next(std::uint32_t now, int period_us) {
    std::scoped_lock lock{mutex};
    const Seen seen = watch.Next(now);
    if (period_us < 30000 || !On(Shift)) {
        beat = {};
    } else if (const double part = beat.Next(seen); part > 0.0) {
        shift_us.fetch_add(int(part * period_us));
    }
    return seen;
}
inline int TakeShift() {
    return shift_us.exchange(0) + BbLive::film_shift.exchange(0) * 1000;
}

} // namespace BbFilm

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
#include <bit>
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
    bool paced{}; ///< the film brings a picture a frame, but for its bad places
};

/// One frame of the game after the other, by the planes it draws (their content's age is the number of a frame).
class Watch {
public:
    static constexpr std::uint32_t Over = 30; ///< frames without a new picture: no film
    static constexpr int Row = 12;    ///< new pictures in a row that a slower film never has
    static constexpr int Slower = 90; ///< frames without such a row: a slower film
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
        row = out.fresh ? row + 1 : 0;
        since = !out.film || row >= Row ? 0 : since + 1;
        out.paced = since < Slower;
        any = had = fresh = false;
        if (!out.film) started = false;
        return out;
    }

private:
    std::uint32_t newest{}, drawn{};
    bool started{}, any{}, had{}, fresh{};
    int row{}, since{};
};

/// When the frames are to be moved against the film, in parts of a period.
/// The bad place looks like this (one sign a frame; "." a new picture, "-" none, "S" the older set drawn):
///   ..-..-.-..S--....S--..S--..S--.....S--   a third of the pictures missing, and it stays so.
/// One S alone (a hitch, one film's end and the next one's start) passes by itself, and a film of 24 or 25 a second misses
/// one frame in five or six at every place: neither is a reason to move. A milder bad place misses no more than those, but
/// has new pictures in a row between, which they never have.
class Beat {
public:
    static constexpr int Window = 30;   ///< frames looked back
    static constexpr int Missing = 8;   ///< without a picture among them: more than 24 a second gives (6 or 7)
    static constexpr int Row = 9;       ///< or fewer, with so many new ones in a row lately
    static constexpr int Stale = 2;     ///< of those with the older set
    static constexpr int Gap = 8;       ///< frames in a row without a picture: another film begins, or the game loads
    static constexpr int Settle = 8;    ///< frames until a move is felt
    static constexpr int Tries = 4;     ///< moves of a third: once round and one more; then no place is good
    static constexpr int Calm = 1800;   ///< frames without the need since the last move: it was a good place, count anew
    static constexpr double Step = 1.0 / 3.0;

    double Next(const Seen& seen) {
        if (!seen.film) {
            *this = Beat{};
            return 0.0;
        }
        ++calm;
        gap = seen.fresh ? 0 : gap + 1;
        row = seen.fresh ? row + 1 : 0;
        since = row >= Row ? 0 : since + 1;
        if (gap >= Gap) missing = stale = 0;
        if (gap >= Gap || settle > 0) {
            settle -= settle > 0;
            return 0.0;
        }
        constexpr std::uint32_t all = (1u << Window) - 1;
        missing = (missing << 1 | !seen.fresh) & all;
        stale = (stale << 1 | seen.stale) & all;
        if (!seen.stale || std::popcount(stale) < Stale) return 0.0;
        if (std::popcount(missing) < Missing && since >= Window) return 0.0;
        missing = stale = 0;
        if (calm > Calm) tries = 0;
        calm = 0;
        if (tries >= Tries) return 0.0;
        ++tries;
        settle = Settle;
        return Step;
    }

private:
    std::uint32_t missing{}, stale{};
    int gap{}, row{}, since{Window}, settle{}, tries{}, calm{};
};

/// Whether the frame gives way to the last one shown. The hold takes the whole frame with it, the interface too: with a
/// film that brings no picture a frame (24 a second, or 30 under a limit of 60) that would be many frames of a menu's, so
/// there only frames of nothing but the film are held. A film alone takes 9 to 19 draws, menus 48 and more.
inline bool GivesWay(const Seen& seen, std::uint64_t draws) {
    constexpr std::uint64_t FilmOnly = 20;
    return seen.stale && (seen.paced || draws <= FilmOnly);
}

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

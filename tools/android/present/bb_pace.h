/* SPDX-License-Identifier: GPL-2.0-or-later
 * bbport: when each picture is to be on the screen, for even frame pacing (libbbpresent.so; on the
 * host: tests/test_pace.c). All times are CLOCK_MONOTONIC nanoseconds.
 *
 * Pictures are due one picture period after each other, on the display's refreshes where the period
 * is a whole number of them. A picture that is due too soon (the game was late, or has just
 * begun) starts the row again one period and one refresh from now: the work on a picture is the
 * processor's and then the GPU's, and with only its own period ahead of it every picture that
 * takes longer than that together comes late. */
#ifndef BB_PACE_H
#define BB_PACE_H

#include <stdint.h>

typedef struct bb_pace {
    int64_t due; /* of the last picture; 0: none yet */
} bb_pace;

/* How many refreshes a picture of `period` lasts; 0 when that is not a whole number (40 a second on
 * a 60 Hz screen). */
static inline int64_t bb_pace_refreshes(int64_t period, int64_t refresh) {
    if (period <= 0 || refresh <= 0) return 0;
    const int64_t k = (period + refresh / 2) / refresh;
    if (k < 1) return 0;
    const int64_t off = period - k * refresh;
    return (off < 0 ? -off : off) * 50 < refresh ? k : 0;
}

/* The screen rate to ask the system for, for `pictures` a second: the smallest of 60, 90 and 120 Hz that
 * shows each for the same number of refreshes, else the rate itself. 0: no wish. */
static inline float bb_pace_screen_rate(float pictures) {
    const int p = (int)(pictures + 0.5f);
    if (p <= 0) return 0.f;
    if (60 % p == 0) return 60.f;
    if (90 % p == 0) return 90.f;
    if (120 % p == 0) return 120.f;
    return pictures;
}

/* The time before which the display is not to show the picture that has just been finished by the
 * processor at `now`. `vsync`: a moment a refresh happened (0: not known). The result is half a
 * refresh ahead of the refresh aimed at, so a little jitter does not cost a whole one. */
static inline int64_t bb_pace_next(bb_pace* pace, int64_t now, int64_t period, int64_t refresh,
                                   int64_t vsync) {
    if (period <= 0) {
        pace->due = 0;
        return 0;
    }
    if (refresh <= 0) refresh = period;
    const int64_t whole = bb_pace_refreshes(period, refresh);
    if (whole) period = whole * refresh; /* the screen's own beat, not the nominal rate */
    const int64_t lead = period + refresh;
    int64_t due = pace->due + period;
    if (pace->due == 0 || due < now + refresh || due > now + lead + 2 * period) due = now + lead;
    if (whole && vsync > 0) {
        const int64_t half = refresh / 2;
        int64_t d = due - vsync + half;
        int64_t n = d / refresh - (d % refresh < 0 ? 1 : 0);
        due = vsync + n * refresh;
    }
    pace->due = due;
    return due - refresh / 2;
}

/* The display's refresh period, learnt from the times of its refresh callbacks. */
typedef struct bb_beat {
    int64_t refresh, last;
    int strange; /* callbacks in a row that did not fit: the screen changed its mode */
} bb_beat;

static inline void bb_beat_note(bb_beat* beat, int64_t time) {
    const int64_t apart = time - beat->last;
    beat->last = time;
    if (apart < 4000000 || apart > 45000000) return; /* a first one, a pause */
    if (beat->refresh == 0) {
        beat->refresh = apart;
        return;
    }
    const int64_t off = apart - beat->refresh;
    if ((off < 0 ? -off : off) * 20 < beat->refresh) {
        beat->refresh += off / 16;
        beat->strange = 0;
    } else if (++beat->strange >= 8) {
        beat->refresh = apart;
        beat->strange = 0;
    }
}

#endif

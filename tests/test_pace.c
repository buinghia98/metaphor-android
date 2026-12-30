// SPDX-License-Identifier: GPL-2.0-or-later
// Frame pacing on the host, against a made-up display:
//   cc -std=c11 -Wall -Wextra -Itools/android/present tests/test_pace.c -o out/test_pace && out/test_pace
#include <assert.h>
#include <stdio.h>

#include "bb_pace.h"

/* 600 pictures: the processor hands one over every `period` (up to `jitter` late), the GPU needs
 * `gpu` more. Returns the pictures (after the first 20) not shown for exactly `each` refreshes. */
static int uneven(int64_t period, int64_t refresh, int64_t gpu, int64_t jitter, int64_t each) {
    bb_pace pace = {0};
    int64_t last_shown = 0, bad = 0;
    for (int i = 0; i < 600; ++i) {
        const int64_t handed = 1000000000 + i * period + (i * 7 % 5) * jitter / 4;
        const int64_t not_before = bb_pace_next(&pace, handed, period, refresh, refresh * 3);
        const int64_t ready = handed + gpu;
        const int64_t from = not_before > ready ? not_before : ready;
        const int64_t shown = (from + refresh - 1) / refresh;
        if (i > 20 && shown - last_shown != each) ++bad;
        last_shown = shown;
    }
    return (int)bad;
}

int main(void) {
    const int64_t r60 = 16666667, r120 = 8333333;
    assert(bb_pace_refreshes(33333333, r60) == 2 && bb_pace_refreshes(25000000, r60) == 0);
    assert(bb_pace_refreshes(25000000, r120) == 3);
    bb_pace p = {0};
    assert(bb_pace_next(&p, 1000, 0, r60, 0) == 0);
    /* 30 on 60 and on 120, 40 and 60 on 120; a GPU part of up to most of a period, jitter. */
    assert(uneven(33333333, r60, 30000000, 6000000, 2) == 0);
    assert(uneven(33333333, r120, 30000000, 6000000, 4) == 0);
    assert(uneven(25000000, r120, 20000000, 4000000, 3) == 0);
    assert(uneven(16666667, r60, 14000000, 3000000, 1) == 0);
    /* The five rates the player can choose, each on the screen rate asked for it. */
    const int rates[] = {30, 40, 60, 90, 120}, screens[] = {60, 120, 60, 90, 120};
    for (int i = 0; i < 5; ++i) {
        assert((int)bb_pace_screen_rate((float)rates[i]) == screens[i]);
        const int64_t period = 1000000000 / rates[i], refresh = 1000000000 / screens[i];
        const int64_t each = screens[i] / rates[i];
        assert(uneven(period, refresh, period * 4 / 5, period / 5, each) == 0);
    }
    /* 30, 40, 60 and 120 are also even on a 120 Hz screen; 90 is not (1, 1, 2 refreshes). */
    assert(uneven(1000000000 / 60, r120, 12000000, 3000000, 2) == 0);
    assert(uneven(1000000000 / 120, r120, 6000000, 1500000, 1) == 0);
    assert(bb_pace_refreshes(1000000000 / 90, r120) == 0);
    assert(uneven(1000000000 / 90, r120, 9000000, 2000000, 1) > 100);
    /* Without pacing (shown when ready) the same jitter is uneven. */
    int64_t last = 0, bad = 0;
    for (int i = 0; i < 600; ++i) {
        const int64_t ready = 1000000000 + i * 33333333ll + (i * 7 % 5) * 1500000 + 30000000;
        const int64_t shown = (ready + r60 - 1) / r60;
        if (i > 20 && shown - last != 2) ++bad;
        last = shown;
    }
    assert(bad > 0);
    /* A game that stalls starts the row again and is even afterwards. */
    bb_pace q = {0};
    int64_t a = bb_pace_next(&q, 1000000000, 33333333, r60, 0);
    int64_t b = bb_pace_next(&q, 2000000000, 33333333, r60, 0);
    assert(b > 2000000000 && b - a > 900000000);
    bb_beat beat = {0};
    for (int i = 1; i <= 100; ++i) bb_beat_note(&beat, i * 8481764ll);
    assert(beat.refresh == 8481764);
    for (int i = 1; i <= 20; ++i) bb_beat_note(&beat, 848176400ll + i * r60);
    assert(beat.refresh == r60);
    puts("ok");
    return 0;
}

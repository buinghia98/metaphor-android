// SPDX-License-Identifier: GPL-2.0-or-later
/* The game's clock across a pause (docs/mt/app.md, "Pause").
 *
 * The Android app pauses the game by stopping its process (SIGSTOP). The host's clocks go on meanwhile, so the game
 * would see one frame of minutes. The app therefore adds each pause to a small shared page (BB_PAUSE_FILE), only while
 * every thread of the game stands still: between the last read before the stop and the first one after it, the page has
 * its new value. What the game sees is the host's clock less the page: the monotonic clocks, the process time and the
 * time stamp counter alike. The wall clock stays real.
 *
 * A deadline is kept on the game's clock and turned into the host's for each wait (runtime_host_time). A wait that ran
 * out looks at the game's clock again: if a pause fell into it there is time left, and it waits on.
 *
 * Without a page (no app, the tests) everything reads zeros and nothing changes. Included by the app's side too
 * (tools/android/frontend/jni/bbpresent/bbpause.c): plain C, no other header of the runtime. */
#pragma once
#include <stdint.h>
#include <time.h>

#define RUNTIME_PAUSE_MAGIC UINT32_C(0x3153504d) /* "MPS1" */
#define RUNTIME_PAUSE_BYTES 4096

typedef struct RuntimePausePage {
    /* the app writes these */
    uint32_t magic, count;  /* count: pauses so far */
    uint64_t ns;            /* paused in all, on CLOCK_MONOTONIC (it stands still while the device sleeps) */
    uint64_t wall_ns;       /* the same on CLOCK_BOOTTIME (it counts the sleep, as CLOCK_REALTIME does) */
    uint64_t ticks;         /* the same in ticks of the CPU's counter (it counts the sleep too) */
    /* the game writes this: saves that are open for writing, a pause waits for them (runtime_savedata.c) */
    int32_t saving;
} RuntimePausePage;

/* Weak, so that a test can build one source of the runtime alone. runtime_pause.c points it at the page. */
__attribute__((weak)) RuntimePausePage runtime_pause_none;
__attribute__((weak)) volatile RuntimePausePage *runtime_pause_page = &runtime_pause_none;

static inline uint64_t runtime_paused_ns(void) { return runtime_pause_page->ns; }
static inline uint64_t runtime_paused_wall_ns(void) { return runtime_pause_page->wall_ns; }

/* The monotonic clock as the game sees it. A pause between the two reads would tear them: read again. */
static inline uint64_t runtime_guest_clock(void) {
    for (;;) {
        const uint64_t paused = runtime_paused_ns();
        struct timespec t;
        clock_gettime(CLOCK_MONOTONIC, &t);
        if (runtime_paused_ns() == paused) return (uint64_t)t.tv_sec * 1000000000 + (uint64_t)t.tv_nsec - paused;
    }
}
/* A time on the game's clock as the host's CLOCK_MONOTONIC has it, as of now. */
static inline uint64_t runtime_host_time(uint64_t guest) { return guest + runtime_paused_ns(); }

static inline void runtime_pause_saving(int change) {
    __atomic_add_fetch((int32_t *)&runtime_pause_page->saving, change, __ATOMIC_SEQ_CST);
}

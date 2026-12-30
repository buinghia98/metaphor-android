/* The title profiles (src/runtime_title.c): which serial gets which, and what Metaphor's environment drops.
 *   cc -std=c11 -Wall -Wextra -Werror -Isrc -Itools/android/present tests/test_title.c src/runtime_title.c -o out/title-test */
#define _GNU_SOURCE
#include "runtime_title.h"
#include "bb_pace.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(void) {
    assert(!runtime_title()->bloodborne_code); /* before the choice: nothing installed */
    assert(runtime_title_of("CUSA03173")->bloodborne_code && runtime_title_of("CUSA00900")->bloodborne_code);
    assert(!runtime_title_of("CUSA47038")->bloodborne_code && !runtime_title_of("CUSA00000")->bloodborne_code &&
           !runtime_title_of(NULL)->bloodborne_code);

    unsetenv("BB_CONFIG");
    unsetenv("BB_SHARED_DIR");
    setenv("BB_VBLANK_HZ", "480", 1);
    setenv("BB_RENDER_RES", "1280x720", 1);
    runtime_title_select("CUSA03173");
    runtime_title_apply_env();
    assert(!strcmp(getenv("BB_CONFIG"), "bbport.ini") && !strcmp(getenv("BB_VBLANK_HZ"), "480"));
    uintptr_t lo, hi;
    runtime_title_text_range(&lo, &hi);
    assert(lo == 0x800000000ull && hi == 0x8050d96dcull);

    unsetenv("BB_CONFIG");
    runtime_title_select("CUSA47038");
    runtime_title_apply_env();
    assert(!strcmp(getenv("BB_CONFIG"), "mtport.ini") && !strcmp(getenv("BB_UPSCALER"), "off"));
    assert(!getenv("BB_VBLANK_HZ") && !getenv("BB_RENDER_RES"));
    assert(!strcmp(getenv("BB_PAD_LATCH"), "1"));
    /* The frame lock: a vblank rate that divides evenly, for Metaphor only, off with BB_FPS_LOCK=0. */
    static const struct { const char *fps, *vblank; } locks[] = {
        {"30", "60"}, {"40", "120"}, {"45", "90"}, {"60", "60"}, {"90", "90"}, {"120", "120"}, {"0", NULL}};
    for (size_t i = 0; i < sizeof(locks) / sizeof(*locks); ++i) {
        setenv("BB_FPS_LIMIT", locks[i].fps, 1);
        runtime_title_apply_env();
        const char *hz = getenv("BB_VBLANK_HZ");
        assert(locks[i].vblank ? hz && !strcmp(hz, locks[i].vblank) : !hz);
        assert((float)runtime_title_vblank_hz(atoi(locks[i].fps)) == bb_pace_screen_rate((float)atoi(locks[i].fps)));
    }
    setenv("BB_FPS_LIMIT", "120", 1);
    setenv("BB_FPS_LOCK", "0", 1);
    runtime_title_apply_env();
    assert(!getenv("BB_VBLANK_HZ"));
    unsetenv("BB_FPS_LOCK");
    runtime_title_select("CUSA00000");
    runtime_title_apply_env();
    assert(!getenv("BB_VBLANK_HZ"));
    runtime_title_select("CUSA47038");
    runtime_title_apply_env();
    unsetenv("BB_FPS_LIMIT");
    runtime_title_set_image(0x800104000ull, 0x36cda60);
    runtime_title_text_range(&lo, &hi);
    assert(lo == 0x800104000ull && hi == 0x800104000ull + 0x36cda60);
    puts("title: ok");
    return 0;
}

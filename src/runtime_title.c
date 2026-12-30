/* SPDX-License-Identifier: GPL-2.0-or-later
 * The title profiles (runtime_title.h). */
#define _GNU_SOURCE
#include "runtime_title.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const TitleProfile bloodborne = {
    "bloodborne", NULL, "bbport.ini", "/storage/emulated/0/Bloodborne", "user", "libbbaot.so", 1};
static const TitleProfile metaphor = {
    "metaphor", "Metaphor: ReFantazio", "mtport.ini", "/storage/emulated/0/Metaphor", "user-metaphor", "libmtaot.so", 0};
static const TitleProfile generic = {
    "generic", NULL, "port.ini", "/storage/emulated/0/PS4Port", "user-generic", "libmtaot.so", 0};

static const TitleProfile *active = &generic;
static uintptr_t image_lo, image_hi;

const TitleProfile *runtime_title_of(const char *serial) {
    /* The retail releases of Bloodborne (scripts/game_check.py SUPPORTED_TITLES): one 1.09 executable. */
    static const char *const bloodborne_ids[] = {"CUSA00900", "CUSA00207", "CUSA00208", "CUSA00299", "CUSA01363",
                                                 "CUSA03179", "CUSA03173", "CUSA03014", "CUSA03023"};
    if (!serial) return &generic;
    if (!strcmp(serial, "CUSA47038")) return &metaphor;
    for (size_t i = 0; i < sizeof(bloodborne_ids) / sizeof(*bloodborne_ids); ++i)
        if (!strcmp(serial, bloodborne_ids[i])) return &bloodborne;
    return &generic;
}
void runtime_title_select(const char *serial) {
    active = runtime_title_of(serial);
    printf("Title: %s profile (%s)%s\n", active->key, serial && *serial ? serial : "no TITLE_ID",
           active->bloodborne_code ? "" : ": no code written for Bloodborne is installed");
}
const TitleProfile *runtime_title(void) { return active; }

unsigned runtime_title_vblank_hz(int fps) {
    if (fps <= 0) return 0;
    if (60 % fps == 0) return 60;
    if (90 % fps == 0) return 90;
    if (120 % fps == 0) return 120;
    return (unsigned)fps;
}
/* The player's frame rate (BB_FPS_LIMIT) as a lock: a vblank rate that is a whole multiple of it, so that every picture
 * has the same number of vblanks. Metaphor only: it asks for a flip at every vblank, never reads vblanks and steps by
 * the time measured, so the rate changes no speed (docs/mt/fps.md). BB_FPS_LOCK=0: 60 Hz as before. */
static void frame_lock(void) {
    const char *on = getenv("BB_FPS_LOCK"), *limit = getenv("BB_FPS_LIMIT");
    const int fps = limit ? atoi(limit) : 0;
    const unsigned hz = runtime_title_vblank_hz(fps);
    if (active != &metaphor || (on && on[0] == '0') || !hz) return;
    char value[16];
    snprintf(value, sizeof value, "%u", hz);
    setenv("BB_VBLANK_HZ", value, 1);
    printf("Frame lock: %d fps, vblank %u Hz\n", fps, hz);
    const char *screen = getenv("BB_SCREEN_HZ");
    const int screen_hz = screen ? atoi(screen) : 0;
    if (screen_hz > 0 && screen_hz % fps)
        printf("Frame lock: a %d Hz screen cannot show %d fps evenly (not a whole multiple)\n", screen_hz, fps);
}
void runtime_title_apply_env(void) {
    setenv("BB_CONFIG", active->settings_file, 0);
    setenv("BB_SHARED_DIR", active->shared_dir, 0);
    if (active->bloodborne_code) return;
    /* Off unless chosen: this title's scene is found by its passes (docs/mt/upscale.md). The render size and the
     * 480 Hz vblank go with Bloodborne's patches and frame rate hooks, the online module is its own. */
    setenv("BB_UPSCALER", "off", 0);
    static const char *const unset[] = {"BB_RENDER_RES", "BB_FRAME_GEN", "BB_VBLANK_HZ", "BB_ONLINE", "BB_CHEATS_FILE",
                                        "BB_ATLAS_FILE", "BB_ATLAS_FLAGS_FILE"};
    for (size_t i = 0; i < sizeof(unset) / sizeof(*unset); ++i) {
        const char *value = getenv(unset[i]);
        if (value && *value) printf("Title: %s=%s ignored for this title\n", unset[i], value);
        unsetenv(unset[i]);
    }
    /* A tap within one frame reaches the game (runtime_pad.c). */
    setenv("BB_PAD_LATCH", "1", 0);
    frame_lock();
}
void runtime_title_set_image(uintptr_t base, uint64_t size) {
    image_lo = base;
    image_hi = base + size;
}
void runtime_title_text_range(uintptr_t *lo, uintptr_t *hi) {
    if (active->bloodborne_code) {
        /* As before: the address the port maps the game at, and the end of the 1.09 code. */
        *lo = 0x800000000ull;
        *hi = 0x800000000ull + 0x50d96dcull;
        return;
    }
    *lo = image_lo;
    *hi = image_hi;
}

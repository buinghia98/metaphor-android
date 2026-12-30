/* SPDX-License-Identifier: GPL-2.0-or-later
 * The title profile: what the port does for one game and no other. Chosen once, at start, from
 * TITLE_ID in the game's sce_sys/param.sfo (probe.c), before anything reads it. Until then, and for
 * an unknown title, it is the generic one: nothing written for a particular program is installed.
 * The GPU library has its own, narrower profiles by the same serials (gpu/games/). */
#ifndef BB_RUNTIME_TITLE_H
#define BB_RUNTIME_TITLE_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    const char *key;           /* "bloodborne", "metaphor", "generic" */
    const char *window_title;  /* NULL: param.sfo's TITLE */
    const char *settings_file; /* BB_CONFIG when the launcher did not set one */
    const char *shared_dir;    /* Android shared storage: mods, Lossless.dll (BB_SHARED_DIR) */
    const char *user_dir;      /* saves, caches, logs when --user is not given; saves are in savedata/<uid>/<title id> below it */
    const char *aot_library;   /* the translated program's file name (start scripts) */
    /* Everything bound to addresses or bytes of Bloodborne 1.09: the patch files, the image patches and hooks
     * (libGnm, menu, frame rate, aspect ratio, guards, engine fixes, cheats), heap sites, the free check, the
     * blur assertion, the save's sound flag, the map publisher (atlas), online play (BBSC, The Hunter's Dream). */
    int bloodborne_code;
} TitleProfile;

/* The profile of a TITLE_ID (NULL or unknown: the generic one), without selecting it. */
const TitleProfile *runtime_title_of(const char *serial);
void runtime_title_select(const char *serial);
/* Never NULL. */
const TitleProfile *runtime_title(void);
/* The vblank rate for a frame rate lock: the smallest of 60, 90, 120 that is a whole multiple of fps, else fps itself;
 * 0 for no limit. */
unsigned runtime_title_vblank_hz(int fps);
/* The environment of the selected profile: the settings file and shared folder for the GPU library, and for a
 * title without Bloodborne's code, the launcher's choices that rest on that code switched off. */
void runtime_title_apply_env(void);
/* The game's own code as [*lo, *hi), for diagnostics that look for its return addresses. */
void runtime_title_text_range(uintptr_t *lo, uintptr_t *hi);
/* The loaded image (probe.c). */
void runtime_title_set_image(uintptr_t base, uint64_t size);
#ifdef __cplusplus
}
#endif
#endif

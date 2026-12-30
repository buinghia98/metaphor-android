/* SPDX-License-Identifier: GPL-3.0-or-later
 * The game's cameras on a screen that is not 16:9 (src/screen_shape.h, docs/mt/screen-shape.md), Metaphor
 * ReFantazio 1.09. No code of the game is changed: three of its functions are wrapped (guest_cpu_wrap).
 *
 * A camera holds near (+0x190), far (+0x194), vertical field of view in degrees (+0x198), aspect (+0x19c) and its kind
 * (+0x1a4, 0: perspective); its matrix (+0x60) and frustum planes are made from them by one function. While that runs,
 * a 16:9 perspective camera is given the screen's shape, and so is it for the rest of the view's update (which fits
 * shadow cascades to the frustum); then it gets its own numbers back, unless the game has set new ones. The function
 * that puts a place of the world on the screen is corrected afterwards. Shadow maps (flat or square), portraits and
 * whatever else has an aspect of its own are left alone.
 *
 * On: BB_SCREEN_W x BB_SCREEN_H (the final picture) is not 16:9. Off: BB_SCREEN_SHAPE=0, or screen_shape=0 in the
 * graphics state file while the game runs. */
#include "runtime.h"
#include "guest_cpu.h"
#include "runtime_title.h"
#include "screen_shape.h"
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum {
    AT_VIEW = 0xfe9e40,      /* (the view): its camera's update */
    AT_CAMERA = 0xfc2ab0,    /* (camera): matrix and frustum */
    AT_TO_SCREEN = 0xfc4070, /* (camera, world place, out: x, y on the 1920x1080 screen) returns 0: behind */
    SIGNED = 0x80,
    RAX_ = 0, RDX_ = 2, RSI_ = 6, RDI_ = 7,
    HELD = 32,
};
typedef struct { uint32_t at; uint64_t sum; } Sign;
static const Sign signs[] = {
    {AT_VIEW, 0xfcfafb4ab9e36b86ull},
    {AT_CAMERA, 0x5cd5d533ca2c66ecull},
    {AT_TO_SCREEN, 0xeb0ef6a95b607fc5ull},
};
/* A camera that carries our numbers. */
typedef struct { uintptr_t camera; float fovy, aspect, new_fovy, new_aspect; } Held;

static uint32_t shape_bits = 0x3f800000u; /* k as bits: read by the game's threads */
static Held held[HELD];
static uintptr_t widened[HELD]; /* cameras whose matrix was made with the screen's shape */
static unsigned widened_next;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static __thread int in_view;

static float shape(void) {
    const uint32_t bits = __atomic_load_n(&shape_bits, __ATOMIC_RELAXED);
    float k;
    memcpy(&k, &bits, 4);
    return k;
}
static void set_shape(float k) {
    uint32_t bits;
    memcpy(&bits, &k, 4);
    __atomic_store_n(&shape_bits, bits, __ATOMIC_RELAXED);
}
static float *field(uintptr_t camera, unsigned at) { return (float *)(camera + at); }

static void remember(uintptr_t camera, int on) {
    for (unsigned i = 0; i < HELD; ++i)
        if (widened[i] == camera) {
            if (!on) widened[i] = 0;
            return;
        }
    if (on) widened[widened_next++ % HELD] = camera;
}
/* `lock` held. */
static void widen(uintptr_t camera) {
    const float k = shape(), fovy = *field(camera, 0x198), aspect = *field(camera, 0x19c);
    Held *free_one = NULL;
    for (unsigned i = 0; i < HELD; ++i) {
        if (held[i].camera == camera && fovy == held[i].new_fovy && aspect == held[i].new_aspect) return; /* already */
        if (!held[i].camera || held[i].camera == camera) free_one = &held[i];
    }
    const int screen = *(const uint32_t *)(camera + 0x1a4) == 0 && fabsf(aspect - 16.0f / 9.0f) < 0.002f &&
                       fovy > 0.5f && fovy < 179.0f;
    remember(camera, screen && k != 1.0f && free_one);
    if (!screen || k == 1.0f || !free_one) return;
    *free_one = (Held){camera, fovy, aspect, bb_shape_fovy(fovy, k), aspect * k};
    *field(camera, 0x198) = free_one->new_fovy;
    *field(camera, 0x19c) = free_one->new_aspect;
}
/* `lock` held. A number the game has set meanwhile stays. */
static void give_back(void) {
    for (unsigned i = 0; i < HELD; ++i) {
        Held *const h = &held[i];
        if (!h->camera) continue;
        if (*field(h->camera, 0x198) == h->new_fovy) *field(h->camera, 0x198) = h->fovy;
        if (*field(h->camera, 0x19c) == h->new_aspect) *field(h->camera, 0x19c) = h->aspect;
        h->camera = 0;
    }
}
static void camera_made(uint64_t *gpr, int returned, uint64_t keep[4]) {
    (void)keep;
    pthread_mutex_lock(&lock);
    if (!returned) widen((uintptr_t)gpr[RDI_]);
    else if (!in_view) give_back();
    pthread_mutex_unlock(&lock);
}
static void view_updated(uint64_t *gpr, int returned, uint64_t keep[4]) {
    (void)gpr;
    (void)keep;
    if (!returned) {
        ++in_view;
        return;
    }
    if (--in_view) return;
    pthread_mutex_lock(&lock);
    give_back();
    pthread_mutex_unlock(&lock);
}
static void put_on_screen(uint64_t *gpr, int returned, uint64_t keep[4]) {
    if (!returned) {
        keep[0] = gpr[RDI_];
        keep[1] = gpr[RDX_];
        return;
    }
    const float k = shape();
    if (k == 1.0f || !(uint8_t)gpr[RAX_] || !keep[1]) return;
    int ours = 0;
    pthread_mutex_lock(&lock);
    for (unsigned i = 0; i < HELD; ++i) ours |= widened[i] == (uintptr_t)keep[0];
    pthread_mutex_unlock(&lock);
    if (!ours) return;
    float *const out = (float *)(uintptr_t)keep[1];
    out[0] = bb_shape_screen_x(out[0], k);
    out[1] = bb_shape_screen_y(out[1], k);
}

static int known_program(uintptr_t image) {
    for (size_t i = 0; i < sizeof(signs) / sizeof(*signs); ++i) {
        const unsigned char *code = (const unsigned char *)(image + signs[i].at);
        uint64_t v = 0xcbf29ce484222325ull;
        for (uint32_t n = 0; n < SIGNED; ++n) v = (v ^ code[n]) * 0x100000001b3ull;
        if (v != signs[i].sum) {
            printf("Screen shape: the code at +0x%x is not that of version 1.09\n", signs[i].at);
            return 0;
        }
    }
    return 1;
}
static int wrap(uintptr_t at, GuestWrap fn) { return guest_cpu_wrap(at, fn) || guest_cpu_wrap_rare(at, fn); }

/* ---- Diagnosis: who makes the 2D (graphics.state log_2d=1, off) -------------------------------------------------------
 * Everything 2D goes into the renderer's queue through these six functions, each given a block that says what to draw.
 * While the key is on, each call is counted under its chain of callers (the panel of the game that draws), with the least
 * and the most each of the block's first words had: the places are among them. Once a second the chains are written to
 * the log as numbers and addresses of code (never texts or names of the game). */
enum { ADDS = 6, DEPTH = 12, WORDS = 32, CHAINS = 192, RBP_ = 5, RSP_ = 4 };
typedef struct { uint32_t at; uint64_t sum; } Add;
static const Add adds[ADDS] = {
    {0xda7260, 0xde58058b3ace2d1bull}, {0xda7480, 0xf90aab4a64529463ull}, {0xda7950, 0xf45b01a54a40d253ull},
    {0xda79b0, 0x54c05ec2080e5e03ull}, {0xda7e30, 0xd697f53f8c51f9d2ull}, {0xda7ee0, 0xe50929dd64213717ull},
};
typedef struct {
    uint32_t add, depth, count, caller[DEPTH];
    float least[WORDS], most[WORDS];
    uint32_t first[WORDS];
} Chain;
static Chain chains[CHAINS];
static unsigned chain_count, chains_lost;
static int log_2d;
static uintptr_t text_at, text_end;

static void added(unsigned add, const uint64_t *gpr) {
    Chain c;
    memset(&c, 0, sizeof(c));
    c.add = add;
    uint64_t rsp = gpr[RSP_], rbp = gpr[RBP_];
    uint64_t back = *(const uint64_t *)(uintptr_t)rsp;
    while (c.depth < DEPTH && back >= text_at && back < text_end) {
        c.caller[c.depth++] = (uint32_t)(back - text_at);
        if (rbp < rsp || rbp - rsp > (1u << 20) || (rbp & 7)) break;
        back = ((const uint64_t *)(uintptr_t)rbp)[1];
        rbp = ((const uint64_t *)(uintptr_t)rbp)[0];
    }
    const uint32_t *const words = (const uint32_t *)(uintptr_t)gpr[RSI_];
    if (!words) return;
    pthread_mutex_lock(&lock);
    Chain *at = NULL;
    for (unsigned i = 0; i < chain_count && !at; ++i)
        if (chains[i].add == add && chains[i].depth == c.depth &&
            !memcmp(chains[i].caller, c.caller, c.depth * sizeof(c.caller[0])))
            at = &chains[i];
    if (!at && chain_count < CHAINS) {
        at = &chains[chain_count++];
        *at = c;
        memcpy(at->first, words, sizeof(at->first));
        for (unsigned w = 0; w < WORDS; ++w) at->least[w] = INFINITY, at->most[w] = -INFINITY;
    }
    if (at) {
        ++at->count;
        for (unsigned w = 0; w < WORDS; ++w) {
            float v;
            memcpy(&v, &words[w], 4);
            if (!(fabsf(v) <= 1e5f)) continue;
            if (v < at->least[w]) at->least[w] = v;
            if (v > at->most[w]) at->most[w] = v;
        }
    } else {
        ++chains_lost;
    }
    pthread_mutex_unlock(&lock);
}
#define ADDED(n) \
    static void added##n(uint64_t *gpr, int returned, uint64_t keep[4]) { \
        (void)keep; \
        if (!returned && __atomic_load_n(&log_2d, __ATOMIC_RELAXED)) added(n, gpr); \
    }
ADDED(0) ADDED(1) ADDED(2) ADDED(3) ADDED(4) ADDED(5)

static void write_chains(void) {
    pthread_mutex_lock(&lock);
    if (chain_count) printf("2D: %u chains (%u calls of others left out)\n", chain_count, chains_lost);
    for (unsigned i = 0; i < chain_count; ++i) {
        const Chain *const c = &chains[i];
        printf("2D: add %x calls %u by", adds[c->add].at, c->count);
        for (unsigned d = 0; d < c->depth; ++d) printf(" %x", c->caller[d]);
        printf(" words");
        for (unsigned w = 0; w < WORDS; ++w) {
            /* A word that is a number: its range; else (a colour, a flag, a pointer's half) as it was first. */
            const float a = c->least[w], b = c->most[w];
            if (a <= b && (a == 0.0f || fabsf(a) >= 1e-3f) && (b == 0.0f || fabsf(b) >= 1e-3f)) {
                if (a == b) printf(" %u:%g", w, a);
                else printf(" %u:%g..%g", w, a, b);
            } else {
                printf(" %u:x%x", w, c->first[w]);
            }
        }
        printf("\n");
    }
    chain_count = chains_lost = 0;
    fflush(stdout);
    pthread_mutex_unlock(&lock);
}
/* The six are wrapped when the key is first on: a game without it runs as before. */
static void diagnose(int on) {
    static int wrapped; /* 0 not tried, 1 done, -1 not possible */
    if (on && !wrapped) {
        static const GuestWrap fns[ADDS] = {added0, added1, added2, added3, added4, added5};
        wrapped = 1;
        for (unsigned i = 0; i < ADDS; ++i) {
            const unsigned char *code = (const unsigned char *)(text_at + adds[i].at);
            uint64_t v = 0xcbf29ce484222325ull;
            for (uint32_t n = 0; n < 0x30; ++n) v = (v ^ code[n]) * 0x100000001b3ull;
            if (v != adds[i].sum || !wrap(text_at + adds[i].at, fns[i])) {
                printf("2D: +0x%x cannot be watched\n", adds[i].at);
                wrapped = -1;
                break;
            }
        }
        if (wrapped > 0) printf("2D: the callers of the game's 2D are written once a second (log_2d=1)\n");
    }
    __atomic_store_n(&log_2d, on && wrapped > 0, __ATOMIC_RELAXED);
}

/* screen_shape=0 in the graphics state file (the app's, rewritten while the game runs) turns the change off. */
typedef struct { float k; char path[1024]; } Watched;
static Watched watched;
static void *watch(void *unused) {
    (void)unused;
    for (unsigned tick = 0;; ++tick) {
        FILE *f = fopen(watched.path, "r");
        if (f) {
            char text[2048];
            const size_t n = fread(text, 1, sizeof(text) - 1, f);
            fclose(f);
            text[n] = 0;
            if (strstr(text, "end=1")) {
                const char *at = strstr(text, "screen_shape=");
                set_shape(at && at[13] == '0' ? 1.0f : watched.k);
                diagnose(strstr(text, "log_2d=1") != NULL);
            }
        }
        if (tick % 4 == 3) write_chains();
        usleep(250000);
    }
    return NULL;
}
void runtime_shape_start(void) {
    const char *off = getenv("BB_SCREEN_SHAPE"), *w = getenv("BB_SCREEN_W"), *h = getenv("BB_SCREEN_H");
    if (strcmp(runtime_title()->key, "metaphor") || (off && off[0] == '0') || !w || !h) return;
    const float k = bb_shape_k((uint32_t)strtoul(w, NULL, 10), (uint32_t)strtoul(h, NULL, 10));
    if (k == 1.0f) return; /* 16:9: the game as it is */
    uintptr_t image, end;
    runtime_title_text_range(&image, &end);
    if (end - image < AT_VIEW + SIGNED || !known_program(image)) {
        printf("Screen shape: off, this is not the program it knows\n");
        return;
    }
    if (!wrap(image + AT_CAMERA, camera_made) || !wrap(image + AT_VIEW, view_updated) ||
        !wrap(image + AT_TO_SCREEN, put_on_screen)) {
        printf("Screen shape: off, the game's functions cannot be wrapped\n");
        return;
    }
    text_at = image;
    text_end = end;
    set_shape(k);
    printf("Screen shape: %.3f of 16:9 (%sx%s); the cameras take it\n", k, w, h);
    const char *state = getenv("BB_GRAPHICS_STATE_FILE");
    if (state && strlen(state) < sizeof(watched.path)) {
        watched.k = k;
        strcpy(watched.path, state);
        pthread_t thread;
        if (!pthread_create(&thread, NULL, watch, NULL)) pthread_detach(thread);
    }
}

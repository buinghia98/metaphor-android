/* SPDX-License-Identifier: GPL-3.0-or-later
 * Cheats for Metaphor ReFantazio 1.09 (docs/mt/cheats.md), switched while the game runs. The app writes BB_GAME_CHEATS_FILE (key=value
 * lines, the last one "end=1", written aside and renamed); a thread of ours reads it four times a second:
 *   exp=<1..100>            what the party's members earn (battles, items) is given so many times
 *   archetype_exp=<1..100>  the same for the archetypes' ranks, from battles
 *   money=1, mag=1          held at the most the game allows
 * No code of the game is changed: the two functions that give EXP are wrapped (guest_cpu_wrap_rare), money and MAG are two numbers in its data.
 * The places were found with the cheats for 1.03 of the GoldHEN collection (by d01v), which name the same functions there. */
#include "runtime.h"
#include "guest_cpu.h"
#include "runtime_title.h"
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum {
    AT_EXP = 0x462c80,            /* (member, amount, 1: up to a set level, not earned) */
    AT_ARCHETYPE_EXP = 0x425200,  /* (member, the archetype's data, amount, flag) */
    FROM_BATTLE = 0xddd504,       /* where a battle's end calls the second from (the return address) */
    AT_MONEY = 0x2a0c530, AT_MAG = 0x2a0ccd4,
    MOST = 9999999,               /* the game's own limit for both */
    IMAGE_LEAST = 0x2a0d000,
};
enum { RAX_, RCX_, RDX_, RBX_, RSP_, RBP_, RSI_, RDI_ };

typedef struct { uint32_t at, size; uint64_t sum; } Sign;
static const Sign signs[] = {
    {AT_EXP, 0x80, 0xd5cea548e9923723ull},
    {AT_ARCHETYPE_EXP, 0x69, 0x5bff7b02b87cb6a1ull},
    {0x4322d0, 0x25, 0x3ac8f6ab67a0cac3ull}, /* money: read, set */
    {0x432300, 0x58, 0xbce0b5d30b94cff0ull}, /* money: add */
    {0x432360, 0x25, 0x6041f3a75ac9ab4bull}, /* MAG: read, set */
    {0x4323b0, 0x1b, 0xc02eda3d0e79167aull}, /* MAG: add */
};
typedef struct { int exp, archetype_exp, money, mag; } Cheats;

static uintptr_t image_at;
static int exp_times = 1, archetype_times = 1; /* read by the game's threads */

static int known_program(uintptr_t image) {
    for (size_t i = 0; i < sizeof(signs) / sizeof(*signs); ++i) {
        const unsigned char *code = (const unsigned char *)(image + signs[i].at);
        uint64_t v = 0xcbf29ce484222325ull;
        for (uint32_t k = 0; k < signs[i].size; ++k) v = (v ^ code[k]) * 0x100000001b3ull;
        if (v != signs[i].sum) {
            printf("Cheats: the code at +0x%x is not that of version 1.09\n", signs[i].at);
            return 0;
        }
    }
    return 1;
}
/* The functions take the amount as a signed number: never past the game's own limit, a negative one stays. */
static uint64_t times(uint64_t amount, int by) {
    const int32_t a = (int32_t)amount;
    if (by <= 1 || a <= 0 || a >= MOST) return amount;
    const int64_t v = (int64_t)a * by;
    return (uint64_t)(v > MOST ? MOST : v);
}
static void exp_given(uint64_t *gpr, int returned, uint64_t keep[4]) {
    (void)keep;
    if (!returned && !(uint8_t)gpr[RDX_]) gpr[RSI_] = times(gpr[RSI_], __atomic_load_n(&exp_times, __ATOMIC_RELAXED));
}
static void archetype_exp_given(uint64_t *gpr, int returned, uint64_t keep[4]) {
    (void)keep;
    if (returned || *(const uint64_t *)(uintptr_t)gpr[RSP_] != image_at + FROM_BATTLE) return;
    gpr[RDX_] = times(gpr[RDX_], __atomic_load_n(&archetype_times, __ATOMIC_RELAXED));
}

static int number(const char *text, const char *key, int least, int most, int otherwise) {
    const size_t n = strlen(key);
    for (const char *line = text; line && *line; line = strchr(line, '\n'), line = line ? line + 1 : NULL)
        if (!strncmp(line, key, n) && line[n] == '=') {
            char *end;
            const long v = strtol(line + n + 1, &end, 10);
            return end == line + n + 1 || (*end && *end != '\n' && *end != '\r') || v < least || v > most ? otherwise : (int)v;
        }
    return otherwise;
}
static int read_cheats(const char *path, Cheats *c) {
    char text[512];
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    const size_t n = fread(text, 1, sizeof(text) - 1, f);
    fclose(f);
    text[n] = 0;
    if (number(text, "end", 1, 1, 0) != 1) return 0;
    *c = (Cheats){number(text, "exp", 1, 100, 1), number(text, "archetype_exp", 1, 100, 1), number(text, "money", 0, 1, 0), number(text, "mag", 0, 1, 0)};
    return 1;
}
static void hold(uintptr_t at) {
    uint32_t *const v = (uint32_t *)(image_at + at);
    if (__atomic_load_n(v, __ATOMIC_RELAXED) < MOST) __atomic_store_n(v, (uint32_t)MOST, __ATOMIC_RELAXED);
}
/* A function is wrapped when its cheat is first wanted, so a game without cheats runs exactly as before. */
static int wrap_once(int *state, uintptr_t at, GuestWrap fn) {
    if (!*state) *state = guest_cpu_wrap_rare(image_at + at, fn) ? 1 : -1;
    return *state > 0;
}
static void apply(const Cheats *c, Cheats *was) {
    static int exp_wrapped, archetype_wrapped;
    int exp = c->exp, archetype = c->archetype_exp;
    if (exp > 1 && !wrap_once(&exp_wrapped, AT_EXP, exp_given)) exp = 1;
    if (archetype > 1 && !wrap_once(&archetype_wrapped, AT_ARCHETYPE_EXP, archetype_exp_given)) archetype = 1;
    __atomic_store_n(&exp_times, exp, __ATOMIC_RELAXED);
    __atomic_store_n(&archetype_times, archetype, __ATOMIC_RELAXED);
    if (c->money) hold(AT_MONEY);
    if (c->mag) hold(AT_MAG);
    if (memcmp(c, was, sizeof(*c))) {
        printf("Cheats: EXP x%d, archetype EXP x%d, money %s, MAG %s\n", exp, archetype, c->money ? "held" : "off", c->mag ? "held" : "off");
        fflush(stdout);
        *was = *c;
    }
}
static void *watch(void *path) {
    Cheats now = {1, 1, 0, 0}, was = now;
    for (;;) {
        read_cheats(path, &now); /* a file that is not whole: as before */
        apply(&now, &was);
        usleep(250000);
    }
    return NULL;
}
void runtime_cheats_start(void) {
    const char *path = getenv("BB_GAME_CHEATS_FILE");
    if (!path || !*path || strcmp(runtime_title()->key, "metaphor")) return;
    uintptr_t end;
    runtime_title_text_range(&image_at, &end);
    if (end - image_at < IMAGE_LEAST || !known_program(image_at)) { printf("Cheats: off, this is not the program they know\n"); return; }
    pthread_t thread;
    if (!pthread_create(&thread, NULL, watch, (void *)path)) pthread_detach(thread);
}

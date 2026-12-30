/* SPDX-License-Identifier: GPL-3.0-or-later
 * The job lists of the game's physics (PhysX) on ARM (docs/mt/locks.md).
 *
 * Each list has a small lock of its own: taken with an exchange, given back with a plain store. On the console's CPU stores are seen in
 * the order they were made. On ARM, with the game translated without that order, the lock can look free before the new head of the list
 * is seen: two threads then change the list at once, a job is lost, and the game's main thread waits for it for ever.
 * The three functions that touch a list are therefore wrapped with a lock of ours, given back with release order. The game's code and
 * its own lock stay as they are. Only a program whose three functions are byte for byte the known ones is touched. */
#include "runtime.h"
#include "guest_cpu.h"
#include "runtime_title.h"
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { uint32_t at, size; uint64_t sum; } Sign;
static const Sign lists[] = {
    {0x131d500, 0x34, 0x44ed605b631c673eull}, /* put one in front */
    {0x131d540, 0x39, 0xd1fa3c5b2c2ebc95ull}, /* take the first */
    {0x131d580, 0x35, 0x69ce00905d235131ull}, /* take all */
};
enum { LISTS = sizeof(lists) / sizeof(*lists), LOCKS = 64, RDI_ = 7 };
static struct { _Alignas(64) int taken; } locks[LOCKS]; /* by the list's address; two lists may share one */

static void held(uint64_t *gpr, int returned, uint64_t keep[4]) {
    if (returned) { __atomic_store_n(&locks[keep[0]].taken, 0, __ATOMIC_RELEASE); return; }
    keep[0] = (gpr[RDI_] >> 4 ^ gpr[RDI_] >> 10) % LOCKS;
    int *const taken = &locks[keep[0]].taken;
    for (unsigned tries = 0; __atomic_exchange_n(taken, 1, __ATOMIC_ACQUIRE);)
        while (__atomic_load_n(taken, __ATOMIC_RELAXED))
            if (++tries % 64 == 0) sched_yield(); /* its holder may not be running */
}
void runtime_physx_lists_start(void) {
    const char *const off = getenv("BB_PHYSX_LISTS");
    if (strcmp(runtime_title()->key, "metaphor") || (off && !strcmp(off, "0"))) return;
    uintptr_t image, end;
    runtime_title_text_range(&image, &end);
    for (int i = 0; i < LISTS; ++i) {
        if (end - image < lists[i].at + lists[i].size) return;
        const unsigned char *const code = (const unsigned char *)(image + lists[i].at);
        uint64_t v = 0xcbf29ce484222325ull;
        for (uint32_t k = 0; k < lists[i].size; ++k) v = (v ^ code[k]) * 0x100000001b3ull;
        if (v != lists[i].sum) { printf("Physics lists: the code at +0x%x is not that of version 1.09, left as it is\n", lists[i].at); return; }
    }
    int done = 0;
    for (int i = 0; i < LISTS; ++i) done += guest_cpu_wrap(image + lists[i].at, held);
    printf("Physics lists: %d of %d functions keep their order\n", done, (int)LISTS);
    fflush(stdout);
}

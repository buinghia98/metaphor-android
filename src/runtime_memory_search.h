/* SPDX-License-Identifier: GPL-3.0-or-later
 * Looks through all of the game's memory for numbers (docs/mt/stretched.md). Reads the pool's file, not the mappings: no page is
 * committed, no trap is hit. Slow (gigabytes): for a thread of low priority. */
#ifndef BB_RUNTIME_MEMORY_SEARCH_H
#define BB_RUNTIME_MEMORY_SEARCH_H
#include <stddef.h>
#include <stdint.h>
typedef struct {
    uint64_t address;    /* the game's address, 0: mapped nowhere now */
    uint32_t which;      /* the number found */
    uint32_t around[12]; /* four words before it, itself, seven after (0 beyond the piece read) */
} RuntimeMemoryHit;
/* Words within `near` steps of one of values[0..count), at most 4 of them. Returns how many there are; the first `max` are in hits. */
size_t runtime_memory_search(const uint32_t *values, unsigned count, uint32_t near, RuntimeMemoryHit *hits, size_t max);
#endif

/* SPDX-License-Identifier: GPL-3.0-or-later
 * BB_HEAP_CHECK=1 (off by default): watches the game's own allocator (Metaphor) and the writes this port makes into its memory, to name
 * who broke a block. It repairs nothing. docs/mt/heap.md. */
#ifndef BB_RUNTIME_HEAP_CHECK_H
#define BB_RUNTIME_HEAP_CHECK_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Not 0 while the check runs: ask it before runtime_own_write. */
extern int runtime_heap_check_on;
/* Our own code (the renderer, a PS4 function) is about to write `size` bytes at `address`; `data` (may be NULL): what. `source` is a literal. */
void runtime_own_write(uintptr_t address, uint64_t size, const void *data, const char *source);
/* The same for memcpy, memset, memmove and unpacking that the game asked for: kept apart, there are far more of them. */
void runtime_own_copy(uintptr_t address, uint64_t size);
/* Once, with the image loaded and before the game's first instruction. */
void runtime_heap_check_start(uintptr_t image);
/* At a fault: what the check knows (no-op when off). `fault` is the address the access failed at. */
void runtime_heap_check_fault(uintptr_t fault);

/* The parts the test drives without a CPU: one call of the allocator's functions, as guest_cpu_wrap reports it. */
void runtime_heap_check_allocated(uint64_t *gpr, int returned, uint64_t keep[4]);
void runtime_heap_check_freed(uint64_t *gpr, int returned, uint64_t keep[4]);
int runtime_heap_check_test_start(void);
/* Prints the last calls that gave out or released [from, to) and our own writes over it (only while the check runs). */
void runtime_heap_check_history(uint64_t from, uint64_t to);
/* Broken blocks reported so far. */
unsigned runtime_heap_check_reports(void);
#ifdef __cplusplus
}
#endif
#endif

/* SPDX-License-Identifier: GPL-2.0-or-later
 * src/runtime_cpu.c is for Linux on x86-64. On macOS the thread tests run host entries only, which need no guest CPU:
 * these stand in for what src/runtime_thread.c calls of it. */
#include "runtime.h"
#include "guest_cpu.h"
#include <assert.h>
void guest_cpu_set_gs(void *base) { (void)base; }
void guest_cpu_thread_stack(void *top, size_t size) { (void)top; (void)size; }
void guest_cpu_thread_end(void) {}
void guest_cpu_abandon(void) {}
uint64_t guest_cpu_call(uintptr_t fn, unsigned count, const uint64_t *args) { (void)fn; (void)count; (void)args; assert(!"no guest CPU here"); return 0; }
void runtime_thread_dtors(void) {}

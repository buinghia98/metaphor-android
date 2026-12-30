// SPDX-License-Identifier: GPL-2.0-or-later
// Just enough of Linux for src/runtime_thread.c to compile into the thread tests on macOS (force-included there):
// macOS names only the calling thread.
#pragma once
#ifdef __APPLE__
#define _DARWIN_C_SOURCE 1
#include <pthread.h>
static inline int shim_setname(pthread_t thread, const char *name) { (void)thread; return pthread_setname_np(name); }
#define pthread_setname_np(thread, name) shim_setname(thread, name)
#endif

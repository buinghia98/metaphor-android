// SPDX-License-Identifier: GPL-2.0-or-later
// Just enough of Linux for cpu/guest_cpu_aot.cpp to compile into tests/test_fiber_aot.cpp on macOS (force-included there).
#pragma once
#ifdef __APPLE__
#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE 1
#include <pthread.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <unistd.h>
#define SYS_gettid 1
#define SYS_getcpu 2
static inline long shim_syscall(long, ...) { uint64_t id = 0; pthread_threadid_np(nullptr, &id); return long(id); }
#define syscall(...) shim_syscall(__VA_ARGS__)
static inline ssize_t process_vm_readv(pid_t, const iovec*, unsigned long, const iovec*, unsigned long, unsigned long) { return -1; }
static inline int shim_setname(pthread_t, const char*) { return 0; }
#define pthread_setname_np(thread, name) shim_setname(thread, name)
#endif

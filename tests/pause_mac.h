// SPDX-License-Identifier: GPL-2.0-or-later
// For tests/test_pause_clock.c on the Mac (-include): what runtime_kernel.c and runtime_mutex.c use of Linux. Nothing
// of it is called there but the timed lock.
#pragma once
#ifdef __APPLE__
#define _DARWIN_C_SOURCE 1
#define _XOPEN_SOURCE 700
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <sys/resource.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <time.h>
#include <unistd.h>
#define CLOCK_REALTIME_COARSE CLOCK_REALTIME
#define RUSAGE_THREAD RUSAGE_SELF
#define SYS_tgkill 0
#define syscall(...) (-1)
static inline ssize_t getrandom(void *p, size_t n, unsigned f) { (void)p; (void)n; (void)f; return -1; }
static inline ssize_t process_vm_readv(pid_t p, const struct iovec *a, unsigned long n, const struct iovec *b, unsigned long m, unsigned long f) {
    (void)p; (void)a; (void)n; (void)b; (void)m; (void)f; return -1;
}
static inline int pthread_mutex_timedlock(pthread_mutex_t *m, const struct timespec *end) {
    for (;;) {
        const int e = pthread_mutex_trylock(m);
        struct timespec now;
        if (e != EBUSY) return e;
        clock_gettime(CLOCK_REALTIME, &now);
        if (now.tv_sec > end->tv_sec || (now.tv_sec == end->tv_sec && now.tv_nsec >= end->tv_nsec)) return ETIMEDOUT;
        usleep(500);
    }
}
#endif

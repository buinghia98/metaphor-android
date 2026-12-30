// SPDX-License-Identifier: GPL-2.0-or-later
// For building runtime_sema.c's tests on the Mac (-include tests/sema_mac.h): it has no monotonic condition variables.
#include <pthread.h>
#include <time.h>
#ifdef __APPLE__
static inline int mono_timedwait(pthread_cond_t *c,pthread_mutex_t *m,const struct timespec *end) {
    struct timespec now,left;
    clock_gettime(CLOCK_MONOTONIC,&now);
    left.tv_sec=end->tv_sec-now.tv_sec; left.tv_nsec=end->tv_nsec-now.tv_nsec;
    if (left.tv_nsec<0) { left.tv_nsec+=1000000000; --left.tv_sec; }
    if (left.tv_sec<0) left.tv_sec=left.tv_nsec=0;
    return pthread_cond_timedwait_relative_np(c,m,&left);
}
#define pthread_condattr_setclock(a,c) 0
#define pthread_cond_timedwait mono_timedwait
#endif

// SPDX-License-Identifier: GPL-2.0-or-later
// The game's job queue as its program runs it (docs/mt/perf.md), on runtime_sema.c: how often the barrier job goes
// round without and with BB_JOB_BARRIER_SLEEP=1, and that every flush ends.
//   cc -std=gnu11 -O2 -Isrc -include tests/sema_mac.h tests/test_job_barrier.c src/runtime_sema.c
//      src/runtime_sema_fast.c -o /tmp/j && for f in 0 1; do for s in 0 1; do BB_FAST_SEMA=$f BB_JOB_BARRIER_SLEEP=$s /tmp/j; done; done
#define _GNU_SOURCE
#include "runtime.h"
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

uintptr_t runtime_sema_resolve(const char *name);
int runtime_wait_profiling(void) { return 0; }
void runtime_wait_note(int kind,uint64_t ns) { (void)kind; (void)ns; }
int runtime_thread_current_priority(void) { return 700; }
typedef int32_t (ABI *Create)(uint32_t *,const char *,uint32_t,int32_t,int32_t,const void *);
typedef int32_t (ABI *CountOp)(uint32_t,int32_t);
typedef int32_t (ABI *Wait)(uint32_t,int32_t,uint32_t *);
static Create create; static CountOp signal_; static Wait wait_;

#define SIZE 16
enum { WORK, BARRIER, STOP };
typedef struct { uint32_t count, empty; atomic_int shadow; pthread_mutex_t lock; int ring[SIZE], read, write; } Queue;
static Queue q;
static atomic_int done, ran;
static atomic_long rounds;

static void push(int job) { /* wait on Empty, put, signal Count: the program's order, its own count of Empty after each */
    wait_(q.empty,1,NULL); atomic_fetch_sub(&q.shadow,1);
    pthread_mutex_lock(&q.lock); q.ring[q.write++%SIZE]=job; pthread_mutex_unlock(&q.lock);
    signal_(q.count,1);
}
static void *worker(void *p) {
#ifdef __APPLE__
    pthread_setname_np("job_test");
#else
    pthread_setname_np(pthread_self(),"job_test");
#endif
    (void)p;
    for (;;) {
        wait_(q.count,1,NULL);
        pthread_mutex_lock(&q.lock); const int job=q.ring[q.read++%SIZE]; pthread_mutex_unlock(&q.lock);
        if (job==WORK) { usleep(2000); atomic_fetch_add(&ran,1); }
        else if (job==BARRIER) {
            if (atomic_load(&q.shadow)!=SIZE-1) { atomic_fetch_add(&rounds,1); push(BARRIER); }
            else atomic_store(&done,1);
        }
        signal_(q.empty,1); atomic_fetch_add(&q.shadow,1);
        if (job==STOP) return NULL;
    }
}
static uint64_t now_us(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t); return (uint64_t)t.tv_sec*1000000+t.tv_nsec/1000; }

int main(void) {
    alarm(60);
    if (!freopen("/dev/null","w",stderr)) return 2;
    create=(Create)runtime_sema_resolve("188x57JYp0g#p#J"); wait_=(Wait)runtime_sema_resolve("Zxa0VhQVTsk#p#J");
    signal_=(CountOp)runtime_sema_resolve("4czppHBiriw#p#J");
    create(&q.count,"gfdJobCountSema",1,0,SIZE,NULL);
    create(&q.empty,"gfdJobEmptySema",1,SIZE,SIZE,NULL);
    pthread_mutex_init(&q.lock,NULL);
    atomic_store(&q.shadow,SIZE);
    int failed=0;
    const int crews[]={1,3,5};
    for (unsigned c=0;c<3;++c) {
        const int n=crews[c];
        pthread_t t[8];
        for (int i=0;i<n;++i) pthread_create(&t[i],NULL,worker,NULL);
        atomic_store(&rounds,0); atomic_store(&ran,0);
        const int flushes=100, jobs=7;
        const uint64_t start=now_us();
        for (int f=0;f<flushes;++f) {
            atomic_store(&done,0);
            for (int j=0;j<jobs;++j) push(WORK);
            push(BARRIER);
            while (!atomic_load(&done)) usleep(50);
            if (atomic_load(&ran)!=(f+1)*jobs) failed=1;
        }
        const double ms=(now_us()-start)/1e3/flushes;
        printf("%d worker%s: %.2f ms a flush of %d jobs of 2 ms, barrier rounds a flush %.0f\n",n,n>1?"s":"",ms,jobs,
               (double)atomic_load(&rounds)/flushes);
        for (int i=0;i<n;++i) push(STOP);
        for (int i=0;i<n;++i) pthread_join(t[i],NULL);
    }
    printf(failed ? "FAILED\n" : "PASS\n");
    return failed;
}

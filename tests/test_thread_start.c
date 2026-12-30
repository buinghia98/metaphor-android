/* SPDX-License-Identifier: GPL-2.0-or-later
 * The order in which a new thread and its creator run (src/runtime_thread.c, create/wait_creator/wait_started). For a
 * title other than Bloodborne the creator goes on first and the thread starts BB_THREAD_START_GRACE_US after create has
 * returned; Bloodborne's create waits for the thread instead. Host entries are used: they go through the same create.
 * Each case is a process of its own, because the variables are read once.
 *   cc -std=c11 -Wall -Wextra -Werror -pthread -I. -Isrc [-include tests/mt/darwin_shim.h on macOS] \
 *      tests/test_thread_start.c src/runtime_thread.c src/runtime_cpu.c src/runtime_title.c -o out/thread-start-test */
#define _GNU_SOURCE
#include "runtime.h"
#include "runtime_title.h"
#include <assert.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* What runtime_thread.c takes from the rest of the runtime. */
void *runtime_low_map(size_t size, int prot) {
    void *p=mmap(NULL,size,prot,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    return p==MAP_FAILED ? NULL : p;
}
void runtime_thread_keys_cleanup(void) {}
void bbgpu_adpf_thread_named(const char *name) { (void)name; }

static uint64_t now_us(void) {
    struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t);
    return (uint64_t)t.tv_sec*1000000+(uint64_t)t.tv_nsec/1000;
}
static _Atomic uint64_t entered;
static _Atomic int job; /* the game's job state: 1 in progress (the creator), 2 done (the thread) */
static void *entry(void *argument) {
    atomic_store(&entered,now_us());
    atomic_store(&job,2);
    return argument;
}
typedef struct { uint64_t create_us, entry_after_us; int ran_at_return; } Run;
static Run run_one(void) {
    void *thread=NULL, *result=NULL;
    atomic_store(&entered,0); atomic_store(&job,0);
    const uint64_t start=now_us();
    assert(runtime_thread_spawn(&thread,entry,(void *)5,0,"test:order")==0);
    const uint64_t returned=now_us();
    const int ran=atomic_load(&entered)!=0;
    atomic_store(&job,1);
    assert(runtime_thread_join_spawned(thread,&result)==0 && result==(void *)5);
    return (Run){returned-start,atomic_load(&entered)-start,ran};
}

/* Metaphor: create returns without waiting, the thread starts the grace time later, the creator's write is first. */
static void metaphor_order(const char *serial,uint64_t grace) {
    runtime_title_select(serial);
    for (int i=0;i<20;++i) {
        const Run r=run_one();
        assert(!r.ran_at_return && r.create_us<grace && r.entry_after_us>=grace);
        assert(atomic_load(&job)==2); /* the thread's "done" is the last word */
    }
}
static void metaphor_long_grace(void) { setenv("BB_THREAD_START_GRACE_US","50000",1); metaphor_order("CUSA47038",50000); }
static void generic_long_grace(void) { setenv("BB_THREAD_START_GRACE_US","50000",1); metaphor_order(NULL,50000); }
static void metaphor_default_grace(void) {
    unsetenv("BB_THREAD_START_GRACE_US");
    runtime_title_select("CUSA47038");
    for (int i=0;i<200;++i) assert(run_one().entry_after_us>=200);
}
static void metaphor_no_grace(void) { /* 0 and below: every thread still starts and joins */
    setenv("BB_THREAD_START_GRACE_US","-5",1);
    runtime_title_select("CUSA47038");
    for (int i=0;i<200;++i) run_one();
}
static void metaphor_slow_thread(void) { /* create does not wait for a thread that is slow to start */
    setenv("BB_THREAD_START_DELAY_US","100000",1); setenv("BB_THREAD_DETACH_GRACE_US","1000000",1);
    runtime_title_select("CUSA47038");
    const Run r=run_one();
    assert(!r.ran_at_return && r.create_us<100000 && r.entry_after_us>=100000);
}
/* Bloodborne: create waits until the thread is about to run, and the start grace does not apply. */
static void bloodborne_waits(void) {
    setenv("BB_THREAD_START_DELAY_US","100000",1); setenv("BB_THREAD_DETACH_GRACE_US","1000000",1);
    setenv("BB_THREAD_START_GRACE_US","900000",1);
    runtime_title_select("CUSA03173");
    const Run r=run_one();
    assert(r.create_us>=100000 && r.entry_after_us>=100000 && r.entry_after_us<900000);
}
static void bloodborne_no_wait(void) { /* BB_THREAD_DETACH_GRACE_US=0 */
    setenv("BB_THREAD_START_DELAY_US","100000",1); setenv("BB_THREAD_DETACH_GRACE_US","0",1);
    runtime_title_select("CUSA03173");
    const Run r=run_one();
    assert(!r.ran_at_return && r.create_us<100000 && r.entry_after_us>=100000);
}

/* scePthreadDetach and scePthreadJoin, by the names the program imports. */
typedef int32_t (ABI *Join)(void *,void **);
typedef int32_t (ABI *Detach)(void *);
#define JOIN ((Join)(void *)runtime_thread_resolve("onNY9Byn-W8#p#J"))
#define DETACH ((Detach)(void *)runtime_thread_resolve("4qGrR6eoP9Y#p#J"))
#define ERR(n) ((int32_t)(UINT32_C(0x80020000)|(n)))
static void *spawn(void *(ABI *run)(void *),void *argument) {
    void *t=NULL;
    assert(runtime_thread_spawn(&t,run,argument,0,"test:join")==0);
    return t;
}
static void metaphor_detach(void) { /* detach does not let the thread run before the creator's next write */
    setenv("BB_THREAD_START_GRACE_US","50000",1); setenv("BB_THREAD_DETACH_GRACE_US","1000000",1);
    runtime_title_select("CUSA47038");
    atomic_store(&entered,0); atomic_store(&job,0);
    void *t=spawn(entry,NULL);
    assert(DETACH(t)==0 && !atomic_load(&entered));
    atomic_store(&job,1);
    assert(DETACH(t)==ERR(22) && JOIN(t,NULL)==ERR(22));
    while (atomic_load(&job)!=2) usleep(1000);
}
static void metaphor_joined(void) { /* a joined thread is gone: detach and join answer ESRCH */
    runtime_title_select("CUSA47038");
    void *result=NULL, *t=spawn(entry,(void *)7);
    assert(JOIN(t,&result)==0 && result==(void *)7);
    assert(DETACH(t)==ERR(3) && JOIN(t,NULL)==ERR(3));
}
static _Atomic int release_worker;
static void *ABI held(void *argument) { while (!atomic_load(&release_worker)) usleep(1000); return argument; }
static void *ABI joiner(void *target) { JOIN(target,NULL); return (void *)2; }
static void metaphor_cancel_join(void) { /* pthread_cancel ends a join; the other thread stays joinable */
    runtime_title_select("CUSA47038");
    void *worker=spawn(held,(void *)9), *waiting=spawn(joiner,worker), *result=NULL;
    usleep(50000);
    assert(DETACH(worker)==ERR(22)); /* being joined */
    assert(runtime_thread_cancel(waiting)==0);
    assert(JOIN(waiting,&result)==0 && result==(void *)1);
    atomic_store(&release_worker,1);
    assert(JOIN(worker,&result)==0 && result==(void *)9);
}
static void bloodborne_detach(void) { /* as before: detach waits for the thread's start (again, after create gave up) */
    setenv("BB_THREAD_START_DELAY_US","100000",1); setenv("BB_THREAD_DETACH_GRACE_US","60000",1);
    runtime_title_select("CUSA03173");
    atomic_store(&entered,0);
    void *t=spawn(entry,NULL);
    assert(!atomic_load(&entered));
    assert(DETACH(t)==0);
    usleep(5000);
    assert(atomic_load(&entered));
}

/* Stacks of threads that are gone are used again (BB_THREAD_RECLAIM): a long run must not make new ones for ever. */
static RuntimeThreadStats stats(void) { RuntimeThreadStats s; runtime_thread_stats(&s); return s; }
static void reclaim_joined(void) {
    runtime_title_select("CUSA47038");
    for (int i=0;i<300;++i) run_one();
    const RuntimeThreadStats s=stats();
    assert(s.joined==300 && s.reclaimed==300 && !s.unreclaimed);
    assert(s.stacks_made<=4 && s.stacks_reused>=2*299 && s.stacks_free==s.stacks_made);
}
static void reclaim_detached(void) {
    setenv("BB_THREAD_START_GRACE_US","0",1);
    runtime_title_select("CUSA47038");
    for (int i=0;i<300;++i) {
        atomic_store(&job,0);
        void *t=spawn(entry,NULL);
        assert(DETACH(t)==0);
        while (atomic_load(&job)!=2) usleep(100);
        if (i%50==49) usleep(20000);
    }
    RuntimeThreadStats s=stats();
    for (int i=0;i<200 && s.unreclaimed;++i) { usleep(10000); s=stats(); }
    assert(s.reclaimed==300 && !s.unreclaimed && s.stacks_made<300);
}
static void reclaim_keeps_joinable(void) { /* nobody joined: its stacks stay until someone does */
    runtime_title_select("CUSA47038");
    atomic_store(&job,0);
    void *t=spawn(entry,(void *)3), *result=NULL;
    while (atomic_load(&job)!=2) usleep(100);
    usleep(20000);
    assert(stats().unreclaimed==1 && !stats().reclaimed);
    assert(JOIN(t,&result)==0 && result==(void *)3);
    assert(!stats().unreclaimed && stats().reclaimed==1);
}
static void reclaim_off(void) {
    setenv("BB_THREAD_RECLAIM","0",1);
    runtime_title_select("CUSA47038");
    for (int i=0;i<20;++i) run_one();
    assert(!stats().reclaimed && !stats().stacks_reused);
}
int main(void) {
    static const struct { const char *name; void (*run)(void); } cases[]={
        {"Metaphor: creator first",metaphor_long_grace}, {"unknown title: creator first",generic_long_grace},
        {"Metaphor: default grace",metaphor_default_grace}, {"Metaphor: grace 0",metaphor_no_grace},
        {"Metaphor: slow thread",metaphor_slow_thread}, {"Bloodborne: create waits",bloodborne_waits},
        {"Bloodborne: wait off",bloodborne_no_wait},
        {"Metaphor: detach",metaphor_detach}, {"Metaphor: joined thread",metaphor_joined},
        {"Metaphor: cancelled join",metaphor_cancel_join}, {"Bloodborne: detach",bloodborne_detach},
        {"reclaim: joined",reclaim_joined}, {"reclaim: detached",reclaim_detached},
        {"reclaim: joinable kept",reclaim_keeps_joinable}, {"reclaim: off",reclaim_off},
    };
    int failed=0;
    for (size_t i=0;i<sizeof(cases)/sizeof(*cases);++i) {
        fflush(stdout);
        const pid_t child=fork();
        assert(child>=0);
        if (!child) { alarm(30); cases[i].run(); _exit(0); }
        int status=0;
        assert(waitpid(child,&status,0)==child);
        if (!WIFEXITED(status) || WEXITSTATUS(status)) { fprintf(stderr,"FAIL: %s\n",cases[i].name); failed=1; }
    }
    if (!failed) puts("PASS: thread start order");
    return failed;
}

/* Kernel semaphores on futexes (BB_FAST_SEMA=1; docs/mt/perf.md). The same answers as runtime_sema.c gives, with:
 * a lock of one word for each semaphore and none shared, a word on the waiter's own stack to sleep on (no condition
 * variable), only the granted waiters woken, and every wake after the lock is free.
 *
 * A semaphore's memory is never given back, only used again for another one, so a thread that comes late finds a lock
 * that is still a lock. An id is slot + 65536 * times the slot was used: the first ones are 1, 2, 3 as before. */
#define _GNU_SOURCE
#include "runtime.h"
#include "runtime_sema_fast.h"
#include "runtime_pause.h"
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#ifndef _WIN32
#ifdef __linux__
#include <linux/futex.h>
#include <sys/syscall.h>
#include <unistd.h>
#else
int __ulock_wait(uint32_t operation,void *addr,uint64_t value,uint32_t timeout_us); /* the Mac tests */
int __ulock_wake(uint32_t operation,void *addr,uint64_t value);
#endif
#define ERR(n) ((int32_t)(UINT32_C(0x80020000)|(n)))
#define SLOTS 65536u

int runtime_thread_current_priority(void); /* runtime_thread.c (the Mac tests have their own) */

uint64_t runtime_sema_clock(void) {
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC,&t)) { perror("clock_gettime"); exit(1); }
    return (uint64_t)t.tv_sec*1000000000+(uint64_t)t.tv_nsec;
}
int runtime_futex_wait(atomic_uint *word,uint32_t expect,uint64_t deadline) {
#ifdef __linux__
    struct timespec end={(time_t)(deadline/1000000000),(long)(deadline%1000000000)};
    /* WAIT_BITSET takes the deadline as it is, on the monotonic clock. */
    if (syscall(SYS_futex,word,FUTEX_WAIT_BITSET_PRIVATE,expect,deadline ? &end : NULL,NULL,FUTEX_BITSET_MATCH_ANY)==-1
        && errno==ETIMEDOUT) return ETIMEDOUT;
#else
    uint32_t us=0;
    if (deadline) {
        const uint64_t now=runtime_sema_clock();
        if (now>=deadline) return ETIMEDOUT;
        const uint64_t left=(deadline-now+999)/1000;
        us=left>1000000000 ? 1000000000 : (uint32_t)left;
    }
    __ulock_wait(1 /* compare and wait */,word,expect,us);
    if (deadline && runtime_sema_clock()>=deadline) return ETIMEDOUT;
#endif
    return 0;
}
void runtime_futex_wake(atomic_uint *word,int all) {
#ifdef __linux__
    syscall(SYS_futex,word,FUTEX_WAKE_PRIVATE,all ? INT32_MAX : 1,NULL,NULL,0);
#else
    __ulock_wake(1 | (all ? 0x100 : 0),word,0);
#endif
}
/* 0 free, 1 held, 2 held and someone may sleep. */
static void take(atomic_uint *l) {
    uint32_t c=0;
    if (atomic_compare_exchange_strong(l,&c,1)) return;
    if (c!=2) c=atomic_exchange(l,2);
    while (c) { runtime_futex_wait(l,2,0); c=atomic_exchange(l,2); }
}
static void give(atomic_uint *l) {
    if (atomic_exchange(l,0)==2) runtime_futex_wake(l,0);
}

typedef struct Waiter {
    int32_t need, result;
    int priority;
    int taken;          /* out of the queue: an answer is on its way (under the semaphore's lock) */
    atomic_uint ready;  /* the answer is there; the waiter's frame may go from then on */
    struct Waiter *next;
} Waiter;
typedef struct Sema {
    atomic_uint lock;
    uint32_t id, slot, uses, attr;
    int32_t count, initial, maximum;
    Waiter *first;
    struct Sema *free_next;
} Sema;
static _Atomic(Sema *) table[SLOTS];
static pthread_mutex_t registry_lock=PTHREAD_MUTEX_INITIALIZER; /* create and delete only */
static Sema *unused;
static uint32_t next_slot=1;
static atomic_size_t created, deleted, acquired, signaled, timed_out;

/* The semaphore with its lock held, or NULL. */
static Sema *enter(uint32_t id) {
    Sema *s=atomic_load_explicit(&table[id%SLOTS],memory_order_acquire);
    if (!s) return NULL;
    take(&s->lock);
    if (s->id==id) return s;
    give(&s->lock);
    return NULL;
}
/* Answers for waiters taken out of the queue (`list`, linked by next), after the lock is free. */
static void answer(Waiter *list) {
    while (list) {
        Waiter *next=list->next;
        atomic_uint *ready=&list->ready;
        atomic_store_explicit(ready,1,memory_order_release);
        runtime_futex_wake(ready,0);
        list=next;
    }
}
int32_t fast_sema_create(uint32_t *out,uint32_t attr,int32_t initial,int32_t maximum) {
    pthread_mutex_lock(&registry_lock);
    Sema *s=unused;
    if (s) unused=s->free_next;
    else if (next_slot<SLOTS && (s=calloc(1,sizeof(*s)))) s->slot=next_slot++;
    if (!s) { pthread_mutex_unlock(&registry_lock); return ERR(next_slot<SLOTS ? 12 : 28); }
    take(&s->lock);
    s->id=s->slot+SLOTS*(s->uses++); s->attr=attr; s->count=s->initial=initial; s->maximum=maximum; s->first=NULL;
    *out=s->id;
    give(&s->lock);
    atomic_store_explicit(&table[s->slot],s,memory_order_release);
    pthread_mutex_unlock(&registry_lock);
    atomic_fetch_add(&created,1);
    return 0;
}
int32_t fast_sema_wait(uint32_t id,int32_t need,uint32_t *timeout,int block) {
    Sema *s=enter(id);
    if (!s) return ERR(3);
    int32_t result;
    if (need<=0 || need>s->maximum) result=ERR(22);
    else if (s->count>=need) { s->count-=need; result=0; atomic_fetch_add(&acquired,1); }
    else if (!block) result=ERR(16);
    else if (timeout && !*timeout) { result=ERR(60); atomic_fetch_add(&timed_out,1); }
    else {
        Waiter w={.need=need};
        Waiter **p=&s->first;
        if (s->attr==2) {   /* by priority (the smaller number first), in order of arrival among equals */
            w.priority=runtime_thread_current_priority();
            while (*p && (*p)->priority<=w.priority) p=&(*p)->next;
        } else while (*p) p=&(*p)->next;
        w.next=*p; *p=&w;
        give(&s->lock);
        const int profile=runtime_wait_profiling();
        const uint64_t wait_start=profile ? runtime_wait_clock() : 0;
        const uint64_t deadline=timeout ? runtime_guest_clock()+(uint64_t)*timeout*1000 : 0; /* on the game's clock */
        uint64_t until=deadline;
        while (!atomic_load_explicit(&w.ready,memory_order_acquire)) {
            if (runtime_futex_wait(&w.ready,0,until ? runtime_host_time(until) : 0)!=ETIMEDOUT) continue;
            if (runtime_guest_clock()<until) continue; /* a pause fell into the wait */
            take(&s->lock); /* (never freed: a lock even if the semaphore was deleted meanwhile) */
            if (!w.taken) {
                Waiter **at=&s->first;
                while (*at!=&w) at=&(*at)->next;
                *at=w.next; w.result=ERR(60); w.taken=1;
                atomic_fetch_add(&timed_out,1);
                atomic_store_explicit(&w.ready,1,memory_order_relaxed);
            }
            give(&s->lock);
            until=0; /* taken by another: its answer comes */
        }
        if (profile) runtime_wait_note(2,runtime_wait_clock()-wait_start);
        if (!w.result) atomic_fetch_add(&acquired,1);
        if (timeout) {
            const uint64_t now=runtime_guest_clock();
            *timeout=w.result ? 0 : (uint32_t)(now>=deadline ? 0 : (deadline-now)/1000);
        }
        return w.result;
    }
    give(&s->lock);
    return result;
}
int32_t fast_sema_signal(uint32_t id,int32_t count) {
    Sema *s=enter(id);
    if (!s) return ERR(3);
    if (count<=0 || count>s->maximum-s->count) { give(&s->lock); return ERR(22); }
    s->count+=count;
    atomic_fetch_add_explicit(&signaled,1,memory_order_relaxed);
    Waiter *woken=NULL, **tail=&woken, **p=&s->first;
    while (*p) {
        Waiter *w=*p;
        if (w->need>s->count) { p=&w->next; continue; }
        s->count-=w->need; *p=w->next; w->taken=1; w->result=0;
        w->next=NULL; *tail=w; tail=&w->next;
    }
    give(&s->lock);
    answer(woken);
    return 0;
}
/* Every waiter out of the queue with `result`. */
static Waiter *take_all(Sema *s,int32_t result,int32_t *count) {
    Waiter *list=s->first;
    s->first=NULL;
    for (Waiter *w=list;w;w=w->next) { w->taken=1; w->result=result; if (count) ++*count; }
    return list;
}
int32_t fast_sema_cancel(uint32_t id,int32_t count,int32_t *waiters) {
    Sema *s=enter(id);
    if (!s) return ERR(3);
    if (count>s->maximum) { give(&s->lock); return ERR(22); }
    int32_t n=0;
    Waiter *list=take_all(s,ERR(85),&n);
    if (waiters) *waiters=n;
    s->count=count<0 ? s->initial : count;
    give(&s->lock);
    answer(list);
    return 0;
}
int32_t fast_sema_delete(uint32_t id) {
    pthread_mutex_lock(&registry_lock);
    Sema *s=enter(id);
    if (!s) { pthread_mutex_unlock(&registry_lock); return ERR(3); }
    atomic_store_explicit(&table[s->slot],NULL,memory_order_release);
    Waiter *list=take_all(s,ERR(13),NULL);
    s->id=0;
    give(&s->lock);
    s->free_next=unused; unused=s;
    pthread_mutex_unlock(&registry_lock);
    atomic_fetch_add(&deleted,1);
    answer(list);
    return 0;
}
int fast_sema_peek(uint32_t id,int32_t *count,int32_t *maximum,unsigned *waiters) {
    Sema *s=enter(id);
    if (!s) return 0;
    if (count) *count=s->count;
    if (maximum) *maximum=s->maximum;
    if (waiters) {
        unsigned n=0;
        for (Waiter *w=s->first;w;w=w->next) ++n;
        *waiters=n;
    }
    give(&s->lock);
    return 1;
}
void fast_sema_report(void) {
    printf("Runtime: semaphores (futex) created=%zu, deleted=%zu, acquired=%zu, signals=%zu, timeouts=%zu\n",
           atomic_load(&created),atomic_load(&deleted),atomic_load(&acquired),atomic_load(&signaled),
           atomic_load(&timed_out));
}
#endif

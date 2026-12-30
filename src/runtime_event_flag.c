/* Kernel event flags (sceKernel*EventFlag): 64 bits that threads set, clear and wait for.
 * Behaviour follows shadPS4's core/libraries/kernel/threads/event_flag.cpp (Copyright shadPS4
 * Emulator Project, GPL-2.0-or-later), with two differences, both noted at the code: a woken waiter
 * leaves the queue at once, and the priority queue serves the smaller number (higher priority) first.
 * Handles are small numbers, so a use after delete answers ESRCH instead of touching freed memory. */
#include "runtime.h"
#include "runtime_pause.h"
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#define ERR(n) ((int32_t)(UINT32_C(0x80020000)|(n)))
enum { ATTR_FIFO=0x01, ATTR_PRIO=0x02, ATTR_SINGLE=0x10, ATTR_MULTI=0x20 };
enum { WAIT_AND=0x01, WAIT_OR=0x02, CLEAR_ALL=0x10, CLEAR_PAT=0x20 };
typedef struct Waiter {
    uint64_t bits, result;
    uint32_t mode;
    int priority, done;
    int32_t status;
    pthread_cond_t wake;
    struct Waiter *next;
} Waiter;
typedef struct Flag {
    uint64_t id, bits;
    int multi, by_priority, deleted;
    unsigned active;
    Waiter *first;
    struct Flag *next;
} Flag;
static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;
static Flag *flags;
static uint64_t next_id=1;

int runtime_thread_current_priority(void); /* runtime_thread.c (the Mac test has its own) */

static Flag *find(uint64_t id) {
    for (Flag *f=flags;f;f=f->next) if (f->id==id) return f;
    return NULL;
}
static uint64_t now_ns(void) {
    return runtime_guest_clock();
}
static void cond_setup(pthread_cond_t *c) {
#ifdef __APPLE__
    pthread_cond_init(c,NULL);
#else
    pthread_condattr_t a;
    pthread_condattr_init(&a);
    pthread_condattr_setclock(&a,CLOCK_MONOTONIC);
    pthread_cond_init(c,&a);
    pthread_condattr_destroy(&a);
#endif
}
/* 0, or ETIMEDOUT once the deadline has passed, on the game's clock. */
static int cond_until(pthread_cond_t *c,uint64_t deadline) {
    const uint64_t now=now_ns();
    if (now>=deadline) return ETIMEDOUT;
#ifdef __APPLE__
    const uint64_t left=deadline-now;
    struct timespec t={(time_t)(left/1000000000),(long)(left%1000000000)};
    const int e=pthread_cond_timedwait_relative_np(c,&lock,&t);
#else
    const uint64_t host=runtime_host_time(deadline);
    struct timespec t={(time_t)(host/1000000000),(long)(host%1000000000)};
    const int e=pthread_cond_timedwait(c,&lock,&t);
#endif
    return e==ETIMEDOUT && now_ns()<deadline ? 0 : e; /* a pause fell into the wait: the caller looks and waits on */
}
static int mode_valid(uint32_t mode) {
    const uint32_t wait=mode&0xf, clear=mode&0xf0;
    return !(mode&~0xffu) && (wait==WAIT_AND || wait==WAIT_OR) && (!clear || clear==CLEAR_ALL || clear==CLEAR_PAT);
}
static int met(uint64_t have,uint64_t want,uint32_t mode) {
    return (mode&0xf)==WAIT_AND ? (have&want)==want : (have&want)!=0;
}
static void clear_for(Flag *f,uint64_t want,uint32_t mode) {
    if ((mode&0xf0)==CLEAR_ALL) f->bits=0;
    else if ((mode&0xf0)==CLEAR_PAT) f->bits&=~want;
}
static void release_waiter(Waiter *w,int32_t status,uint64_t result) {
    w->status=status; w->result=result; w->done=1;
    pthread_cond_signal(&w->wake);
}

static ABI int32_t flag_create(uint64_t *out,const char *name,uint32_t attr,uint64_t initial,const void *options) {
    const uint32_t queue=attr&0xf, threads=attr&0xf0;
    if (!out || !name || options || (attr&~0xffu) || queue>ATTR_PRIO ||
        (threads && threads!=ATTR_SINGLE && threads!=ATTR_MULTI)) return ERR(EINVAL);
    if (strlen(name)>=32) return ERR(63); /* ENAMETOOLONG */
    Flag *f=calloc(1,sizeof(*f));
    if (!f) return ERR(12);
    f->bits=initial; f->multi=threads==ATTR_MULTI; f->by_priority=queue==ATTR_PRIO;
    pthread_mutex_lock(&lock);
    f->id=next_id++; f->next=flags; flags=f; *out=f->id;
    pthread_mutex_unlock(&lock);
    return 0;
}
static ABI int32_t flag_delete(uint64_t id) {
    pthread_mutex_lock(&lock);
    Flag **p=&flags;
    while (*p && (*p)->id!=id) p=&(*p)->next;
    Flag *f=*p;
    if (!f) { pthread_mutex_unlock(&lock); return ERR(3); }
    *p=f->next; f->deleted=1;
    while (f->first) {
        Waiter *w=f->first; f->first=w->next;
        release_waiter(w,ERR(13),f->bits); /* EACCES */
    }
    if (!f->active) free(f);
    pthread_mutex_unlock(&lock);
    return 0;
}
static ABI int32_t flag_set(uint64_t id,uint64_t bits) {
    pthread_mutex_lock(&lock);
    Flag *f=find(id);
    if (!f) { pthread_mutex_unlock(&lock); return ERR(3); }
    f->bits|=bits;
    Waiter **p=&f->first;
    while (*p) {
        Waiter *w=*p;
        if (!met(f->bits,w->bits,w->mode)) { p=&w->next; continue; }
        const uint64_t seen=f->bits;
        clear_for(f,w->bits,w->mode);
        *p=w->next; /* out of the queue now: a second set before it runs must not clear for it again */
        release_waiter(w,0,seen);
    }
    pthread_mutex_unlock(&lock);
    return 0;
}
/* The bits that stay are the ones set in `keep`. */
static ABI int32_t flag_clear(uint64_t id,uint64_t keep) {
    pthread_mutex_lock(&lock);
    Flag *f=find(id);
    if (f) f->bits&=keep;
    pthread_mutex_unlock(&lock);
    return f ? 0 : ERR(3);
}
static ABI int32_t flag_cancel(uint64_t id,uint64_t pattern,int32_t *waiting) {
    pthread_mutex_lock(&lock);
    Flag *f=find(id);
    if (!f) { pthread_mutex_unlock(&lock); return ERR(3); }
    int32_t n=0;
    f->bits=pattern;
    while (f->first) {
        Waiter *w=f->first; f->first=w->next; ++n;
        release_waiter(w,ERR(85),pattern); /* ECANCELED */
    }
    if (waiting) *waiting=n;
    pthread_mutex_unlock(&lock);
    return 0;
}
/* block 0: poll. timeout (microseconds) NULL: for ever; on return it holds the time left. */
static int32_t wait_bits(uint64_t id,uint64_t bits,uint32_t mode,uint64_t *result,uint32_t *timeout,int block) {
    pthread_mutex_lock(&lock);
    Flag *f=find(id);
    int32_t status=0;
    if (!f) status=ERR(3);
    else if (!bits || !mode_valid(mode)) status=ERR(EINVAL);
    else if (!f->multi && f->first) status=ERR(1); /* EPERM: one waiter only */
    else if (met(f->bits,bits,mode)) {
        if (result) *result=f->bits;
        clear_for(f,bits,mode);
    } else if (!block || (timeout && !*timeout)) {
        if (result) *result=f->bits;
        status=block ? ERR(60) : ERR(16); /* ETIMEDOUT : EBUSY */
    } else {
        Waiter w={.bits=bits,.mode=mode};
        cond_setup(&w.wake);
        Waiter **p=&f->first;
        if (f->by_priority) {
            w.priority=runtime_thread_current_priority();
            while (*p && (*p)->priority<=w.priority) p=&(*p)->next;
        } else while (*p) p=&(*p)->next;
        w.next=*p; *p=&w;
        ++f->active;
        const uint64_t deadline=timeout ? now_ns()+(uint64_t)*timeout*1000 : 0;
        while (!w.done) {
            if (!timeout) pthread_cond_wait(&w.wake,&lock);
            else if (cond_until(&w.wake,deadline)==ETIMEDOUT && !w.done) {
                for (p=&f->first;*p!=&w;p=&(*p)->next) {}
                *p=w.next;
                w.status=ERR(60); w.result=f->bits; w.done=1;
            }
        }
        status=w.status;
        if (result) *result=w.result;
        if (timeout) {
            const uint64_t now=now_ns();
            *timeout=status==ERR(60) || now>=deadline ? 0 : (uint32_t)((deadline-now)/1000);
        }
        pthread_cond_destroy(&w.wake);
        if (!--f->active && f->deleted) free(f);
    }
    pthread_mutex_unlock(&lock);
    return status;
}
static ABI int32_t flag_wait(uint64_t id,uint64_t bits,uint32_t mode,uint64_t *result,uint32_t *timeout) {
    return wait_bits(id,bits,mode,result,timeout,1);
}
static ABI int32_t flag_poll(uint64_t id,uint64_t bits,uint32_t mode,uint64_t *result) {
    return wait_bits(id,bits,mode,result,NULL,0);
}

static const RuntimeExport exports[]={
    {"sceKernelCreateEventFlag",flag_create}, {"sceKernelDeleteEventFlag",flag_delete},
    {"sceKernelSetEventFlag",flag_set}, {"sceKernelClearEventFlag",flag_clear},
    {"sceKernelPollEventFlag",flag_poll}, {"sceKernelWaitEventFlag",flag_wait},
    {"sceKernelCancelEventFlag",flag_cancel},
};
uintptr_t runtime_event_flag_resolve(const char *nid) { return RUNTIME_LOOKUP(exports,nid); }
#else
uintptr_t runtime_event_flag_resolve(const char *nid) { (void)nid; return 0; }
#endif

/* Kernel semaphores: 32-bit IDs, counted tokens and FIFO waiters.
 * Priority-ordered semaphores are approximated by FIFO order. */
#define _GNU_SOURCE
#include "runtime.h"
#include "runtime_pause.h"
#include "runtime_sema_fast.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <pthread.h>
#include <errno.h>
#include <time.h>
#define ERR(n) ((int32_t)(UINT32_C(0x80020000)|(n)))
typedef struct Waiter {
    int32_t need, result;
    int done;
    pthread_cond_t event;
    struct Waiter *next;
} Waiter;
typedef struct Sema {
    uint32_t id, attr;
    int32_t count, initial, maximum;
    unsigned active;
    int deleted;
    Waiter *first;
    struct Sema *next;
} Sema;
static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;
static Sema *registry;
static uint32_t next_id=1;
static size_t created, deleted, acquired, signaled, timed_out;
static Sema *find(uint32_t id) {
    for (Sema *s=registry;s;s=s->next) if (s->id==id) return s;
    return NULL;
}
static void host_check(int e) {
    if (e) { fprintf(stderr,"STOP: semaphore host error %d\n",e); exit(21); }
}
static uint64_t now_ns(void) {
    return runtime_guest_clock();
}
static int32_t old_create(uint32_t *out,const char *name,uint32_t attr,
                          int32_t initial,int32_t maximum,const void *options) {
    if (!out || !name || attr>2 || initial<0 || maximum<=0 || initial>maximum) return ERR(22);
    if (options) fputs("Runtime: semaphore options are not read\n",stderr); /* shadPS4 ignores them too */
    Sema *s=calloc(1,sizeof(*s));
    if (!s) return ERR(12);
    pthread_mutex_lock(&lock);
    if (next_id==UINT32_MAX) { pthread_mutex_unlock(&lock); free(s); return ERR(28); }
    s->id=next_id++; s->attr=attr; s->count=s->initial=initial; s->maximum=maximum;
    s->next=registry; registry=s; *out=s->id; ++created;
    printf("Runtime: semaphore id=%u, attr=%u, initial=%d, max=%d\n",s->id,attr,initial,maximum);
    pthread_mutex_unlock(&lock);
    return 0;
}
static int32_t wait_count(uint32_t id,int32_t need,uint32_t *timeout,int block) {
    pthread_mutex_lock(&lock);
    Sema *s=find(id);
    int32_t result=0;
    if (!s) result=ERR(3);
    else if (need<=0 || need>s->maximum) result=ERR(22);
    else if (s->count>=need) { s->count-=need; ++acquired; }
    else if (!block) result=ERR(16);
    else if (timeout && !*timeout) { result=ERR(60); ++timed_out; }
    else {
        /* Priority-ordered semaphores (attr 2) are served FIFO: there is no
           PS4 priority scheduler, host threads run at equal priority. */
        if (getenv("BB_TRACE_SEMA")) fprintf(stderr,"Runtime: blocking wait on semaphore %u (need %d, count %d)\n",id,need,s->count); /* deadlock diagnosis */
        Waiter w={.need=need};
        pthread_condattr_t attr;
        host_check(pthread_condattr_init(&attr));
        host_check(pthread_condattr_setclock(&attr,CLOCK_MONOTONIC));
        host_check(pthread_cond_init(&w.event,&attr));
        host_check(pthread_condattr_destroy(&attr));
        Waiter **tail=&s->first;
        while (*tail) tail=&(*tail)->next;
        *tail=&w; ++s->active;
        const int profile=runtime_wait_profiling();
        const uint64_t wait_start=profile ? runtime_wait_clock() : 0;
        uint64_t deadline=timeout ? now_ns()+(uint64_t)*timeout*1000 : 0;
        while (!w.done) {
            const uint64_t host=runtime_host_time(deadline);
            struct timespec end={.tv_sec=(time_t)(host/1000000000),.tv_nsec=(long)(host%1000000000)};
            int e=timeout ? pthread_cond_timedwait(&w.event,&lock,&end) : pthread_cond_wait(&w.event,&lock);
            if (e==ETIMEDOUT && !w.done && now_ns()<deadline) continue; /* a pause fell into the wait */
            if (e==ETIMEDOUT && !w.done) {
                Waiter **p=&s->first;
                while (*p!=&w) p=&(*p)->next;
                *p=w.next; w.result=ERR(60); w.done=1; ++timed_out;
            } else if (e!=ETIMEDOUT) host_check(e);
        }
        if (profile) runtime_wait_note(2,runtime_wait_clock()-wait_start);
        result=w.result;
        if (!result) ++acquired;
        if (timeout) {
            uint64_t now=now_ns();
            *timeout=result ? 0 : (uint32_t)(now>=deadline ? 0 : (deadline-now)/1000);
        }
        host_check(pthread_cond_destroy(&w.event));
        if (!--s->active && s->deleted) free(s);
    }
    pthread_mutex_unlock(&lock);
    return result;
}
static int32_t old_signal(uint32_t id,int32_t count) {
    pthread_mutex_lock(&lock);
    Sema *s=find(id);
    int32_t result=0;
    if (!s) result=ERR(3);
    else if (count<=0 || count>s->maximum-s->count) result=ERR(22);
    else {
        s->count+=count; ++signaled;
        Waiter **p=&s->first;
        while (*p) {
            Waiter *w=*p;
            if (w->need>s->count) { p=&w->next; continue; }
            s->count-=w->need; *p=w->next; w->done=1;
            host_check(pthread_cond_signal(&w->event));
        }
    }
    pthread_mutex_unlock(&lock);
    return result;
}
static int32_t wake_all(Sema *s,int32_t result) {
    int32_t count=0;
    while (s->first) {
        Waiter *w=s->first; s->first=w->next;
        w->result=result; w->done=1; ++count;
        host_check(pthread_cond_signal(&w->event));
    }
    return count;
}
static int32_t old_cancel(uint32_t id,int32_t count,int32_t *waiters) {
    pthread_mutex_lock(&lock);
    Sema *s=find(id);
    int32_t result=0;
    if (!s) result=ERR(3);
    else if (count>s->maximum) result=ERR(22);
    else {
        int32_t n=wake_all(s,ERR(85));
        if (waiters) *waiters=n;
        s->count=count<0 ? s->initial : count;
    }
    pthread_mutex_unlock(&lock);
    return result;
}
static int32_t old_delete(uint32_t id) {
    pthread_mutex_lock(&lock);
    Sema **p=&registry;
    while (*p && (*p)->id!=id) p=&(*p)->next;
    if (!*p) { pthread_mutex_unlock(&lock); return ERR(3); }
    Sema *s=*p; *p=s->next; s->deleted=1; ++deleted;
    wake_all(s,ERR(13));
    if (!s->active) free(s);
    pthread_mutex_unlock(&lock);
    return 0;
}
/* BB_FAST_SEMA=1 (off): runtime_sema_fast.c in place of the code above. Read at the first call. */
static int fast(void) {
    static int on=-1;
    if (on<0) { const char *e=getenv("BB_FAST_SEMA"); on=e && *e=='1'; }
    return on;
}
static int peek(uint32_t id,int32_t *count,int32_t *maximum,unsigned *waiters) {
    if (fast()) return fast_sema_peek(id,count,maximum,waiters);
    pthread_mutex_lock(&lock);
    Sema *s=find(id);
    if (s) {
        if (count) *count=s->count;
        if (maximum) *maximum=s->maximum;
        if (waiters) { unsigned n=0; for (Waiter *w=s->first;w;w=w->next) ++n; *waiters=n; }
    }
    pthread_mutex_unlock(&lock);
    return s!=NULL;
}
/* Read-only test/diagnostic snapshot, not exposed to guest code. */
unsigned runtime_sema_waiters(uint32_t id) {
    unsigned n=0;
    return peek(id,NULL,NULL,&n) ? n : 0;
}

/* ---- The game's job system (docs/mt/perf.md). Each of its queues has a "Count" and then an "Empty" semaphore. A
 * "barrier" job takes a slot (waits on Empty) and puts itself back while other jobs of the queue still run, so the
 * queue's workers (threads "job_...") go round through both semaphores at full speed. ---- */
#define QUEUES 16
static struct Queue { uint32_t count, empty; atomic_int held; } queues[QUEUES];
static atomic_int queue_count;
static atomic_uint job_events;   /* rises with every signal of a queue's semaphore */
static atomic_int sleepers;
static atomic_size_t slept, slept_ns;
static __thread int my_queue=-1, holding=-1;

static int job_worker(void) {
    static __thread int known;
    if (!known) {
        char name[32]="";
        pthread_getname_np(pthread_self(),name,sizeof(name));
        known=strncmp(name,"job_",4) ? 1 : 2;
    }
    return known==2;
}
/* BB_JOB_BARRIER_SLEEP=1 (off). Before the barrier takes its slot: nothing waits to be taken up and other jobs of the
 * queue still run, so there is nothing for this worker to do. It sleeps until a semaphore of a queue is signalled (a job
 * ended, or one was added), 1 ms at most. A wait that begins later changes no result, whatever this takes for true. */
static atomic_int sleep_live=-1; /* job_barrier_sleep of graphics.state while the game runs; -1: as started */
void runtime_sema_barrier_sleep(int on) { atomic_store(&sleep_live,on); }
static int sleep_on(void) {
    static int on=-1;
    const int live=atomic_load_explicit(&sleep_live,memory_order_relaxed);
    if (live>=0) return live;
    if (on<0) { const char *e=getenv("BB_JOB_BARRIER_SLEEP"); on=e && *e=='1'; }
    return on;
}
static void barrier_sleep(struct Queue *q) {
    const uint64_t start=runtime_sema_clock(), end=start+1000000;
    int did=0;
    atomic_fetch_add(&sleepers,1);
    for (;;) {
        const uint32_t seen=atomic_load(&job_events);
        int32_t queued=0, vacant=0, size=0;
        if (!peek(q->count,&queued,NULL,NULL) || !peek(q->empty,&vacant,&size,NULL)) break;
        /* Slots out, less this job's own and those of jobs that are already done but for giving theirs back. */
        const int others=size-vacant-1-atomic_load(&q->held);
        if (queued>0 || others<=0 || runtime_sema_clock()>=end) break;
        did=1;
        runtime_futex_wait(&job_events,seen,end);
    }
    atomic_fetch_sub(&sleepers,1);
    if (did) { atomic_fetch_add(&slept,1); atomic_fetch_add(&slept_ns,runtime_sema_clock()-start); }
}

/* ---- BB_SEMA_STATS=1: every 5 s a line for each busy semaphore. ---- */
#define COUNTED 1024
static struct Counted {
    char name[32];
    atomic_size_t signals, wakes, waits, blocked, by_workers;
} counted[COUNTED];
static int stats_on(void) {
    static int on=-1;
    if (on<0) { const char *e=getenv("BB_SEMA_STATS"); on=e && *e=='1'; }
    return on;
}
static void stats_report(void) {
    static atomic_ullong last;
    const uint64_t now=runtime_sema_clock();
    unsigned long long before=atomic_load(&last);
    if (!before) { atomic_compare_exchange_strong(&last,&before,now); return; }
    if (now-before<5000000000u || !atomic_compare_exchange_strong(&last,&before,now)) return;
    const double s=(double)(now-before)/1e9;
    for (unsigned i=0;i<COUNTED;++i) {
        struct Counted *c=&counted[i];
        const size_t signals=atomic_exchange(&c->signals,0), wakes=atomic_exchange(&c->wakes,0),
            waits=atomic_exchange(&c->waits,0), blocked=atomic_exchange(&c->blocked,0),
            workers=atomic_exchange(&c->by_workers,0);
        if (signals+waits>=500)
            printf("SemaStats: %s id %u, a second: %.0f signals (%.0f with a waiter), %.0f waits (%.0f had to wait), "
                   "%.0f by job workers\n",c->name,i,signals/s,wakes/s,waits/s,blocked/s,workers/s);
    }
    const size_t n=atomic_exchange(&slept,0), ns=atomic_exchange(&slept_ns,0);
    if (n) printf("SemaStats: job barrier slept %.0f times a second, %.1f ms a second\n",n/s,ns/1e6/s);
    fflush(stdout);
}

static ABI int32_t sem_create(uint32_t *out,const char *name,uint32_t attr,
                              int32_t initial,int32_t maximum,const void *options) {
    int32_t result;
    if (!fast()) result=old_create(out,name,attr,initial,maximum,options);
    else if (!out || !name || attr>2 || initial<0 || maximum<=0 || initial>maximum) result=ERR(22);
    else {
        if (options) fputs("Runtime: semaphore options are not read\n",stderr);
        result=fast_sema_create(out,attr,initial,maximum);
        if (!result) printf("Runtime: semaphore id=%u, attr=%u, initial=%d, max=%d\n",*out,attr,initial,maximum);
    }
    if (result) return result;
    snprintf(counted[*out%COUNTED].name,sizeof(counted[0].name),"%s",name);
    const int n=atomic_load(&queue_count);
    if (n<QUEUES && !strcmp(name,"gfdJobCountSema")) queues[n].count=*out;
    else if (n<QUEUES && !strcmp(name,"gfdJobEmptySema") && queues[n].count && *out==queues[n].count+1) {
        queues[n].empty=*out;
        atomic_store(&queue_count,n+1);
    }
    return 0;
}
static int32_t front_wait(uint32_t id,int32_t need,uint32_t *timeout,int block) {
    int taking=-1;
    const int n=atomic_load_explicit(&queue_count,memory_order_acquire);
    if (n && block && job_worker()) {
        for (int q=0;q<n;++q) if (queues[q].count==id) my_queue=q;
        if (my_queue>=0 && queues[my_queue].empty==id) {
            taking=my_queue;
            if (sleep_on()) barrier_sleep(&queues[taking]);
        }
    }
    if (stats_on()) {
        struct Counted *c=&counted[id%COUNTED];
        int32_t count=0;
        atomic_fetch_add_explicit(&c->waits,1,memory_order_relaxed);
        if (job_worker()) atomic_fetch_add_explicit(&c->by_workers,1,memory_order_relaxed);
        if (block && peek(id,&count,NULL,NULL) && count<need) atomic_fetch_add_explicit(&c->blocked,1,memory_order_relaxed);
    }
    const int32_t result=fast() ? fast_sema_wait(id,need,timeout,block) : wait_count(id,need,timeout,block);
    if (!result && taking>=0 && holding<0) { holding=taking; atomic_fetch_add(&queues[taking].held,1); }
    return result;
}
static ABI int32_t sem_wait(uint32_t id,int32_t need,uint32_t *timeout) { return front_wait(id,need,timeout,1); }
static ABI int32_t sem_poll(uint32_t id,int32_t need) { return front_wait(id,need,NULL,0); }
static ABI int32_t sem_signal(uint32_t id,int32_t count) {
    if (stats_on()) {
        struct Counted *c=&counted[id%COUNTED];
        unsigned waiting=0;
        atomic_fetch_add_explicit(&c->signals,1,memory_order_relaxed);
        if (peek(id,NULL,NULL,&waiting) && waiting) atomic_fetch_add_explicit(&c->wakes,1,memory_order_relaxed);
        stats_report();
    }
    const int32_t result=fast() ? fast_sema_signal(id,count) : old_signal(id,count);
    const int n=atomic_load_explicit(&queue_count,memory_order_acquire);
    for (int q=0;q<n;++q) {
        if (queues[q].count!=id && queues[q].empty!=id) continue;
        if (queues[q].empty==id && holding==q) { holding=-1; atomic_fetch_sub(&queues[q].held,1); }
        atomic_fetch_add(&job_events,1);
        if (atomic_load(&sleepers)) runtime_futex_wake(&job_events,1);
    }
    return result;
}
static ABI int32_t sem_cancel(uint32_t id,int32_t count,int32_t *waiters) {
    return fast() ? fast_sema_cancel(id,count,waiters) : old_cancel(id,count,waiters);
}
static ABI int32_t sem_delete(uint32_t id) {
    return fast() ? fast_sema_delete(id) : old_delete(id);
}
uintptr_t runtime_sema_resolve(const char *name) {
    if (!strcmp(name,"188x57JYp0g#p#J")) return (uintptr_t)sem_create;
    if (!strcmp(name,"Zxa0VhQVTsk#p#J")) return (uintptr_t)sem_wait;
    if (!strcmp(name,"4czppHBiriw#p#J")) return (uintptr_t)sem_signal;
    if (!strcmp(name,"12wOHk8ywb0#p#J")) return (uintptr_t)sem_poll;
    if (!strcmp(name,"4DM06U2BNEY#p#J")) return (uintptr_t)sem_cancel;
    if (!strcmp(name,"R1Jvn8bSCW8#p#J")) return (uintptr_t)sem_delete;
    return 0;
}
void runtime_sema_report(void) {
    if (fast()) { fast_sema_report(); return; }
    pthread_mutex_lock(&lock);
    printf("Runtime: semaphores created=%zu, deleted=%zu, acquired=%zu, signals=%zu, timeouts=%zu\n",
           created,deleted,acquired,signaled,timed_out);
    pthread_mutex_unlock(&lock);
}
#else
uintptr_t runtime_sema_resolve(const char *name) { (void)name; return 0; }
void runtime_sema_report(void) { puts("Runtime: Windows semaphore backend not implemented"); }
unsigned runtime_sema_waiters(uint32_t id) { (void)id; return 0; }
#endif

// SPDX-License-Identifier: GPL-2.0-or-later
// Kernel semaphores, the two ways (runtime_sema.c and, with BB_FAST_SEMA=1, runtime_sema_fast.c): the same answers, and
// the time each takes. Build (Mac or Linux), then run with BB_FAST_SEMA=0 and =1:
//   cc -std=gnu11 -O2 -Isrc -include tests/sema_mac.h tests/test_sema_stress.c src/runtime_sema.c
//      src/runtime_sema_fast.c -o /tmp/s && BB_FAST_SEMA=0 /tmp/s && BB_FAST_SEMA=1 /tmp/s
// The "same:" lines of the two runs must be equal.
#define _GNU_SOURCE
#include "runtime.h"
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

uintptr_t runtime_sema_resolve(const char *name);
unsigned runtime_sema_waiters(uint32_t id);
/* What the semaphores ask of the rest of the runtime. */
int runtime_wait_profiling(void) { return 0; }
void runtime_wait_note(int kind,uint64_t ns) { (void)kind; (void)ns; }
static __thread int priority=700;
int runtime_thread_current_priority(void) { return priority; }

typedef int32_t (ABI *Create)(uint32_t *,const char *,uint32_t,int32_t,int32_t,const void *);
typedef int32_t (ABI *CountOp)(uint32_t,int32_t);
typedef int32_t (ABI *Wait)(uint32_t,int32_t,uint32_t *);
typedef int32_t (ABI *Delete)(uint32_t);
typedef int32_t (ABI *Cancel)(uint32_t,int32_t,int32_t *);
static Create create; static CountOp signal_, poll_; static Wait wait_; static Delete destroy; static Cancel cancel;

static int failures;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n",__LINE__,#x); ++failures; } } while (0)
static uint64_t now_ns(void) {
    struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t);
    return (uint64_t)t.tv_sec*1000000000+(uint64_t)t.tv_nsec;
}
static uint32_t make(uint32_t attr,int32_t initial,int32_t maximum) {
    uint32_t id=0;
    CHECK(!create(&id,"test",attr,initial,maximum,NULL));
    return id;
}

/* ---- one thread, a long run of random calls: every answer goes into a sum ---- */
static void sequence(void) {
    uint64_t sum=0; unsigned seed=12345;
    uint32_t id[4];
    for (int i=0;i<4;++i) id[i]=make(1+i%2,i,10+i);
    for (int step=0;step<200000;++step) {
        seed=seed*1103515245+12345;
        const unsigned r=seed>>16, which=r%4, what=(r>>2)%6;
        const int32_t n=(int32_t)((r>>5)%16)-2;
        int32_t result, extra=0;
        uint32_t none=0;
        if (what==0) result=signal_(id[which],n);
        else if (what==1) result=poll_(id[which],n);
        else if (what==2) result=wait_(id[which],n,&none);                       /* a timeout of nothing */
        else if (what==3 && (r>>9)%20==0) result=cancel(id[which],n,&extra);
        else if (what==4 && (r>>9)%50==0) { result=destroy(id[which]); extra=poll_(id[which],1); id[which]=make(1,1,8); }
        else result=poll_(id[which],1);
        sum=sum*1099511628211ull+(uint32_t)result*31+(uint32_t)extra;
    }
    printf("same: sequence %016llx\n",(unsigned long long)sum);
    for (int i=0;i<4;++i) destroy(id[i]);
}

/* ---- waiters queued in a known order: who gets the tokens ---- */
typedef struct { uint32_t id; int32_t need, result; int prio, index; uint32_t timeout; int has_timeout; } Sleeper;
static atomic_int order_claimed,order_at;
static int order[16];
static void *sleeper(void *p) {
    Sleeper *s=p;
    priority=s->prio;
    s->result=wait_(s->id,s->need,s->has_timeout ? &s->timeout : NULL);
    order[atomic_fetch_add(&order_claimed,1)]=s->index;
    atomic_fetch_add(&order_at,1); /* after the place is written */
    return NULL;
}
/* Starts them one after another, each once the one before is in the queue. */
static void queue_up(Sleeper *s,pthread_t *t,int n) {
    atomic_store(&order_at,0); atomic_store(&order_claimed,0);
    for (int i=0;i<n;++i) {
        s[i].index=i;
        pthread_create(&t[i],NULL,sleeper,&s[i]);
        while (runtime_sema_waiters(s[i].id)<(unsigned)i+1) usleep(100);
    }
}
static void wait_released(int n) { while (atomic_load(&order_at)<n) usleep(100); }
static void ordering(const char *name,uint32_t attr,const int *prio,int print_same,int unit) {
    const uint32_t id=make(attr,0,100);
    const int mixed_need[6]={3,1,2,1,5,1}, *need=unit ? (const int[6]){1,1,1,1,1,1} : mixed_need;
    Sleeper s[6]; pthread_t t[6]; char got[128]=""; int done=0;
    for (int i=0;i<6;++i) s[i]=(Sleeper){.id=id,.need=need[i],.prio=prio[i]};
    queue_up(s,t,6);
    /* One token at a time: a waiter that asks for more is passed over, as on the console. */
    for (int k=0;k<13;++k) {
        const unsigned before=runtime_sema_waiters(id);
        CHECK(!signal_(id,1));
        const unsigned left=runtime_sema_waiters(id);
        if (left<before) {
            done+=(int)(before-left);
            wait_released(done);
            sprintf(got+strlen(got),"%d:%d ",k,order[done-1]);
        }
        if (!left) break;
    }
    for (int i=0;i<6;++i) { pthread_join(t[i],NULL); CHECK(!s[i].result); }
    printf("%s: %s %s\n",print_same ? "same" : "info",name,got);
    destroy(id);
}
/* Cancel and delete with waiters, timeouts in the queue, the upper limit. */
static void endings(void) {
    uint32_t id=make(1,0,4);
    Sleeper s[4]; pthread_t t[4];
    for (int i=0;i<4;++i) s[i]=(Sleeper){.id=id,.need=2,.prio=700};
    s[1].has_timeout=1; s[1].timeout=30000;   /* gives up while queued */
    queue_up(s,t,4);
    wait_released(1);
    CHECK(s[1].result==(int32_t)0x8002003c && !s[1].timeout && runtime_sema_waiters(id)==3);
    int32_t n=0;
    CHECK(cancel(id,5,&n)==(int32_t)0x80020016);       /* above the limit */
    CHECK(!cancel(id,3,&n) && n==3);
    for (int i=0;i<4;++i) pthread_join(t[i],NULL);
    CHECK(s[0].result==(int32_t)0x80020055 && s[2].result==(int32_t)0x80020055 && s[3].result==(int32_t)0x80020055);
    CHECK(signal_(id,2)==(int32_t)0x80020016 && !signal_(id,1));      /* 3 of 4: room for one */
    CHECK(!poll_(id,4) && poll_(id,1)==(int32_t)0x80020010 && poll_(id,5)==(int32_t)0x80020016);
    for (int i=0;i<4;++i) s[i]=(Sleeper){.id=id,.need=1,.prio=700,.has_timeout=i&1,.timeout=60000000};
    queue_up(s,t,4);
    CHECK(!destroy(id));
    for (int i=0;i<4;++i) { pthread_join(t[i],NULL); CHECK(s[i].result==(int32_t)0x8002000d); }
    CHECK(signal_(id,1)==(int32_t)0x80020003 && poll_(id,1)==(int32_t)0x80020003 && destroy(id)==(int32_t)0x80020003);
}

/* ---- many threads ---- */
#define THREADS 12
#define ROUNDS 20000
static uint32_t pool[3];
static atomic_long taken_tokens[3], given_tokens[3];
static void *hammer(void *p) {
    unsigned seed=(unsigned)(uintptr_t)p*2654435761u+1;
    priority=600+(int)(uintptr_t)p%3;
    for (int i=0;i<ROUNDS;++i) {
        seed=seed*1103515245+12345;
        const unsigned r=seed>>16, k=r%3;
        const int32_t n=1+(int32_t)((r>>2)%3);
        if ((r>>5)&1) {
            if (!signal_(pool[k],n)) atomic_fetch_add(&given_tokens[k],n);
        } else if ((r>>6)%4==0) {
            if (!poll_(pool[k],n)) atomic_fetch_add(&taken_tokens[k],n);
        } else {
            uint32_t timeout=(r>>8)%200;
            if (!wait_(pool[k],n,&timeout)) atomic_fetch_add(&taken_tokens[k],n);
        }
    }
    return NULL;
}
static atomic_int churning;
static atomic_uint churn_id;
static void *churn_user(void *p) {
    (void)p;
    while (atomic_load(&churning)) {
        const uint32_t id=atomic_load(&churn_id);
        uint32_t timeout=50;
        const int32_t r=wait_(id,1,&timeout);
        CHECK(r==0 || r==(int32_t)0x8002003c || r==(int32_t)0x80020003 || r==(int32_t)0x8002000d);
        signal_(id,1);
    }
    return NULL;
}
static void stress(void) {
    pthread_t t[THREADS];
    printf("stress: many threads\n");
    for (int i=0;i<3;++i) { pool[i]=make(1+i%2,2,7); atomic_store(&taken_tokens[i],0); atomic_store(&given_tokens[i],0); }
    for (int i=0;i<THREADS;++i) pthread_create(&t[i],NULL,hammer,(void *)(uintptr_t)i);
    for (int i=0;i<THREADS;++i) pthread_join(t[i],NULL);
    for (int i=0;i<3;++i) {
        const long left=2+atomic_load(&given_tokens[i])-atomic_load(&taken_tokens[i]);
        CHECK(left>=0 && left<=7 && !runtime_sema_waiters(pool[i]));
        if (left>=1 && left<=7) CHECK(!poll_(pool[i],(int32_t)left));      /* exactly what is left */
        CHECK(poll_(pool[i],1)==(int32_t)0x80020010);
        destroy(pool[i]);
    }
    printf("stress: delete and make anew\n");
    /* Semaphores deleted and made anew under threads that use them. */
    atomic_store(&churning,1);
    atomic_store(&churn_id,make(1,1,100));
    for (int i=0;i<6;++i) pthread_create(&t[i],NULL,churn_user,NULL);
    for (int i=0;i<3000;++i) {
        const uint32_t old=atomic_load(&churn_id);
        atomic_store(&churn_id,make(1+i%2,i%2,100));
        CHECK(!destroy(old));
        if (!(i&15)) usleep(100);
    }
    atomic_store(&churning,0);
    for (int i=0;i<6;++i) pthread_join(t[i],NULL);
    destroy(atomic_load(&churn_id));
    printf("same: stress done\n");
}

/* ---- times ---- */
static uint32_t ping,pong;
#define TRIPS 50000
static void *ponger(void *p) {
    (void)p;
    for (int i=0;i<TRIPS;++i) { CHECK(!wait_(ping,1,NULL)); CHECK(!signal_(pong,1)); }
    return NULL;
}
static void *pair_worker(void *p) {
    const uint32_t id=(uint32_t)(uintptr_t)p;
    for (int i=0;i<200000;++i) { signal_(id,1); poll_(id,1); }
    return NULL;
}
static void times(void) {
    uint32_t id=make(1,0,1000000);
    uint64_t start=now_ns();
    for (int i=0;i<1000000;++i) { signal_(id,1); wait_(id,1,NULL); }
    printf("time: signal and wait, nobody else: %.0f ns the pair\n",(now_ns()-start)/1e6);
    ping=make(1,0,10); pong=make(1,0,10);
    pthread_t t[8];
    pthread_create(&t[0],NULL,ponger,NULL);
    start=now_ns();
    for (int i=0;i<TRIPS;++i) { CHECK(!signal_(ping,1)); CHECK(!wait_(pong,1,NULL)); }
    printf("time: to another thread and back: %.2f us\n",(now_ns()-start)/1e3/TRIPS);
    pthread_join(t[0],NULL);
    uint32_t own[8];
    for (int i=0;i<8;++i) own[i]=make(1,0,10);
    start=now_ns();
    for (int i=0;i<8;++i) pthread_create(&t[i],NULL,pair_worker,(void *)(uintptr_t)own[i]);
    for (int i=0;i<8;++i) pthread_join(t[i],NULL);
    printf("time: 8 threads, each its own semaphore: %.0f ns a signal and poll\n",(now_ns()-start)/200000.0);
}

int main(void) {
    alarm(120);
#define GET(type,n) ((type)runtime_sema_resolve(n))
    create=GET(Create,"188x57JYp0g#p#J"); wait_=GET(Wait,"Zxa0VhQVTsk#p#J"); signal_=GET(CountOp,"4czppHBiriw#p#J");
    poll_=GET(CountOp,"12wOHk8ywb0#p#J"); cancel=GET(Cancel,"4DM06U2BNEY#p#J"); destroy=GET(Delete,"R1Jvn8bSCW8#p#J");
    const char *fast=getenv("BB_FAST_SEMA");
    const int is_fast=fast && *fast=='1';
    setvbuf(stdout,NULL,_IOLBF,0);
    if (!getenv("KEEP_STDERR") && !freopen("/dev/null","w",stderr)) return 2; /* (the old code reports there) */
    sequence();
    const int equal[6]={700,700,700,700,700,700}, mixed[6]={700,500,600,500,400,700};
    ordering("FIFO",1,mixed,1,0);
    ordering("priority, all equal",2,equal,1,0);
    ordering("priority, mixed (the old code serves these in order of arrival)",2,mixed,0,1);
    endings();
    stress();
    times();
    if (failures) printf("FAILED: %d\n",failures);
    else printf("PASS (%s)\n",is_fast ? "futex" : "old");
    if (!failures) return 0;
    return 1;
}

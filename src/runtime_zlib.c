/* libSceZlib: asynchronous inflating of zlib streams, one worker thread, with the system's request numbers.
 * Behaviour, error codes and argument rules after shadPS4 (src/core/libraries/zlib/zlib.cpp, commit
 * d4d90f3, Copyright 2024 shadPS4 Emulator Project, GPL-2.0-or-later); written in C against zlib.
 * Guesses (no PS4 here to measure them):
 *  - the unit of the WaitForDone timeout is shadPS4's (milliseconds); the program passes NULL;
 *  - on a failed inflate the result length is the number of bytes zlib produced (shadPS4 leaves the
 *    buffer size there; the program only compares the length and would then accept bad data);
 *  - results are kept for the last RESULTS requests (shadPS4 keeps all). */
#define _GNU_SOURCE
#include "runtime.h"
#include "runtime_pause.h"
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#define ERR_NOT_FOUND ((int32_t)0x81120002)
#define ERR_INVALID ((int32_t)0x81120016)
#define ERR_NOSPACE ((int32_t)0x8112001C)
#define ERR_TIMEDOUT ((int32_t)0x81120027)
#define ERR_NOT_INITIALIZED ((int32_t)0x81120032)
#define ERR_ALREADY_INITIALIZED ((int32_t)0x81120033)
#define ERR_FATAL ((int32_t)0x811200FF)
#define MAX_OUTPUT 0x10000u
#define RESULTS 0x10000u

typedef struct Task {
    struct Task *next;
    uint64_t id;
    const void *src;
    void *dst;
    uint32_t src_length, dst_length;
} Task;
typedef struct { Task *head, *tail; } Queue;
typedef struct { uint64_t id; uint32_t length; int32_t status; } Result;

static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t control=PTHREAD_MUTEX_INITIALIZER; /* Initialize against Finalize */
static pthread_cond_t work, done;
static pthread_once_t once=PTHREAD_ONCE_INIT;
static pthread_t worker;
static int running;
static uint64_t generation, next_id;
static Queue tasks, finished;
static Result *results;

static void init_conditions(void) {
    pthread_cond_init(&work,NULL);
#ifdef __APPLE__
    pthread_cond_init(&done,NULL);
#else
    pthread_condattr_t attr;
    pthread_condattr_init(&attr);
    pthread_condattr_setclock(&attr,CLOCK_MONOTONIC);
    pthread_cond_init(&done,&attr);
    pthread_condattr_destroy(&attr);
#endif
}
static void push(Queue *q,Task *t) {
    t->next=NULL;
    if (q->tail) q->tail->next=t; else q->head=t;
    q->tail=t;
}
static Task *pop(Queue *q) {
    Task *t=q->head;
    if (t && !(q->head=t->next)) q->tail=NULL;
    return t;
}
static void drop(Queue *q) { for (Task *t; (t=pop(q));) free(t); }

static void *run(void *arg) {
    (void)arg;
    static unsigned char output[MAX_OUTPUT]; /* the only worker */
    pthread_mutex_lock(&lock);
    for (;;) {
        while (running && !tasks.head) pthread_cond_wait(&work,&lock);
        if (!running) break;
        Task *t=pop(&tasks);
        pthread_mutex_unlock(&lock);
        uLongf length=t->dst_length;
        const int r=uncompress(output,&length,t->src,t->src_length);
        if (length) { /* as the runtime's memcpy: the GPU side hears of the write */
            runtime_memory_prepare_cpu_write((uintptr_t)t->dst,length);
            memcpy(t->dst,output,length);
            runtime_memory_note_cpu_write((uintptr_t)t->dst,length);
        }
        pthread_mutex_lock(&lock);
        results[t->id%RESULTS]=(Result){t->id,(uint32_t)length,
                                        r==Z_OK ? 0 : r==Z_BUF_ERROR ? ERR_NOSPACE : ERR_FATAL};
        push(&finished,t);
        pthread_cond_signal(&done);
    }
    pthread_mutex_unlock(&lock);
    return NULL;
}

static ABI int32_t zlib_initialize(const void *buffer,uint32_t length) {
    (void)buffer; (void)length; /* the system's work memory: not needed here */
    pthread_once(&once,init_conditions);
    pthread_mutex_lock(&control);
    int32_t error=0;
    pthread_mutex_lock(&lock);
    if (running) error=ERR_ALREADY_INITIALIZED;
    else if (!results && !(results=malloc(RESULTS*sizeof(*results)))) error=ERR_FATAL;
    else {
        memset(results,0,RESULTS*sizeof(*results));
        next_id=1; running=1; ++generation;
        if (pthread_create(&worker,NULL,run,NULL)) { running=0; error=ERR_FATAL; }
    }
    pthread_mutex_unlock(&lock);
    pthread_mutex_unlock(&control);
    static int said; /* once */
    if (!error && !__atomic_exchange_n(&said,1,__ATOMIC_RELAXED)) puts("Runtime: zlib: inflate thread started");
    return error;
}

static ABI int32_t zlib_inflate(const void *src,uint32_t src_length,void *dst,uint32_t dst_length,uint64_t *request) {
    pthread_mutex_lock(&lock);
    int32_t error=0;
    Task *t=NULL;
    if (!running) error=ERR_NOT_INITIALIZED;
    else if (!src || !src_length || !dst || !dst_length || !request || dst_length>MAX_OUTPUT || dst_length%2048)
        error=ERR_INVALID;
    else if (!(t=malloc(sizeof(*t)))) error=ERR_FATAL;
    else {
        *t=(Task){.id=next_id++,.src=src,.dst=dst,.src_length=src_length,.dst_length=dst_length};
        *request=t->id;
        push(&tasks,t);
        pthread_cond_signal(&work);
    }
    pthread_mutex_unlock(&lock);
    return error;
}

/* 0, or ETIMEDOUT once the game's clock has passed `deadline` (ns). */
static int wait_done(uint64_t deadline) {
    const uint64_t now=runtime_guest_clock();
    if (now>=deadline) return ETIMEDOUT;
#ifdef __APPLE__
    const uint64_t left=deadline-now;
    const struct timespec t={(time_t)(left/1000000000),(long)(left%1000000000)};
    pthread_cond_timedwait_relative_np(&done,&lock,&t);
#else
    const uint64_t host=runtime_host_time(deadline);
    const struct timespec t={(time_t)(host/1000000000),(long)(host%1000000000)};
    pthread_cond_timedwait(&done,&lock,&t);
#endif
    return 0;
}

static ABI int32_t zlib_wait_for_done(uint64_t *request,const uint32_t *timeout) {
    pthread_mutex_lock(&lock);
    int32_t error=0;
    if (!running) error=ERR_NOT_INITIALIZED;
    else if (!request) error=ERR_INVALID;
    else {
        const uint64_t mine=generation;
        const uint64_t deadline=timeout ? runtime_guest_clock()+(uint64_t)*timeout*1000000 : 0;
        while (running && generation==mine && !finished.head) {
            if (!timeout) pthread_cond_wait(&done,&lock);
            else if (wait_done(deadline)) break;
        }
        if (!running || generation!=mine) error=ERR_NOT_INITIALIZED;
        else if (!finished.head) error=ERR_TIMEDOUT;
        else {
            Task *t=pop(&finished);
            *request=t->id;
            free(t);
        }
    }
    pthread_mutex_unlock(&lock);
    return error;
}

static ABI int32_t zlib_get_result(uint64_t request,uint32_t *length,int32_t *status) {
    pthread_mutex_lock(&lock);
    int32_t error=0;
    if (!running) error=ERR_NOT_INITIALIZED;
    else if (!length || !status) error=ERR_INVALID;
    else if (!request || results[request%RESULTS].id!=request) error=ERR_NOT_FOUND;
    else { *length=results[request%RESULTS].length; *status=results[request%RESULTS].status; }
    pthread_mutex_unlock(&lock);
    return error;
}

static ABI int32_t zlib_finalize(void) {
    pthread_mutex_lock(&control);
    pthread_mutex_lock(&lock);
    if (!running) {
        pthread_mutex_unlock(&lock);
        pthread_mutex_unlock(&control);
        return ERR_NOT_INITIALIZED;
    }
    running=0;
    pthread_cond_broadcast(&work);
    pthread_cond_broadcast(&done);
    pthread_mutex_unlock(&lock);
    pthread_join(worker,NULL);
    pthread_mutex_lock(&lock);
    drop(&tasks); drop(&finished);
    pthread_mutex_unlock(&lock);
    pthread_mutex_unlock(&control);
    return 0;
}

static const RuntimeExport exports[]={
    {"sceZlibInitialize",zlib_initialize},
    {"sceZlibInflate",zlib_inflate},
    {"sceZlibWaitForDone",zlib_wait_for_done},
    {"sceZlibGetResult",zlib_get_result},
    {"sceZlibFinalize",zlib_finalize},
};
uintptr_t runtime_zlib_resolve(const char *name) { return RUNTIME_LOOKUP(exports,name); }

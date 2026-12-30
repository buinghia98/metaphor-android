/* libSceZlib against the host's zlib. Build and run on the Mac or Linux:
 *   cc -std=c11 -O2 -g -Wall -Wextra -Werror -pthread -Isrc tests/test_zlib.c -lz -o out/zlib-test && out/zlib-test */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <stdatomic.h>
#include "../src/runtime_zlib.c"
#include "test_mt_lookup.h"

void runtime_memory_prepare_cpu_write(uintptr_t a,uint64_t n) { (void)a; (void)n; }
void runtime_memory_note_cpu_write(uintptr_t a,uint64_t n) { (void)a; (void)n; }

static int32_t (*init)(const void *,uint32_t);
static int32_t (*inflate_)(const void *,uint32_t,void *,uint32_t,uint64_t *);
static int32_t (*wait_)(uint64_t *,const uint32_t *);
static int32_t (*result_)(uint64_t,uint32_t *,int32_t *);
static int32_t (*fini)(void);
#define CHECK(x) do { if (!(x)) { fprintf(stderr,"FAILED line %d: %s\n",__LINE__,#x); exit(1); } } while (0)

static unsigned rnd(unsigned *s) { *s=*s*1103515245u+12345u; return *s>>8; }
static void fill(unsigned char *p,size_t n,int kind,unsigned *s) {
    for (size_t i=0;i<n;++i) p[i]=kind==0 ? (unsigned char)rnd(s) : kind==1 ? (unsigned char)(i%7) : kind==2 ? 0 : (unsigned char)(rnd(s)%5);
}

/* Many requests from several threads; any thread may receive any request's number. */
enum { THREADS=6, EACH=300, ALL=THREADS*EACH };
typedef struct { unsigned char *source, *packed, *out; uint32_t size, packed_size; uint64_t id; atomic_int seen; } Job;
static Job jobs[ALL];
static Job *by_id[ALL+1];
static pthread_mutex_t ids=PTHREAD_MUTEX_INITIALIZER;
static void *producer(void *arg) {
    const unsigned t=(unsigned)(uintptr_t)arg;
    unsigned seed=t*977+1;
    for (unsigned i=0;i<EACH;++i) {
        Job *j=&jobs[t*EACH+i];
        j->size=1+rnd(&seed)%MAX_OUTPUT;
        if (i%50==0) j->size=MAX_OUTPUT;
        j->source=malloc(j->size); fill(j->source,j->size,(int)(i%4),&seed);
        uLongf packed=compressBound(j->size);
        j->packed=malloc(packed);
        CHECK(compress2(j->packed,&packed,j->source,j->size,(int)(i%10))==Z_OK);
        j->packed_size=(uint32_t)packed;
        j->out=malloc(MAX_OUTPUT);
        pthread_mutex_lock(&ids);
        CHECK(!inflate_(j->packed,j->packed_size,j->out,MAX_OUTPUT,&j->id));
        CHECK(j->id>=1 && j->id<=ALL && !by_id[j->id]);
        by_id[j->id]=j;
        pthread_mutex_unlock(&ids);
    }
    for (unsigned i=0;i<EACH;++i) {
        uint64_t id=0; uint32_t length=0; int32_t status=1;
        CHECK(!wait_(&id,NULL));
        pthread_mutex_lock(&ids);
        Job *j=by_id[id];
        pthread_mutex_unlock(&ids);
        CHECK(j && !atomic_fetch_add(&j->seen,1));
        CHECK(!result_(id,&length,&status));
        CHECK(!status && length==j->size && !memcmp(j->out,j->source,length));
    }
    return NULL;
}

static void one(const void *src,uint32_t n,uint32_t room,int32_t want,unsigned char *out,uint32_t *length) {
    uint64_t id=0, got=0; int32_t status=1;
    CHECK(!inflate_(src,n,out,room,&id));
    const uint32_t timeout=5000;
    CHECK(!wait_(&got,&timeout) && got==id);
    CHECK(!result_(id,length,&status));
    if (status!=want) { fprintf(stderr,"status %#x, wanted %#x\n",(unsigned)status,(unsigned)want); exit(1); }
}

static void *blocked(void *result) {
    uint64_t id;
    *(int32_t *)result=wait_(&id,NULL);
    return NULL;
}

int main(void) {
    init=lookup(runtime_zlib_resolve,"sceZlibInitialize");
    inflate_=lookup(runtime_zlib_resolve,"sceZlibInflate");
    wait_=lookup(runtime_zlib_resolve,"sceZlibWaitForDone");
    result_=lookup(runtime_zlib_resolve,"sceZlibGetResult");
    fini=lookup(runtime_zlib_resolve,"sceZlibFinalize");
    static unsigned char data[MAX_OUTPUT], packed[2*MAX_OUTPUT], out[MAX_OUTPUT+16];
    uint64_t id; uint32_t length; int32_t status;

    CHECK(inflate_(data,1,out,2048,&id)==ERR_NOT_INITIALIZED);
    CHECK(wait_(&id,NULL)==ERR_NOT_INITIALIZED);
    CHECK(result_(1,&length,&status)==ERR_NOT_INITIALIZED);
    CHECK(fini()==ERR_NOT_INITIALIZED);
    CHECK(!init(NULL,0));
    CHECK(init(NULL,0)==ERR_ALREADY_INITIALIZED);

    CHECK(inflate_(NULL,1,out,2048,&id)==ERR_INVALID);
    CHECK(inflate_(data,0,out,2048,&id)==ERR_INVALID);
    CHECK(inflate_(data,1,NULL,2048,&id)==ERR_INVALID);
    CHECK(inflate_(data,1,out,0,&id)==ERR_INVALID);
    CHECK(inflate_(data,1,out,2049,&id)==ERR_INVALID);
    CHECK(inflate_(data,1,out,MAX_OUTPUT+2048,&id)==ERR_INVALID);
    CHECK(inflate_(data,1,out,2048,NULL)==ERR_INVALID);
    CHECK(wait_(NULL,NULL)==ERR_INVALID);
    CHECK(result_(1,NULL,&status)==ERR_INVALID);
    CHECK(result_(1,&length,&status)==ERR_NOT_FOUND);
    CHECK(result_(0,&length,&status)==ERR_NOT_FOUND);

    /* timeout, nothing asked for */
    const uint32_t timeout=50, zero=0;
    uint64_t before=runtime_wait_clock();
    CHECK(wait_(&id,&timeout)==ERR_TIMEDOUT);
    const uint64_t waited=(runtime_wait_clock()-before)/1000000;
    CHECK(waited>=49 && waited<2000);
    CHECK(wait_(&id,&zero)==ERR_TIMEDOUT);

    unsigned seed=5;
    fill(data,sizeof(data),3,&seed);
    uLongf n=sizeof(packed);
    CHECK(compress2(packed,&n,data,sizeof(data),6)==Z_OK);
    memset(out,0xAA,sizeof(out));
    one(packed,(uint32_t)n,MAX_OUTPUT,0,out,&length);
    CHECK(length==MAX_OUTPUT && !memcmp(out,data,length) && out[MAX_OUTPUT]==0xAA);
    one(packed,(uint32_t)n,2048,ERR_NOSPACE,out,&length);          /* too little room */
    one(packed,(uint32_t)n/2,MAX_OUTPUT,ERR_FATAL,out,&length);    /* cut off */
    CHECK(length<MAX_OUTPUT);
    one(data,100,MAX_OUTPUT,ERR_FATAL,out,&length);                /* not a zlib stream */
    packed[n-1]^=1;
    one(packed,(uint32_t)n,MAX_OUTPUT,ERR_FATAL,out,&length);      /* bad checksum */
    for (int i=0;i<2000;++i) {                                     /* noise, with a true header half the time */
        unsigned char noise[600];
        fill(noise,sizeof(noise),0,&seed);
        if (i&1) { noise[0]=0x78; noise[1]=0x9c; }
        uint64_t got; CHECK(!inflate_(noise,1+rnd(&seed)%sizeof(noise),out,MAX_OUTPUT,&id));
        CHECK(!wait_(&got,NULL) && got==id && !result_(id,&length,&status) && length<=MAX_OUTPUT);
        CHECK(out[MAX_OUTPUT]==0xAA);
    }
    CHECK(!fini());

    CHECK(!init(NULL,0));
    pthread_t threads[THREADS];
    for (unsigned t=0;t<THREADS;++t) CHECK(!pthread_create(&threads[t],NULL,producer,(void *)(uintptr_t)t));
    for (unsigned t=0;t<THREADS;++t) pthread_join(threads[t],NULL);
    for (int i=0;i<ALL;++i) { free(jobs[i].source); free(jobs[i].packed); free(jobs[i].out); }

    /* Finalize wakes a waiter and drops what was asked for. */
    int32_t woken=0;
    pthread_t waiter;
    CHECK(!pthread_create(&waiter,NULL,blocked,&woken));
    const struct timespec pause={0,50000000};
    nanosleep(&pause,NULL);
    CHECK(!fini());
    pthread_join(waiter,NULL);
    CHECK(woken==ERR_NOT_INITIALIZED);
    for (int i=0;i<200;++i) {
        CHECK(!init(NULL,0));
        CHECK(!inflate_(packed,(uint32_t)n,out,MAX_OUTPUT,&id) && id==1);
        CHECK(!fini());
    }
    puts("zlib test passed");
    return 0;
}

/* The portable parts of the libkernel additions, on any host (macOS too):
 *   cc -std=c11 -Wall -Wextra -Werror -pthread -I. -Isrc tests/test_kernel_more.c src/runtime_event_flag.c \
 *      src/runtime_socket.c src/runtime_localtime.c src/runtime_module_info.c -o out/kernel-more-test */
#define _GNU_SOURCE
#include "runtime.h"
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* stand-ins for the rest of the runtime: names are looked up as given */
uintptr_t runtime_lookup(const RuntimeExport *t,size_t n,const char *name) {
    for (size_t i=0;i<n;++i) if (!strcmp(t[i].name,name)) return (uintptr_t)t[i].function;
    return 0;
}
static _Thread_local int32_t err;
int32_t *runtime_errno(void) { return &err; }
int64_t runtime_file_fstat(int fd,void *s) { (void)s; return fd<10 ? 0 : -9; }
void runtime_thread_testcancel(void) {}
static _Thread_local int priority=700;
int runtime_thread_current_priority(void) { return priority; }

#define ERR(n) ((int32_t)(UINT32_C(0x80020000)|(n)))
#define GET(table,type,name) type=(void *)table(name); assert(type##_ok(type))
static int fn_ok(const void *p) { return p!=NULL; }

static int32_t (*create)(uint64_t *,const char *,uint32_t,uint64_t,const void *);
static int32_t (*destroy)(uint64_t), (*set)(uint64_t,uint64_t), (*clear)(uint64_t,uint64_t);
static int32_t (*cancel)(uint64_t,uint64_t,int32_t *);
static int32_t (*poll_flag)(uint64_t,uint64_t,uint32_t,uint64_t *);
static int32_t (*wait_flag)(uint64_t,uint64_t,uint32_t,uint64_t *,uint32_t *);

typedef struct { uint64_t flag, want, got; uint32_t mode, timeout; int prio; int32_t status; int done, order; pthread_t t; } W;
static int woken;
static void *waiter(void *p) {
    W *w=p;
    priority=w->prio;
    w->status=wait_flag(w->flag,w->want,w->mode,&w->got,w->timeout ? &w->timeout : NULL);
    w->order=__atomic_add_fetch(&woken,1,__ATOMIC_SEQ_CST);
    __atomic_store_n(&w->done,1,__ATOMIC_SEQ_CST);
    return NULL;
}
static void start(W *w) { assert(!pthread_create(&w->t,NULL,waiter,w)); usleep(30000); }
static int done(W *w) { return __atomic_load_n(&w->done,__ATOMIC_SEQ_CST); }
static void join(W *w) { assert(!pthread_join(w->t,NULL)); }

static void event_flags(void) {
    create=(void *)runtime_event_flag_resolve("sceKernelCreateEventFlag"); assert(fn_ok(create));
    destroy=(void *)runtime_event_flag_resolve("sceKernelDeleteEventFlag");
    set=(void *)runtime_event_flag_resolve("sceKernelSetEventFlag");
    clear=(void *)runtime_event_flag_resolve("sceKernelClearEventFlag");
    cancel=(void *)runtime_event_flag_resolve("sceKernelCancelEventFlag");
    poll_flag=(void *)runtime_event_flag_resolve("sceKernelPollEventFlag");
    wait_flag=(void *)runtime_event_flag_resolve("sceKernelWaitEventFlag");
    uint64_t f=0, bits=0;
    assert(create(NULL,"a",0x21,0,NULL)==ERR(22) && create(&f,NULL,0x21,0,NULL)==ERR(22));
    assert(create(&f,"a",0x23,0,NULL)==ERR(22) && create(&f,"a",0x41,0,NULL)==ERR(22));
    assert(create(&f,"0123456789012345678901234567890123",0x21,0,NULL)==ERR(63));
    assert(!create(&f,"multi",0x21,0x5,NULL) && f);
    /* poll: and, or, the three clear modes */
    assert(poll_flag(f,3,1,&bits)==ERR(16) && bits==5);
    assert(!poll_flag(f,3,2,&bits) && bits==5);
    assert(!poll_flag(f,4,1|0x20,&bits) && bits==5);
    assert(poll_flag(f,4,1,&bits)==ERR(16) && bits==1);
    assert(!poll_flag(f,1,1|0x10,&bits) && bits==1);
    assert(poll_flag(f,1,2,&bits)==ERR(16) && bits==0);
    assert(poll_flag(f,0,1,NULL)==ERR(22) && poll_flag(f,1,3,NULL)==ERR(22) && poll_flag(f,1,0x31,NULL)==ERR(22));
    assert(!set(f,0xf0) && !clear(f,0x30) && !poll_flag(f,0x30,1,&bits) && bits==0x30);
    assert(!clear(f,0));
    /* time out, with the time left */
    uint32_t us=20000;
    assert(wait_flag(f,1,1,&bits,&us)==ERR(60) && us==0 && bits==0);
    us=0; assert(wait_flag(f,1,1,&bits,&us)==ERR(60));
    /* set wakes those whose condition holds; clear-pattern of the first leaves nothing for the second */
    W a={.flag=f,.want=1,.mode=1|0x20,.prio=700}, b={.flag=f,.want=1,.mode=1,.prio=700}, c={.flag=f,.want=6,.mode=1,.prio=700,.timeout=5000000};
    start(&a); start(&b); start(&c);
    assert(!set(f,1));
    join(&a); assert(!a.status && a.got==1 && !done(&b) && !done(&c));
    assert(!set(f,2)); usleep(20000); assert(!done(&c));
    assert(!set(f,5));
    join(&b); join(&c);
    assert(!b.status && !c.status && (c.got&6)==6 && c.timeout>0 && c.timeout<5000000);
    /* cancel: the pattern replaces the bits */
    assert(!clear(f,0));
    W d={.flag=f,.want=8,.mode=2,.prio=700}; start(&d);
    int32_t n=0;
    assert(!cancel(f,0x100,&n) && n==1);
    join(&d); assert(d.status==ERR(85) && d.got==0x100);
    /* delete wakes; the handle is gone afterwards */
    W e={.flag=f,.want=8,.mode=2,.prio=700}; start(&e);
    assert(!destroy(f));
    join(&e); assert(e.status==ERR(13));
    assert(set(f,1)==ERR(3) && poll_flag(f,1,1,NULL)==ERR(3) && destroy(f)==ERR(3));
    /* single (the default): one waiter only */
    assert(!create(&f,"single",0,0,NULL));
    W s={.flag=f,.want=1,.mode=1,.prio=700}; start(&s);
    assert(wait_flag(f,1,1,NULL,NULL)==ERR(1));
    assert(!set(f,1)); join(&s); assert(!destroy(f));
    /* priority queue: the smaller number is served first and takes the bit */
    assert(!create(&f,"prio",0x22,0,NULL));
    W low={.flag=f,.want=1,.mode=1|0x20,.prio=760}, high={.flag=f,.want=1,.mode=1|0x20,.prio=300};
    start(&low); start(&high);
    assert(!set(f,1)); join(&high); usleep(20000); assert(!done(&low));
    assert(!set(f,1)); join(&low); assert(!destroy(f));
}

static void sockets(void) {
    int32_t (*sock)(int,int,int)=(void *)runtime_socket_resolve("socket");
    int32_t (*bind_)(int,const void *,uint32_t)=(void *)runtime_socket_resolve("bind");
    int32_t (*listen_)(int,int)=(void *)runtime_socket_resolve("listen");
    int32_t (*connect_)(int,const unsigned char *,uint32_t)=(void *)runtime_socket_resolve("connect");
    int32_t (*accept_)(int,void *,uint32_t *)=(void *)runtime_socket_resolve("accept");
    int64_t (*send_)(int,const void *,uint64_t,int)=(void *)runtime_socket_resolve("send");
    int64_t (*recv_)(int,void *,uint64_t,int)=(void *)runtime_socket_resolve("recv");
    int32_t (*opt)(int,int,int,const void *,uint32_t)=(void *)runtime_socket_resolve("setsockopt");
    int32_t (*shut)(int,int)=(void *)runtime_socket_resolve("shutdown");
    int32_t (*sel)(int,uint64_t *,uint64_t *,uint64_t *,int64_t *)=(void *)runtime_socket_resolve("select");
    assert(sock(28,1,0)==-1 && err==47);
    const int s=sock(2,1,6), u=sock(2,2,17);
    assert(s>=960 && s<1024 && u>=960 && u!=s);
    const unsigned char away[16]={16,2,0,80,10,0,0,1}, self[16]={16,2,0,80,127,0,0,1};
    assert(connect_(s,away,16)==-1 && err==51);
    assert(connect_(s,self,16)==-1 && err==61);
    assert(send_(s,"x",1,0)==-1 && err==57 && recv_(s,NULL,1,0)==-1 && err==57);
    assert(shut(s,2)==-1 && err==57);
    assert(!bind_(s,away,16) && !listen_(s,1));
    assert(bind_(s,away,16)==-1 && err==22);
    const int32_t on=1;
    assert(!opt(s,0xffff,0x1200,&on,4));
    assert(accept_(s,NULL,NULL)==-1 && err==35);
    assert(!shut(s,2) && accept_(s,NULL,NULL)==-1 && err==53);
    /* select: a datagram socket is writable, nothing is readable, the wait ends */
    uint64_t r[16]={0}, w[16]={0};
    r[u/64]|=1ull<<(u%64); w[u/64]|=1ull<<(u%64);
    int64_t tv[2]={0,10000};
    assert(sel(1024,r,w,NULL,tv)==1 && !r[u/64] && (w[u/64]>>(u%64)&1));
    r[u/64]|=1ull<<(u%64);
    assert(sel(1024,r,NULL,NULL,tv)==0 && !r[u/64]);
    assert(sel(0,NULL,NULL,NULL,tv)==0);
    assert(!runtime_socket_close(s) && !runtime_socket_close(u) && runtime_socket_close(s)==-1 && runtime_socket_close(5)==-1);
    assert(recv_(s,NULL,1,0)==-1 && err==9);
    assert(bind_(3,away,16)==-1 && err==38);
}

static void local_time(void) {
    setenv("TZ","CET-1CEST,M3.5.0,M10.5.0/3",1); tzset();
    int32_t (*to_local)(int64_t,int64_t *,void *,int32_t *)=(void *)runtime_localtime_resolve("sceKernelConvertUtcToLocaltime");
    int32_t (*to_utc)(int64_t,int32_t,int64_t *,void *,int32_t *)=(void *)runtime_localtime_resolve("sceKernelConvertLocaltimeToUtc");
    const int64_t winter=1767225600 /* 2026-01-01 00:00 UTC */, summer=1782864000 /* 2026-07-01 */;
    int64_t local=0, utc=0; int32_t dst=-1;
    struct { int64_t t; uint32_t west, dst; } st;
    assert(!to_local(winter,&local,&st,&dst) && local==winter+3600 && dst==0 && st.west==3600);
    assert(!to_local(summer,&local,&st,&dst) && local==summer+7200 && dst==3600 && st.west==3600 && st.dst==3600);
    assert(!to_utc(winter+3600,0,&utc,NULL,&dst) && utc==winter && dst==0);
    assert(!to_utc(summer+7200,0,&utc,NULL,&dst) && utc==summer && dst==3600);
}

/* A made-up module: code, then an .eh_frame and its header. */
static unsigned char image[4096];
static void modules(void) {
    memset(image,0,sizeof(image));
    const uint32_t cie=12, fde=16;
    memcpy(image+0x100,&cie,4); memcpy(image+0x110,&fde,4); /* then a zero record */
    assert(runtime_eh_frame_size(image+0x100,4096-0x100)==16+20+4);
    assert(runtime_eh_frame_size(image+0x100,18)==16); /* cut off */
    image[0x200]=1; image[0x201]=0x1b; image[0x202]=3; image[0x203]=0x3b;
    const int32_t back=0x100-0x204; memcpy(image+0x204,&back,4);
    const uint64_t base=(uint64_t)(uintptr_t)image;
    runtime_module_add(base,sizeof(image),base+0x200);
    runtime_module_segment(base,0x400,5);       /* read and execute */
    runtime_module_segment(base+0x400,0xc00,6); /* read and write */
    struct { uint64_t size; char name[256]; uint64_t hdr, eh, eh_size, seg, seg_size; } u={.size=0x130};
    int32_t (*unwind)(uint64_t,int32_t,void *)=(void *)runtime_module_info_resolve("sceKernelGetModuleInfoForUnwind");
    assert(runtime_module_info_resolve("sceSysmoduleGetModuleInfoForUnwind")==(uintptr_t)unwind); /* libc takes both */
    assert(!unwind(base+0x10,1,&u) && u.hdr==base+0x200 && u.eh==base+0x100 && u.eh_size==40 && u.seg==base && u.seg_size==0x400);
    assert(!strcmp(u.name,"eboot.bin"));
    assert(unwind(base+4096,1,&u)==ERR(3) && !u.hdr);
    u.size=0x130; assert(unwind(base,3,&u)==ERR(22));
    unsigned char info[0x1a8];
    int32_t (*from)(uint64_t,int32_t,void *)=(void *)runtime_module_info_resolve("sceKernelGetModuleInfoFromAddr");
    int32_t (*match)(const void *,uint64_t)=(void *)runtime_module_info_resolve("__elf_phdr_match_addr");
    assert(!from(base+0x500,2,info));
    assert(match(info,base+0x3ff) && !match(info,base+0x400));
    int32_t (*inc)(uint64_t)=(void *)runtime_module_info_resolve("_sceKernelRtldThreadAtexitIncrement");
    assert(inc(base)==0 && inc(base+4096)==-1);
}

int main(void) {
    event_flags(); sockets(); local_time(); modules();
    puts("kernel additions: all tests passed");
    return 0;
}

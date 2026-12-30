/* Guest threads on host pthreads. Each guest thread owns a FreeBSD-style TCB
 * (variant II: static TLS below the TCB). The loader rewrites the eboot's
 * `mov rax, fs:[0]` into `mov rax, gs:[0]`, so GS base = guest TCB while glibc
 * keeps FS. Priorities/affinity are recorded, not enforced by a PS4 scheduler. */
#define _GNU_SOURCE
#include "runtime.h"
#include "guest_cpu.h"
#include "runtime_title.h"
#include "gpu/bbgpu.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <pthread.h>
#include <sched.h>
#include <setjmp.h>
#include <stdatomic.h>
#include <time.h>
#include <errno.h>
#include <unistd.h>
#include <sys/syscall.h>
#include <sys/mman.h>
#ifdef __APPLE__
#include <mach/thread_act.h> /* not mach.h: it declares a thread_create of its own */
#include <mach/thread_info.h>
#endif
#define ERR(n) ((int32_t)(UINT32_C(0x80020000)|(n)))
#define ATTR_MAGIC UINT32_C(0x41545452)
#define STACK_MARGIN (256*1024)
#define MIN_STACK (64*1024)
#define DEFAULT_STACK (1024*1024)
#define HOST_ENTRY_STACK (4*1024*1024)
#define DEFAULT_PRIO 700

typedef void *(ABI *GuestEntry)(void *);
typedef struct ThreadAttr {
    uint32_t magic;
    int detached, policy, prio, inherit;
    uint64_t stack, guard, affinity;
    struct ThreadAttr *next;
} ThreadAttr;
typedef struct GuestThread {
    /* Guest-visible TCB is allocated separately; this is the ScePthread handle. */
    uint64_t *tcb;
    unsigned char *tls_block;
    pthread_t host;
    GuestEntry entry;
    void *argument, *result;
    ThreadAttr attr;
    char name[32];
    unsigned char *guest_stack; /* separate from the host stack when the guest CPU is not the host's */
    size_t guest_stack_size;
    int detached, finished, joined, host_owned;
    int reaped; /* joined to the end: the host thread is gone */
    int host_entry; /* entry is host code (the online module's threads), not a guest function */
    _Atomic int started; /* the entry is about to run (wait_started) */
    _Atomic int released; /* its creator has left create (wait_creator) */
    /* What goes back to the stack pool once the host thread is gone (reclaim). */
    void *host_stack;
    size_t host_stack_bytes;
    _Atomic long tid;   /* the kernel's id (Mach port on macOS), set by the thread itself */
    int detach_done;    /* pthread_detach has returned: nothing of the host's touches the thread for it any more */
    int reclaimed;
    struct GuestThread *dead; /* the list of finished threads not reclaimed yet */
    _Atomic int cancel;                /* pthread_cancel: waiting to be acted on */
    pthread_cond_t *_Atomic cancel_cond; /* the condition variable it waits on */
    jmp_buf exit_jump;
    struct GuestThread *next;
} GuestThread;

static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;
static ThreadAttr *attributes;
static pthread_cond_t finished_cond=PTHREAD_COND_INITIALIZER; /* a guest thread's end (thread_join) */
static GuestThread *threads;
static _Thread_local GuestThread *current;
static _Thread_local int32_t guest_errno;
static const unsigned char *tls_template;
static uint64_t tls_filesz, tls_memsz, tls_align=16;
static size_t created, joined_count, exited;

/* A thread's two stacks are mappings of ours, which neither pthread nor anything else frees: every thread the game created
 * (saves and content checks, about 8 for each load) kept 64 KiB and more of address space and its touched pages for good,
 * and two entries of runtime_low_map's fixed table. Stacks of threads that are gone are used again for new ones, as the
 * PS4's libthr does. The records stay (a handle must never name another thread). BB_THREAD_RECLAIM=0 turns it off. */
typedef struct Stack { void *memory; size_t bytes; struct Stack *next; } Stack;
static Stack *stack_pool;                          /* under lock */
static GuestThread *dead_threads;                  /* under lock: finished, not reclaimed */
static size_t stacks_made, stacks_reused, stacks_free, stacks_free_bytes, reclaimed_count;
static int reclaim_on(void) {
    static int on=-1;
    if (on<0) { const char *env=getenv("BB_THREAD_RECLAIM"); on=!env || strcmp(env,"0"); }
    return on && !runtime_title()->bloodborne_code;
}
/* The host thread no longer exists: it cannot touch its stack. A false "still there" (the id reused) only delays. */
static int host_gone(const GuestThread *t) {
    const long tid=atomic_load(&t->tid);
    if (!tid) return 0;
#if defined(__linux__)
    return syscall(SYS_tgkill,getpid(),(pid_t)tid,0)==-1 && errno==ESRCH;
#elif defined(__APPLE__) /* the Mac's tests */
    thread_basic_info_data_t info;
    mach_msg_type_number_t count=THREAD_BASIC_INFO_COUNT;
    return thread_info((thread_act_t)tid,THREAD_BASIC_INFO,(thread_info_t)&info,&count)!=KERN_SUCCESS;
#else
    return 0;
#endif
}
static void put_stack(void *memory,size_t bytes) {
    Stack *s=memory ? malloc(sizeof(*s)) : NULL;
    if (!s) return;
    *s=(Stack){memory,bytes,stack_pool}; stack_pool=s;
    ++stacks_free; stacks_free_bytes+=bytes;
}
/* Joined threads (pthread_join has returned) and detached ones whose host thread is gone. A joinable thread that
 * nobody joins keeps its stacks, as on the PS4. */
static void reclaim(void) {
    if (!reclaim_on()) return;
    pthread_mutex_lock(&lock);
    for (GuestThread **link=&dead_threads;*link;) {
        GuestThread *t=*link;
        if (!(t->reaped || (t->detached && t->detach_done && host_gone(t)))) { link=&t->dead; continue; }
        *link=t->dead;
        put_stack(t->host_stack,t->host_stack_bytes);
        put_stack(t->guest_stack,t->guest_stack_size);
        free(t->tls_block);
        t->host_stack=NULL; t->guest_stack=NULL; t->tls_block=NULL; t->tcb=NULL; t->reclaimed=1;
        ++reclaimed_count;
    }
    pthread_mutex_unlock(&lock);
}
/* A stack of exactly this size: a used one, emptied (zero pages, as from a new mapping), or a new mapping. */
static void *take_stack(size_t bytes) {
    void *memory=NULL;
    bytes=(bytes+16383)&~(size_t)16383;
    pthread_mutex_lock(&lock);
    for (Stack **link=&stack_pool;*link;link=&(*link)->next)
        if ((*link)->bytes==bytes) {
            Stack *s=*link; *link=s->next; memory=s->memory; free(s);
            --stacks_free; stacks_free_bytes-=bytes; ++stacks_reused;
            break;
        }
    if (!memory) ++stacks_made;
    pthread_mutex_unlock(&lock);
    if (!memory) return runtime_low_map(bytes,PROT_READ|PROT_WRITE);
#ifdef __linux__
    if (madvise(memory,bytes,MADV_DONTNEED)) memset(memory,0,bytes);
#else
    memset(memory,0,bytes); /* MADV_DONTNEED keeps the bytes there */
#endif
    return memory;
}
static size_t stack_size_rounded(size_t bytes) { return (bytes+16383)&~(size_t)16383; }
void runtime_thread_stats(RuntimeThreadStats *out) {
    reclaim();
    pthread_mutex_lock(&lock);
    *out=(RuntimeThreadStats){.created=created,.exited=exited,.joined=joined_count,.reclaimed=reclaimed_count,
        .stacks_made=stacks_made,.stacks_reused=stacks_reused,.stacks_free=stacks_free,.stacks_free_bytes=stacks_free_bytes};
    for (GuestThread *t=dead_threads;t;t=t->dead) ++out->unreclaimed;
    pthread_mutex_unlock(&lock);
}

void runtime_set_main_tls(const void *data,uint64_t filesz,uint64_t memsz,uint64_t align) {
    tls_template=data; tls_filesz=filesz; tls_memsz=memsz; tls_align=align ? align : 16;
}
static uint64_t tls_offset(void) { return (tls_memsz+tls_align-1)&~(tls_align-1); }
/* Build TCB/static TLS for the calling host thread and point GS at it. */
static void attach(GuestThread *t) {
    uint64_t offset=tls_offset();
    size_t total=offset+256;
    unsigned char *block=aligned_alloc(64,(total+63)&~(size_t)63);
    if (!block) { fputs("Cannot allocate guest TLS\n",stderr); exit(1); }
    memset(block,0,total);
    if (tls_filesz) memcpy(block,tls_template,tls_filesz);
    uint64_t *tcb=(uint64_t *)(block+offset);
    static uint64_t dtv[3];
    tcb[0]=(uint64_t)(uintptr_t)tcb;         /* tcb_self */
    tcb[1]=(uint64_t)(uintptr_t)dtv;         /* tcb_dtv (static module only) */
    tcb[2]=(uint64_t)(uintptr_t)t;           /* tcb_thread */
    t->tls_block=block; t->tcb=tcb;
    guest_cpu_set_gs(tcb);
    current=t;
}
/* bbport: a thread's record is its ScePthread handle, and the game packs handles into 40-bit fields:
 * the owner of Bloodborne's hybrid lock (guest 0x20368c0) is masked to 0xffffffffff and then compared
 * with the whole handle, so a handle above 40 bits never matches its own lock and the thread sleeps
 * on its semaphore forever (lamp travel hung at loading: upstream bloodborne_pc #193). Bionic's heap
 * gives no such promise (a kernel with a 48-bit address space). Records come from low memory (below
 * 40 bits, zeroed), carved out of 256 KiB pieces; they are never freed (as before). */
static GuestThread *low_record(void) {
    static pthread_mutex_t pool_lock=PTHREAD_MUTEX_INITIALIZER;
    static unsigned char *pool;
    static size_t left;
    const size_t size=(sizeof(GuestThread)+63)&~(size_t)63, piece=256*1024;
    void *record=NULL;
    pthread_mutex_lock(&pool_lock);
    if (left<size) {
        pool=runtime_low_map(piece,PROT_READ|PROT_WRITE);
        left=pool ? piece : 0;
    }
    if (left>=size) { record=pool; pool+=size; left-=size; }
    pthread_mutex_unlock(&pool_lock);
    return record;
}
static GuestThread *new_thread(void) {
    GuestThread *t=low_record();
    if (!t) {
        fputs("Runtime: no low memory for a thread record; its handle may not fit 40 bits\n",stderr);
        t=calloc(1,sizeof(*t));
    }
    if (!t) return NULL;
    t->attr=(ThreadAttr){.magic=ATTR_MAGIC,.policy=1,.prio=DEFAULT_PRIO,.stack=DEFAULT_STACK,.affinity=0x7f};
    atomic_init(&t->started,0); atomic_init(&t->released,0);
    return t;
}
static void publish(GuestThread *t) {
    pthread_mutex_lock(&lock); t->next=threads; threads=t; pthread_mutex_unlock(&lock);
}
/* Host threads that call into guest code without being created by the guest
 * (the main thread, test threads) get a record on first use. */
GuestThread *runtime_thread_current(void) {
    if (current) return current;
    GuestThread *t=new_thread();
    if (!t) { fputs("Cannot allocate guest thread\n",stderr); exit(1); }
    t->host=pthread_self(); t->host_owned=1;
    snprintf(t->name,sizeof(t->name),"host");
    attach(t); publish(t);
    return t;
}
/* Host threads that call guest code (HLE decoders invoking guest callbacks) need
 * a TCB/TLS like guest threads; the record lives until process exit. */
void runtime_thread_attach_host(const char *name) {
    if (current) return; /* already a guest thread or attached: keep its name */
    GuestThread *t=runtime_thread_current();
    snprintf(t->name,sizeof(t->name),"%s",name ? name : "host");
}
void runtime_thread_attach_main(void) {
    GuestThread *t=runtime_thread_current();
    snprintf(t->name,sizeof(t->name),"main");
}
static GuestThread *find_thread(void *handle) {
    GuestThread *found=NULL;
    pthread_mutex_lock(&lock);
    for (GuestThread *t=threads;t;t=t->next) if (t==handle) { found=t; break; }
    pthread_mutex_unlock(&lock);
    return found;
}
static ThreadAttr *find_attr(ThreadAttr **slot) {
    if (!slot || !*slot) return NULL;
    ThreadAttr *found=NULL;
    pthread_mutex_lock(&lock);
    for (ThreadAttr *a=attributes;a;a=a->next) if (a==*slot && a->magic==ATTR_MAGIC) { found=a; break; }
    pthread_mutex_unlock(&lock);
    return found;
}

static ABI void *thread_self(void) { return runtime_thread_current(); }
static ABI int32_t *guest_error(void) { return &guest_errno; }
int32_t *runtime_errno(void) { return &guest_errno; }

static ABI int32_t attr_init(ThreadAttr **out) {
    if (!out) return ERR(22);
    ThreadAttr *a=calloc(1,sizeof(*a));
    if (!a) return ERR(12);
    *a=(ThreadAttr){.magic=ATTR_MAGIC,.policy=1,.prio=DEFAULT_PRIO,.inherit=4,.stack=DEFAULT_STACK,.guard=4096,.affinity=0x7f};
    pthread_mutex_lock(&lock); a->next=attributes; attributes=a; pthread_mutex_unlock(&lock);
    *out=a; return 0;
}
static ABI int32_t attr_destroy(ThreadAttr **slot) {
    ThreadAttr *a=find_attr(slot);
    if (!a) return ERR(22);
    pthread_mutex_lock(&lock);
    ThreadAttr **link=&attributes;
    while (*link!=a) link=&(*link)->next;
    *link=a->next; a->magic=0;
    pthread_mutex_unlock(&lock);
    free(a); *slot=NULL; return 0;
}
static ABI int32_t attr_get(void *thread,ThreadAttr **out) {
    ThreadAttr *a=find_attr(out);
    if (!a || !thread) return ERR(22);
    GuestThread *t=find_thread(thread);
    if (!t) return ERR(3);
    ThreadAttr *next=a->next;
    *a=t->attr; a->magic=ATTR_MAGIC; a->next=next;
    a->detached=t->detached;
    return 0;
}
static ABI int32_t attr_set_stack(ThreadAttr **slot,uint64_t size) {
    ThreadAttr *a=find_attr(slot);
    if (!a || size<16384) return ERR(22);
    a->stack=size; return 0;
}
static ABI int32_t attr_get_stack(ThreadAttr **slot,uint64_t *size) {
    ThreadAttr *a=find_attr(slot);
    if (!a || !size) return ERR(22);
    *size=a->stack; return 0;
}
static ABI int32_t attr_set_detach(ThreadAttr **slot,int state) {
    ThreadAttr *a=find_attr(slot);
    if (!a || (state!=0 && state!=1)) return ERR(22);
    a->detached=state; return 0;
}
static ABI int32_t attr_get_detach(ThreadAttr **slot,int *state) {
    ThreadAttr *a=find_attr(slot);
    if (!a || !state) return ERR(22);
    *state=a->detached; return 0;
}
static ABI int32_t attr_set_policy(ThreadAttr **slot,int policy) {
    ThreadAttr *a=find_attr(slot);
    if (!a || policy<1 || policy>3) return ERR(22);
    a->policy=policy; return 0;
}
static ABI int32_t attr_set_inherit(ThreadAttr **slot,int inherit) {
    ThreadAttr *a=find_attr(slot);
    if (!a || (inherit!=0 && inherit!=4)) return ERR(22);
    a->inherit=inherit; return 0;
}
static ABI int32_t attr_set_param(ThreadAttr **slot,const int *param) {
    ThreadAttr *a=find_attr(slot);
    if (!a || !param) return ERR(22);
    a->prio=*param; return 0;
}
static ABI int32_t attr_get_param(ThreadAttr **slot,int *param) {
    ThreadAttr *a=find_attr(slot);
    if (!a || !param) return ERR(22);
    *param=a->prio; return 0;
}
static ABI int32_t attr_set_affinity(ThreadAttr **slot,uint64_t mask) {
    ThreadAttr *a=find_attr(slot);
    if (!a) return ERR(22);
    a->affinity=mask; return 0;
}
static ABI int32_t attr_affinity(ThreadAttr **slot,uint64_t *mask) {
    ThreadAttr *a=find_attr(slot);
    if (!a || !mask) return ERR(22);
    *mask=a->affinity; return 0;
}
static ABI int32_t attr_set_guard(ThreadAttr **slot,uint64_t size) {
    ThreadAttr *a=find_attr(slot);
    if (!a) return ERR(22);
    a->guard=size; return 0;
}

/* Linux thread names hold 15 characters; longer ones would be rejected. */
static void set_host_name(const char *name) {
    char host[16]={0};
    memcpy(host,name,strnlen(name,sizeof(host)-1));
    pthread_setname_np(pthread_self(),host);
    bbgpu_adpf_thread_named(host);
}
/* BB_THREAD_START_DELAY_US (with BB_THREAD_START_DELAY_NAME, a part of the thread's name; diagnostics): widens the window
 * between scePthreadCreate and the entry's first instruction, for the movie's audio thread race (wait_started). */
static void delay_start(GuestThread *t) {
    const char *env=getenv("BB_THREAD_START_DELAY_US");
    const long long usec=env ? strtoll(env,NULL,10) : 0;
    if (usec<=0) return;
    const char *name=getenv("BB_THREAD_START_DELAY_NAME");
    if (name && *name && !strstr(t->name,name)) return;
    struct timespec nap={(time_t)(usec/1000000),(long)(usec%1000000)*1000};
    fprintf(stderr,"Runtime: guest thread '%s' start delayed %lld us\n",t->name,usec);
    while (nanosleep(&nap,&nap) && errno==EINTR) {}
}
/* The game creates the opening movie's audio thread behind a mutex of the movie's player and frees that mutex when the movie
 * is torn down, possibly before the thread first ran: the thread then hit the game's own DLLightMutex panic (upstream #392,
 * DLLightMutex.cpp(126)). scePthreadCreate and scePthreadDetach wait until the new thread is about to run its entry. No lock is
 * held here, and the wait is bounded (BB_THREAD_DETACH_GRACE_US, 50 ms by default; 0: no wait) so a thread that never starts
 * cannot hold the game up. (upstream 0.8, from deadinside28/bloodborne_pc 05c5e84 by deadinside) */
static void wait_started(GuestThread *t) {
    if (atomic_load_explicit(&t->started,memory_order_acquire)) return;
    static long long grace=-1;
    if (grace<0) {
        const char *env=getenv("BB_THREAD_DETACH_GRACE_US");
        const long long v=env && *env ? strtoll(env,NULL,10) : 50000;
        grace=v<0 ? 0 : v>3600000000LL ? 3600000000LL : v; /* at most an hour */
    }
    if (grace<=0) return;
    const uint64_t deadline=runtime_wait_clock()+(uint64_t)grace*1000;
    while (!atomic_load_explicit(&t->started,memory_order_acquire)) {
        if (runtime_wait_clock()>=deadline) break;
        struct timespec nap={0,200000}; /* 200 us: a host thread's start is a few ms at most */
        nanosleep(&nap,NULL);
    }
    if (!atomic_load_explicit(&t->started,memory_order_acquire))
        fprintf(stderr,"Runtime: guest thread '%s' did not start within %lld us\n",t->name,grace);
}
/* Metaphor writes "in progress" into a job's state after scePthreadCreate has returned, and the new thread writes "done" into
 * the same word: a thread that ends before the creator goes on is never noticed (loading screen for ever, about every second
 * start). On the PS4 the creator is always first. So for a title other than Bloodborne, create does not wait for the thread
 * (wait_started); the thread waits for the creator to leave create, and BB_THREAD_START_GRACE_US (200) longer. */
static int creator_first(void) { return !runtime_title()->bloodborne_code; }
static void wait_creator(GuestThread *t) {
    if (!creator_first()) return;
    static _Atomic long long grace=-1;
    long long us=atomic_load(&grace);
    if (us<0) {
        const char *env=getenv("BB_THREAD_START_GRACE_US");
        us=env && *env ? strtoll(env,NULL,10) : 200;
        us=us<0 ? 0 : us>1000000 ? 1000000 : us;
        atomic_store(&grace,us);
    }
    struct timespec nap={0,20000};
    while (!atomic_load_explicit(&t->released,memory_order_acquire)) nanosleep(&nap,NULL);
    if (us) { struct timespec more={(time_t)(us/1000000),(long)(us%1000000)*1000}; while (nanosleep(&more,&more) && errno==EINTR) {} }
}
#pragma weak runtime_content_thread_end /* the thread tests link without runtime_content.c */
static void *host_start(void *p) {
    GuestThread *t=p;
#if defined(__linux__)
    atomic_store(&t->tid,(long)syscall(SYS_gettid));
#elif defined(__APPLE__)
    atomic_store(&t->tid,(long)pthread_mach_thread_np(pthread_self()));
#endif
    attach(t);
    set_host_name(t->name);
    if (t->guest_stack) guest_cpu_thread_stack(t->guest_stack+t->guest_stack_size,t->guest_stack_size);
    const uint64_t argument=(uint64_t)(uintptr_t)t->argument;
    delay_start(t);
    wait_creator(t);
    /* The last point before the entry's first instruction (wait_started). */
    atomic_store_explicit(&t->started,1,memory_order_release);
    if (!setjmp(t->exit_jump)) {
        /* bbport online: a host entry (gpu/bbnet20's NP and signaling threads) is called as host code on this thread,
         * which has a guest TCB and guest stack for the game's callbacks it makes (GuestCall); handing it to the
         * guest CPU would run the host function's arm64 code as x86-64. */
        if (t->host_entry) t->result=t->entry(t->argument);
        else t->result=(void *)(uintptr_t)guest_cpu_call((uintptr_t)t->entry,1,&argument);
    } else guest_cpu_abandon();
    if (runtime_content_thread_end) runtime_content_thread_end();
    atomic_store(&t->cancel,0);
    runtime_thread_dtors();
    runtime_thread_keys_cleanup();
    guest_cpu_thread_end();
    pthread_mutex_lock(&lock); t->finished=1; ++exited; t->dead=dead_threads; dead_threads=t; pthread_cond_broadcast(&finished_cond); pthread_mutex_unlock(&lock);
    return t->result;
}
static int32_t create(GuestThread **out,ThreadAttr **attr_slot,GuestEntry entry,void *argument,const char *name,int host_entry) {
    if (!out || !entry) return ERR(22);
    ThreadAttr *a=NULL;
    if (attr_slot && !(a=find_attr(attr_slot))) return ERR(22);
    reclaim();
    GuestThread *t=new_thread();
    if (!t) return ERR(12);
    if (a) { t->attr=*a; t->attr.next=NULL; }
    t->entry=entry; t->argument=argument; t->detached=t->attr.detached; t->host_entry=host_entry;
    snprintf(t->name,sizeof(t->name),"%s",name ? name : "guest");
    pthread_attr_t host;
    pthread_attr_init(&host);
    uint64_t stack=t->attr.stack<MIN_STACK ? MIN_STACK : t->attr.stack;
    /* Host code (TLS, protobuf, asio) needs far more stack than the 128 KiB the game asks of its NP threads;
     * the guest stack, for the game's callbacks they make, keeps at least 1 MiB. */
    uint64_t host_stack=stack;
    if (host_entry) { if (host_stack<HOST_ENTRY_STACK) host_stack=HOST_ENTRY_STACK; if (stack<DEFAULT_STACK) stack=DEFAULT_STACK; }
    /* Stacks below 1 TiB as on PS4; guest code may pack stack addresses. */
    size_t stack_bytes=(size_t)host_stack+STACK_MARGIN;
    stack_bytes=stack_size_rounded(stack_bytes);
    void *stack_memory=take_stack(stack_bytes);
    if (stack_memory) { t->host_stack=stack_memory; t->host_stack_bytes=stack_bytes; }
    if (stack_memory) pthread_attr_setstack(&host,stack_memory,stack_bytes);
    else pthread_attr_setstacksize(&host,stack_bytes);
#ifndef GUEST_CPU_NATIVE
    t->guest_stack=take_stack((size_t)stack);
    if (!t->guest_stack) { fputs("STOP: cannot allocate a guest thread stack\n",stderr); exit(21); }
    t->guest_stack_size=stack_size_rounded((size_t)stack);
#endif
    publish(t);
    /* Publish the handle before the thread can run and inspect itself. */
    *out=t;
    int e=pthread_create(&t->host,&host,host_start,t);
    pthread_attr_destroy(&host);
    if (e) { fprintf(stderr,"STOP: host pthread_create failed: %d\n",e); exit(21); }
    /* The game may free what the new thread first uses as soon as this returns (the movie). */
    if (!creator_first()) wait_started(t);
    if (t->detached) {
        pthread_detach(t->host);
        pthread_mutex_lock(&lock); t->detach_done=1; pthread_mutex_unlock(&lock);
    }
    pthread_mutex_lock(&lock); ++created; pthread_mutex_unlock(&lock);
    printf("Runtime: guest thread '%s' created (stack=%llu, prio=%d)\n",t->name,(unsigned long long)stack,t->attr.prio);
    atomic_store_explicit(&t->released,1,memory_order_release); /* wait_creator; nothing of t is used after this */
    return 0;
}
static ABI int32_t thread_create(GuestThread **out,ThreadAttr **attr,GuestEntry entry,void *argument,const char *name) {
    const int32_t r=create(out,attr,entry,argument,name,0);
    if (r) { /* diagnostics: a failing create is retried by the game for ever (first failures only) */
        static _Atomic int logged;
        if (logged++ < 8) fprintf(stderr,"Runtime: thread_create('%s') failed %#x (out %p, attr %p -> %p, entry %p)\n",name ? name : "?",(unsigned)r,
                                  (void *)out,(void *)attr,attr ? (void *)*attr : NULL,(void *)entry);
    }
    return r;
}
/* Join and detach as on the PS4 (FreeBSD's libthr), for a title other than Bloodborne; BB_THREAD_JOIN_RULES=0 turns it off.
 * - A thread that was joined no longer exists (ESRCH). Metaphor detaches threads it has just joined (+0x104cb6a, +0x104cb77):
 *   the host's pthread_detach of a joined thread is undefined, and bionic ends the process for it.
 * - scePthreadDetach does not wait for the thread's start: that would let the thread run before the creator's next write
 *   again (wait_creator).
 * - pthread_join is a cancellation point; a cancelled join leaves the thread joinable. */
static int join_rules(void) {
    if (!creator_first()) return 0;
    const char *env=getenv("BB_THREAD_JOIN_RULES");
    return !env || strcmp(env,"0");
}
static int cancel_pending(void) { return current && !current->host_owned && atomic_load(&current->cancel); }
/* Waits for the end of t, acting on a cancellation of the waiting thread. */
static void wait_finished(GuestThread *t) {
    runtime_thread_cancel_cond(&finished_cond);
    pthread_mutex_lock(&lock);
    while (!t->finished) {
        if (cancel_pending()) {
            t->joined=0;
            pthread_mutex_unlock(&lock);
            runtime_thread_cancel_cond(NULL);
            runtime_thread_testcancel(); /* does not return */
        }
        /* runtime_thread_cancel broadcasts without the lock: a wake-up can be missed, so look again after 10 ms. */
        struct timespec end;
        clock_gettime(CLOCK_REALTIME,&end);
        end.tv_nsec+=10000000;
        if (end.tv_nsec>=1000000000) { end.tv_nsec-=1000000000; ++end.tv_sec; }
        pthread_cond_timedwait(&finished_cond,&lock,&end);
    }
    pthread_mutex_unlock(&lock);
    runtime_thread_cancel_cond(NULL);
}
static ABI int32_t thread_join(GuestThread *t,void **result) {
    if (!find_thread(t) || t->host_owned) return ERR(3);
    if (t==current) return ERR(11);
    const int rules=join_rules();
    pthread_mutex_lock(&lock);
    const int32_t refused=rules && t->reaped ? ERR(3) : t->detached || t->joined ? ERR(22) : 0;
    if (!refused) t->joined=1;
    pthread_mutex_unlock(&lock);
    if (refused) return refused;
    if (rules) wait_finished(t);
    void *value=NULL;
    int e=pthread_join(t->host,&value);
    if (e) { fprintf(stderr,"STOP: host pthread_join failed: %d\n",e); exit(21); }
    if (result) *result=t->result;
    pthread_mutex_lock(&lock); t->reaped=1; ++joined_count; pthread_mutex_unlock(&lock);
    reclaim();
    return 0;
}
static ABI int32_t thread_detach(GuestThread *t) {
    if (!find_thread(t)) return ERR(3);
    const int rules=join_rules();
    pthread_mutex_lock(&lock);
    const int32_t refused=rules && t->reaped ? ERR(3) : t->detached || (rules && t->joined) ? ERR(22) : 0;
    if (!refused) t->detached=1;
    pthread_mutex_unlock(&lock);
    if (refused) return refused;
    if (!t->host_owned) {
        if (!rules) wait_started(t);
        pthread_detach(t->host);
        pthread_mutex_lock(&lock); t->detach_done=1; pthread_mutex_unlock(&lock);
    }
    return 0;
}
static ABI __attribute__((noreturn)) void thread_exit(void *value) {
    GuestThread *t=runtime_thread_current();
    if (t->host_owned) { fputs("STOP: pthread_exit on host-owned/main thread\n",stderr); exit(21); }
    t->result=value;
    /* No host unwinder: guest frames have no registered FDEs. */
    longjmp(t->exit_jump,1);
}
/* pthread_exit for the online module's threads (gpu/bbnet20): ends the calling thread, host or guest. */
__attribute__((noreturn)) void runtime_thread_exit(void *value) { thread_exit(value); }
static ABI int32_t thread_yield(void) { sched_yield(); return 0; }
static ABI int32_t thread_get_prio(GuestThread *t,int *prio) {
    if (!find_thread(t)) return ERR(3);
    if (!prio) return ERR(22);
    *prio=t->attr.prio; return 0;
}
static ABI int32_t thread_set_prio(GuestThread *t,int prio) {
    if (!find_thread(t)) return ERR(3);
    t->attr.prio=prio; return 0;
}
static ABI int32_t thread_set_affinity(GuestThread *t,uint64_t mask) {
    if (!find_thread(t)) return ERR(3);
    t->attr.affinity=mask; return 0;
}
static ABI int32_t thread_get_affinity(GuestThread *t,uint64_t *mask) {
    if (!find_thread(t)) return ERR(3);
    if (!mask) return ERR(22);
    *mask=t->attr.affinity; return 0;
}
static ABI int32_t thread_rename(GuestThread *t,const char *name) {
    if (!find_thread(t)) return ERR(3);
    if (!name) return ERR(22);
    snprintf(t->name,sizeof(t->name),"%s",name);
    if (t==current) set_host_name(t->name);
    return 0;
}
static ABI int32_t thread_equal(GuestThread *a,GuestThread *b) { return a==b; }

/* For runtime_posix_extra.c and the waits. Priorities: smaller numbers are higher. */
int runtime_thread_current_priority(void) { return runtime_thread_current()->attr.prio; }
int runtime_thread_sched(void *handle,int32_t *policy,int32_t *priority,int set) {
    GuestThread *t=find_thread(handle);
    if (!t) return 3; /* ESRCH */
    if (set) { t->attr.policy=*policy; t->attr.prio=*priority; }
    else { *policy=t->attr.policy; *priority=t->attr.prio; }
    return 0;
}
int runtime_thread_name(void *handle,char out[32]) {
    GuestThread *t=find_thread(handle);
    if (!t) return 3;
    snprintf(out,32,"%s",t->name);
    return 0;
}
/* Deferred cancellation only, acted on where runtime_thread_testcancel is called: sleeps, condition variables,
 * the sockets and pthread_join. A thread blocked elsewhere (the kernel's semaphores and event flags: whether the PS4
 * cancels those is not known) ends when it next comes to one of these. */
int runtime_thread_cancel(void *handle) {
    GuestThread *t=find_thread(handle);
    if (!t || t->finished) return 3;
    atomic_store(&t->cancel,1);
    printf("Runtime: guest thread '%s': cancel asked\n",t->name);
    pthread_cond_t *c=atomic_load(&t->cancel_cond);
    if (c) pthread_cond_broadcast(c); /* a spurious wake-up for the others */
    return 0;
}
void runtime_thread_testcancel(void) {
    GuestThread *t=current;
    if (!t || t->host_owned || !atomic_load(&t->cancel)) return;
    atomic_store(&t->cancel,0);
    printf("Runtime: guest thread '%s': cancelled\n",t->name);
    thread_exit((void *)(uintptr_t)1); /* PTHREAD_CANCELED */
}
void runtime_thread_cancel_cond(pthread_cond_t *cond) { if (current) atomic_store(&current->cancel_cond,cond); }

/* POSIX (libScePosix) variants return positive errno values. */
static int32_t posix(int32_t r) { return r ? (int32_t)((uint32_t)r&0xffff) : 0; }
static ABI int32_t posix_attr_init(ThreadAttr **a) { return posix(attr_init(a)); }
static ABI int32_t posix_attr_destroy(ThreadAttr **a) { return posix(attr_destroy(a)); }
static ABI int32_t posix_attr_set_detach(ThreadAttr **a,int s) { return posix(attr_set_detach(a,s)); }
static ABI int32_t posix_attr_set_stack(ThreadAttr **a,uint64_t s) { return posix(attr_set_stack(a,s)); }
static ABI int32_t posix_attr_set_param(ThreadAttr **a,const int *p) { return posix(attr_set_param(a,p)); }
static ABI int32_t posix_create(GuestThread **t,ThreadAttr **a,GuestEntry e,void *arg) { return posix(create(t,a,e,arg,"posix",0)); }
static ABI int32_t posix_create_name(GuestThread **t,ThreadAttr **a,GuestEntry e,void *arg,const char *name) { return posix(create(t,a,e,arg,name,0)); }
static ABI int32_t posix_join(GuestThread *t,void **r) { return posix(thread_join(t,r)); }

int32_t runtime_thread_spawn(void **out,void *(ABI *entry)(void *),void *argument,uint64_t stack,const char *name) {
    ThreadAttr *attr=NULL;
    int32_t r=attr_init(&attr);
    if (!r && stack) r=attr_set_stack(&attr,stack<16384 ? 16384 : stack);
    if (!r) r=create((GuestThread **)out,&attr,(GuestEntry)entry,argument,name,1);
    if (attr) attr_destroy(&attr);
    return posix(r);
}
/* The same for a guest function (a start routine the game gave to sceNpCreateThread). */
int32_t runtime_thread_spawn_guest(void **out,void *(ABI *entry)(void *),void *argument,uint64_t stack,const char *name) {
    ThreadAttr *attr=NULL;
    int32_t r=attr_init(&attr);
    if (!r && stack) r=attr_set_stack(&attr,stack<16384 ? 16384 : stack);
    if (!r) r=create((GuestThread **)out,&attr,(GuestEntry)entry,argument,name,0);
    if (attr) attr_destroy(&attr);
    return posix(r);
}
int32_t runtime_thread_join_spawned(void *thread,void **result) {
    return posix(thread_join((GuestThread *)thread,result));
}

uintptr_t runtime_thread_resolve(const char *name) {
    static const struct { const char *nid; void *fn; } table[]={
        {"aI+OeCz8xrQ#p#J",thread_self}, {"EotR8a3ASf4#I#J",thread_self},
        {"9BcDykPmo1I#p#J",guest_error},
        {"nsYoNRywwNg#p#J",attr_init}, {"62KCwEMmzcM#p#J",attr_destroy},
        {"x1X76arYMxU#p#J",attr_get}, {"8+s5BzZjxSg#p#J",attr_affinity},
        {"UTXzJbWhhTE#p#J",attr_set_stack}, {"-Wreprtu0Qs#p#J",attr_set_detach},
        {"4+h9EzwKF4I#p#J",attr_set_policy}, {"DzES9hQF4f4#p#J",attr_set_param},
        {"3qxgM4ezETA#p#J",attr_set_affinity}, {"eXbUSpEaTsA#p#J",attr_set_inherit},
        {"JaRMy+QcpeU#p#J",attr_get_detach}, {"-fA+7ZlGDQs#p#J",attr_get_stack},
        {"FXPWHNk8Of0#p#J",attr_get_param}, {"El+cQ20DynU#p#J",attr_set_guard},
        {"6UgtwV+0zb4#p#J",thread_create}, {"onNY9Byn-W8#p#J",thread_join},
        {"4qGrR6eoP9Y#p#J",thread_detach}, {"3kg7rT0NQIs#p#J",thread_exit},
        {"T72hz6ffq08#p#J",thread_yield}, {"1tKyG7RlMJo#p#J",thread_get_prio},
        {"W0Hpm2X0uPE#p#J",thread_set_prio}, {"bt3CTBKmGyI#p#J",thread_set_affinity}, {"rcrVFJsQWRY#p#J",thread_get_affinity},
        {"GBUY7ywdULE#p#J",thread_rename}, {"3PtV6p3QNX4#p#J",thread_equal},
        {"wtkt-teR1so#I#J",posix_attr_init}, {"zHchY8ft5pk#I#J",posix_attr_destroy},
        {"E+tyo3lp5Lw#I#J",posix_attr_set_detach}, {"2Q0z6rnBrTE#I#J",posix_attr_set_stack},
        {"euKRgm0Vn2M#I#J",posix_attr_set_param}, {"OxhIB8LB-PQ#I#J",posix_create},
        {"Jmi+9w9u0E4#I#J",posix_create_name}, {"h9CcP3J0oVM#I#J",posix_join},
        {"FJrT5LuUBAU#I#J",thread_exit},
    };
    for (size_t i=0;i<sizeof(table)/sizeof(*table);++i)
        if (!strcmp(name,table[i].nid)) return (uintptr_t)table[i].fn;
    return 0;
}
void runtime_thread_report(void) {
    pthread_mutex_lock(&lock);
    printf("Runtime: guest threads created=%zu, exited=%zu, joined=%zu\n",created,exited,joined_count);
    pthread_mutex_unlock(&lock);
}
#else
uintptr_t runtime_thread_resolve(const char *name) { (void)name; return 0; }
void runtime_thread_report(void) {}
void runtime_thread_stats(RuntimeThreadStats *out) { memset(out,0,sizeof(*out)); }
void runtime_thread_attach_main(void) {}
void runtime_set_main_tls(const void *d,uint64_t f,uint64_t m,uint64_t a) { (void)d;(void)f;(void)m;(void)a; }
#endif

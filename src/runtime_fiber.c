/* SPDX-License-Identifier: GPL-2.0-or-later
 * libSceFiber for the ahead-of-time recompiled guest (AArch64 hosts). Design and invariants: docs/mt/fiber.md.
 * Argument checks, error codes, the guest object layout and the state machine follow shadPS4's src/core/libraries/fiber/fiber.cpp
 * (GPL-2.0-or-later, Copyright 2025 shadPS4 Emulator Project); the switching is this port's own.
 *
 * A fiber that has started and not ended owns an execution: a host stack (the translated code keeps its locals and return addresses
 * there) and a guest context (registers). The guest stack is the context memory the game gave. A switch changes the guest context and the
 * host stack together; no guest register is copied. An execution may be resumed by any host thread. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "runtime.h"
#if defined(__aarch64__)
#include "guest_cpu.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#define ERR_NULL ((int32_t)0x80590001)
#define ERR_ALIGNMENT ((int32_t)0x80590002)
#define ERR_RANGE ((int32_t)0x80590003)
#define ERR_INVALID ((int32_t)0x80590004)
#define ERR_PERMISSION ((int32_t)0x80590005)
#define ERR_STATE ((int32_t)0x80590006)

enum { STATE_RUN = 1, STATE_IDLE = 2, STATE_TERMINATED = 3 };
enum { FLAG_SET_FPU = 0x100 };
#define MAGIC_START 0xdef1649cu
#define MAGIC_END 0xb37592a0u
#define OPT_MAGIC 0xbb40e64du
#define STACK_SIGNATURE UINT64_C(0x7149f2ca7149f2ca)
#define CONTEXT_MINIMUM 512
#define SDK_3_50 0x3500000u
#define GUARD_SIZE (64u << 10)
#define DEFAULT_HOST_STACK (2u << 20)

typedef struct Execution Execution;
/* The guest's OrbisFiber (opaque to the game, at most 256 bytes). `execution` is where shadPS4 keeps its saved context. */
typedef struct {
    uint32_t magic_start;
    uint32_t state; /* atomic */
    uint64_t entry, arg_on_initialize;
    void *addr_context;
    uint64_t size_context;
    char name[32];
    Execution *execution; /* null: the next entry starts at `entry` */
    uint32_t flags;
    void *context_start, *context_end;
    uint32_t magic_end;
} Fiber;
_Static_assert(sizeof(Fiber) <= 256, "OrbisFiber");

struct Execution {
    void *sp;           /* saved host stack pointer while suspended */
    uint8_t *stack;     /* the mapping: guard, then the host stack */
    size_t size;
    GuestContext *guest;
    Fiber *owner;       /* null: in the pool */
    uintptr_t context_lo, context_hi; /* the owner's guest stack */
    int suspended;      /* switched away from and complete: may be resumed or reclaimed */
    Execution *next;    /* every execution ever made */
};

/* One sceFiberRun: lives on the thread's own host stack while the thread is in fibers. */
typedef struct {
    void *thread_sp;
    GuestContext *thread_guest;
    uintptr_t guest_sp;     /* the thread's guest rsp at sceFiberRun: fibers without a context run below it */
    Fiber *current, *previous;
    Execution *current_execution, *previous_execution;
    uint64_t arg_on_run, arg_on_return;
} Run;

void bbfiber_switch(void **save_sp, void *restore_sp);
void bbfiber_start(void);

static _Thread_local Run *thread_run;
/* The only accesses of thread_run. Never inlined: after a switch the code may be on another host thread, and the compiler must not keep
 * the thread-local's address (from the thread pointer) across it. */
static __attribute__((noinline)) Run *get_run(void) { __asm__ volatile("" ::: "memory"); return thread_run; }
static __attribute__((noinline)) void set_run(Run *run) { __asm__ volatile("" ::: "memory"); thread_run = run; }

static pthread_mutex_t pool_lock = PTHREAD_MUTEX_INITIALIZER;
static Execution *executions;

static __attribute__((noreturn)) void stop(const char *what, const Fiber *f) {
    fprintf(stderr, "STOP: fiber '%.31s' (%p): %s\n", f ? f->name : "?", (const void *)f, what);
    exit(21);
}

static size_t host_stack_size(void) {
    static size_t size; /* under pool_lock */
    if (!size) {
        const char *env = getenv("BB_FIBER_HOST_STACK_KB");
        const unsigned long long kb = env ? strtoull(env, NULL, 10) : 0;
        size = kb >= 64 && kb <= (256u << 10) ? ((size_t)kb << 10) & ~(size_t)0xffff : DEFAULT_HOST_STACK;
    }
    return size;
}

/* A free execution, or a new one. Stacks come from low memory like thread stacks (host functions may hand guest code pointers into them). */
static Execution *acquire(Fiber *owner) {
    pthread_mutex_lock(&pool_lock);
    Execution *e = executions;
    while (e && e->owner) e = e->next;
    if (!e) {
        e = calloc(1, sizeof(*e));
        const size_t size = GUARD_SIZE + host_stack_size();
        uint8_t *stack = e ? runtime_low_map(size, PROT_READ | PROT_WRITE) : NULL;
        if (!stack) stop("no memory for a host stack", owner);
        if (mprotect(stack, GUARD_SIZE, PROT_NONE)) stop("cannot set the stack guard", owner);
        runtime_low_protect((uintptr_t)stack, GUARD_SIZE, PROT_NONE);
        e->stack = stack;
        e->size = size;
        e->guest = guest_cpu_context_new();
        e->next = executions;
        executions = e;
    }
    e->owner = owner;
    e->suspended = 0;
    pthread_mutex_unlock(&pool_lock);
    return e;
}
static void release(Execution *e) {
    pthread_mutex_lock(&pool_lock);
    e->owner = NULL;
    e->context_lo = e->context_hi = 0;
    pthread_mutex_unlock(&pool_lock);
}
/* A fiber object or its context memory is used anew: suspended fibers that were there cannot run any more (the game did not finalize them). */
static void reclaim(const Fiber *f, uintptr_t lo, uintptr_t hi) {
    pthread_mutex_lock(&pool_lock);
    for (Execution *e = executions; e; e = e->next) {
        if (!e->owner || !__atomic_load_n(&e->suspended, __ATOMIC_ACQUIRE)) continue;
        if (e->owner != f && !(lo < e->context_hi && e->context_lo < hi)) continue;
        e->owner = NULL;
        e->context_lo = e->context_hi = 0;
    }
    pthread_mutex_unlock(&pool_lock);
}

/* After a switch, on the stack switched to: the fiber left behind is complete now and may be taken by any thread. */
static void finish_switch(Run *run) {
    Fiber *f = run->previous;
    if (!f) return;
    Execution *e = run->previous_execution;
    run->previous = NULL;
    run->previous_execution = NULL;
    if (!f->addr_context) { /* no context: nothing to come back to, the next entry starts anew */
        f->execution = NULL;
        release(e);
    } else {
        __atomic_store_n(&e->suspended, 1, __ATOMIC_RELEASE);
    }
    __atomic_store_n(&f->state, STATE_IDLE, __ATOMIC_RELEASE);
}

static void fiber_main(Execution *e);

/* The execution that goes on as fiber f (state RUN, taken by the caller): the suspended one, or a new one that starts at the entry. */
static Execution *execution_of(const Run *run, Fiber *f) {
    Execution *e = f->execution;
    if (e) {
        if (e->owner != f) stop("its suspended state is gone (its context memory was given to another fiber)", f);
        e->suspended = 0;
        return e;
    }
    e = acquire(f);
    f->execution = e;
    uintptr_t top;
    if (f->addr_context) {
        e->context_lo = (uintptr_t)f->context_start;
        e->context_hi = (uintptr_t)f->context_end;
        top = e->context_hi;
    } else {
        top = (run->guest_sp - 128) & ~(uintptr_t)15;
    }
    const int set_fpu = (f->flags & FLAG_SET_FPU) != 0;
    guest_cpu_context_prepare(e->guest, top, set_fpu);
    uint64_t fpcr;
    __asm__ volatile("mrs %0, fpcr" : "=r"(fpcr));
    if (set_fpu) fpcr = (fpcr & ~(UINT64_C(3) << 22)) | (UINT64_C(1) << 24); /* MXCSR 0x9fc0: nearest, flush to zero */
    uint64_t *frame = (uint64_t *)(((uintptr_t)e->stack + e->size) & ~(uintptr_t)15) - 22;
    memset(frame, 0, 22 * sizeof(*frame));
    frame[0] = (uint64_t)(uintptr_t)e;           /* x19 */
    frame[1] = (uint64_t)(uintptr_t)fiber_main;  /* x20 */
    frame[11] = (uint64_t)(uintptr_t)bbfiber_start; /* x30; x29 = 0 */
    frame[20] = fpcr;
    e->sp = frame;
    return e;
}

/* The first code on a new host stack. */
static void fiber_main(Execution *e) {
    Run *run = get_run();
    Fiber *f = e->owner;
    const uint64_t args[2] = {f->arg_on_initialize, run->arg_on_run};
    finish_switch(run);
    guest_cpu_call((uintptr_t)f->entry, 2, args);
    stop("its entry function returned", f);
}

static void check_stack(const Fiber *f) {
    if (f->addr_context && *(const uint64_t *)f->context_start != STACK_SIGNATURE) stop("its context (guest stack) overflowed", f);
}
static int32_t check_fiber(const Fiber *f) {
    if (!f) return ERR_NULL;
    if ((uintptr_t)f & 7) return ERR_ALIGNMENT;
    if (f->magic_start != MAGIC_START || f->magic_end != MAGIC_END) return ERR_INVALID;
    return 0;
}
static int take(Fiber *f) {
    uint32_t expected = STATE_IDLE;
    return __atomic_compare_exchange_n(&f->state, &expected, STATE_RUN, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}

static ABI int32_t fiber_initialize(Fiber *f, const char *name, uint64_t entry, uint64_t arg, void *context, uint64_t size,
                                    const uint32_t *opt, uint32_t sdk_version) {
    if (!f || !name || !entry) return ERR_NULL;
    if ((uintptr_t)f & 7 || (uintptr_t)context & 15 || (uintptr_t)opt & 7) return ERR_ALIGNMENT;
    if (size && size < CONTEXT_MINIMUM) return ERR_RANGE;
    if (size & 15 || !context != !size) return ERR_INVALID;
    if (opt && *opt != OPT_MAGIC) return ERR_INVALID;
    reclaim(f, (uintptr_t)context, (uintptr_t)context + size);
    memset(f->name, 0, sizeof(f->name));
    memcpy(f->name, name, strnlen(name, sizeof(f->name) - 1));
    f->entry = entry;
    f->arg_on_initialize = arg;
    f->addr_context = context;
    f->size_context = size;
    f->execution = NULL;
    f->flags = sdk_version >= SDK_3_50 ? FLAG_SET_FPU : 0;
    f->context_start = context;
    f->context_end = context ? (uint8_t *)context + size : NULL;
    if (context) *(uint64_t *)context = STACK_SIGNATURE;
    f->magic_start = MAGIC_START;
    f->magic_end = MAGIC_END;
    __atomic_store_n(&f->state, STATE_IDLE, __ATOMIC_RELEASE);
    return 0;
}

static ABI int32_t fiber_finalize(Fiber *f) {
    const int32_t error = check_fiber(f);
    if (error) return error;
    uint32_t expected = STATE_IDLE;
    if (!__atomic_compare_exchange_n(&f->state, &expected, STATE_TERMINATED, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return ERR_STATE;
    if (f->execution && f->execution->owner == f) release(f->execution);
    f->execution = NULL;
    return 0;
}

static ABI int32_t fiber_run(Fiber *f, uint64_t arg_on_run, uint64_t *arg_on_return) {
    const int32_t error = check_fiber(f);
    if (error) return error;
    if (get_run()) return ERR_PERMISSION;
    if (!take(f)) return ERR_STATE;
    Run run = {0};
    run.thread_guest = guest_cpu_context_current();
    run.guest_sp = guest_cpu_stack_pointer();
    run.arg_on_run = arg_on_run;
    run.current = f;
    set_run(&run);
    run.current_execution = execution_of(&run, f);
    guest_cpu_context_enter(run.current_execution->guest);
    bbfiber_switch(&run.thread_sp, run.current_execution->sp);
    /* Some fiber returned to this thread. */
    finish_switch(&run);
    set_run(NULL);
    if (arg_on_return) *arg_on_return = run.arg_on_return;
    return 0;
}

static ABI int32_t fiber_switch(Fiber *f, uint64_t arg_on_run_to, uint64_t *arg_on_run) {
    const int32_t error = check_fiber(f);
    if (error) return error;
    Run *run = get_run();
    if (!run) return ERR_PERMISSION;
    if (!take(f)) return ERR_STATE;
    Execution *self = run->current_execution;
    check_stack(run->current);
    run->previous = run->current;
    run->previous_execution = self;
    run->current = f;
    run->arg_on_run = arg_on_run_to;
    run->current_execution = execution_of(run, f);
    guest_cpu_context_enter(run->current_execution->guest);
    bbfiber_switch(&self->sp, run->current_execution->sp);
    /* Resumed, perhaps on another thread. A fiber without a context never gets here. */
    run = get_run();
    finish_switch(run);
    if (arg_on_run) *arg_on_run = run->arg_on_run;
    return 0;
}

static ABI int32_t fiber_return_to_thread(uint64_t arg_on_return, uint64_t *arg_on_run) {
    Run *run = get_run();
    if (!run) return ERR_PERMISSION;
    Execution *self = run->current_execution;
    check_stack(run->current);
    run->previous = run->current;
    run->previous_execution = self;
    run->current = NULL;
    run->current_execution = NULL;
    run->arg_on_return = arg_on_return;
    guest_cpu_context_enter(run->thread_guest);
    bbfiber_switch(&self->sp, run->thread_sp);
    run = get_run();
    finish_switch(run);
    if (arg_on_run) *arg_on_run = run->arg_on_run;
    return 0;
}

static ABI int32_t fiber_get_self(Fiber **f) {
    if (!f) return ERR_NULL;
    Run *run = get_run();
    if (!run) return ERR_PERMISSION;
    *f = run->current;
    return 0;
}

static const RuntimeExport exports[] = {
    {"_sceFiberInitializeImpl", (void *)fiber_initialize},
    {"sceFiberFinalize", (void *)fiber_finalize},
    {"sceFiberRun", (void *)fiber_run},
    {"sceFiberSwitch", (void *)fiber_switch},
    {"sceFiberReturnToThread", (void *)fiber_return_to_thread},
    {"sceFiberGetSelf", (void *)fiber_get_self},
};
uintptr_t runtime_fiber_resolve(const char *name) { return RUNTIME_LOOKUP(exports, name); }
#else
uintptr_t runtime_fiber_resolve(const char *name) { (void)name; return 0; }
#endif

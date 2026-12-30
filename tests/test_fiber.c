/* SPDX-License-Identifier: GPL-2.0-or-later
 * src/runtime_fiber.c and src/runtime_fiber_switch.S on an AArch64 host, with a stand-in for the guest CPU: a context is a few registers,
 * and "guest" functions are host functions. tests/run_fiber_test.sh. */
#define _GNU_SOURCE
#include "runtime.h"
#include "guest_cpu.h"
#include <assert.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

/* ---- stand-in for the guest CPU ---- */
struct GuestContext { uint64_t gs, rsp, mxcsr, running; };
static _Thread_local GuestContext *self, own;
GuestContext *guest_cpu_context_current(void) { if (!self) { self = &own; own.gs = (uint64_t)(uintptr_t)&own; own.rsp = 0; } return self; }
GuestContext *guest_cpu_context_new(void) { return calloc(1, sizeof(GuestContext)); }
void guest_cpu_context_prepare(GuestContext *c, uintptr_t top, int set_fpu) { c->rsp = top; c->mxcsr = set_fpu ? 0x9fc0 : 0x1f80; c->running = 0; }
/* noinline as in the engine: the thread-local must be found again on whatever thread runs this */
__attribute__((noinline)) void guest_cpu_context_enter(GuestContext *c) { c->gs = guest_cpu_context_current()->gs; self = c; }
uintptr_t guest_cpu_stack_pointer(void) { return guest_cpu_context_current()->rsp; }
uint64_t guest_cpu_call(uintptr_t fn, unsigned n, const uint64_t *a) {
    assert(n == 2 && guest_cpu_context_current() != &own);
    ((void (*)(uint64_t, uint64_t))fn)(a[0], a[1]);
    return 0;
}
void *runtime_low_map(size_t size, int prot) { void *p = mmap(NULL, size, prot, MAP_PRIVATE | MAP_ANON, -1, 0); return p == MAP_FAILED ? NULL : p; }
void runtime_low_protect(uintptr_t s, size_t n, int p) { (void)s; (void)n; (void)p; }
static const RuntimeExport *table;
static size_t table_count;
uintptr_t runtime_lookup(const RuntimeExport *t, size_t n, const char *name) {
    table = t; table_count = n;
    for (size_t i = 0; i < n; ++i) if (!strcmp(t[i].name, name)) return (uintptr_t)t[i].function;
    return 0;
}

/* ---- the library's functions ---- */
typedef struct { _Alignas(8) unsigned char bytes[256]; } Fiber;
static int32_t (*init)(Fiber *, const char *, uint64_t, uint64_t, void *, uint64_t, const uint32_t *, uint32_t);
static int32_t (*finalize)(Fiber *);
static int32_t (*run)(Fiber *, uint64_t, uint64_t *);
static int32_t (*switch_to)(Fiber *, uint64_t, uint64_t *);
static int32_t (*return_to_thread)(uint64_t, uint64_t *);
static int32_t (*get_self)(Fiber **);
#define E_NULL ((int32_t)0x80590001)
#define E_ALIGN ((int32_t)0x80590002)
#define E_RANGE ((int32_t)0x80590003)
#define E_INVALID ((int32_t)0x80590004)
#define E_PERMISSION ((int32_t)0x80590005)
#define E_STATE ((int32_t)0x80590006)
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); exit(1); } } while (0)
static uint64_t address(void (*f)(uint64_t, uint64_t)) { return (uint64_t)(uintptr_t)f; }
static __attribute__((noinline)) uint64_t tid(void) { return (uint64_t)(uintptr_t)pthread_self(); }

/* ---- basics: arguments, on-return, contextless fibers, errors ---- */
static Fiber a, b, plain;
static _Alignas(16) unsigned char ctx_a[8192], ctx_b[8192];
static int plain_starts;
static void fiber_a(uint64_t init_arg, uint64_t arg) {
    CHECK(init_arg == 11 && arg == 100);
    CHECK(guest_cpu_context_current()->rsp == (uintptr_t)ctx_a + sizeof(ctx_a));
    CHECK(guest_cpu_context_current()->mxcsr == 0x9fc0 && guest_cpu_context_current()->gs == (uint64_t)(uintptr_t)&own);
    uint64_t fpcr; __asm__ volatile("mrs %0, fpcr" : "=r"(fpcr)); CHECK(fpcr & (1u << 24));
    Fiber *me = NULL; CHECK(get_self(&me) == 0 && me == &a);
    CHECK(get_self(NULL) == E_NULL);
    CHECK(run(&b, 0, NULL) == E_PERMISSION);        /* no nested run */
    CHECK(switch_to(&a, 0, NULL) == E_STATE);       /* to itself */
    CHECK(finalize(&a) == E_STATE);
    volatile double keep = 1.5 * (double)arg;
    uint64_t got = 0;
    CHECK(switch_to(&b, 101, &got) == 0 && got == 103);
    CHECK(keep == 150.0);
    CHECK(return_to_thread(104, &got) == 0 && got == 105);
    CHECK(switch_to(&plain, 106, &got) == 0 && got == 108);
    CHECK(switch_to(&plain, 109, &got) == 0 && got == 111);
    return_to_thread(112, NULL);
    CHECK(!"finalized fibers do not resume");
}
static void fiber_b(uint64_t init_arg, uint64_t arg) {
    CHECK(init_arg == 22 && arg == 101);
    uint64_t got;
    switch_to(&a, 103, &got);
}
static void fiber_plain(uint64_t init_arg, uint64_t arg) { /* no context: starts anew each time */
    int local = ++plain_starts;
    CHECK(init_arg == 33);
    CHECK(guest_cpu_context_current()->rsp == ((0x10000 - 128) & ~15));
    if (local == 1) { CHECK(arg == 106); switch_to(&a, 108, NULL); }
    else { CHECK(local == 2 && arg == 109); switch_to(&a, 111, NULL); }
    CHECK(!"a fiber without a context does not resume");
}
static void basics(void) {
    _Alignas(8) uint32_t bad_opt = 5; uint32_t fpcr_before, fpcr_after; uint64_t v;
    __asm__ volatile("mrs %0, fpcr" : "=r"(v)); fpcr_before = (uint32_t)v;
    CHECK(init(NULL, "x", 1, 0, NULL, 0, NULL, 0) == E_NULL);
    CHECK(init(&a, "x", 0, 0, NULL, 0, NULL, 0) == E_NULL);
    CHECK(init((Fiber *)((char *)&a + 1), "x", 1, 0, NULL, 0, NULL, 0) == E_ALIGN);
    CHECK(init(&a, "x", 1, 0, ctx_a + 8, 1024, NULL, 0) == E_ALIGN);
    CHECK(init(&a, "x", 1, 0, ctx_a, 256, NULL, 0) == E_RANGE);
    CHECK(init(&a, "x", 1, 0, ctx_a, 1032, NULL, 0) == E_INVALID);
    CHECK(init(&a, "x", 1, 0, NULL, 1024, NULL, 0) == E_INVALID);
    CHECK(init(&a, "x", 1, 0, ctx_a, 0, NULL, 0) == E_INVALID);
    CHECK(init(&a, "x", 1, 0, ctx_a, 1024, &bad_opt, 0) == E_INVALID);
    Fiber zero; memset(&zero, 0, sizeof(zero));
    CHECK(run(&zero, 0, NULL) == E_INVALID && run(NULL, 0, NULL) == E_NULL && finalize(&zero) == E_INVALID);
    CHECK(switch_to(&zero, 0, NULL) == E_INVALID);
    CHECK(return_to_thread(0, NULL) == E_PERMISSION);
    Fiber *me; CHECK(get_self(&me) == E_PERMISSION);
    CHECK(init(&a, "a", address(fiber_a), 11, ctx_a, sizeof(ctx_a), NULL, 0x4500000) == 0);
    CHECK(init(&b, "b", address(fiber_b), 22, ctx_b, sizeof(ctx_b), NULL, 0x4500000) == 0);
    CHECK(init(&plain, "plain", address(fiber_plain), 33, NULL, 0, NULL, 0x4500000) == 0);
    CHECK(switch_to(&a, 0, NULL) == E_PERMISSION);
    guest_cpu_context_current()->rsp = 0x10000;
    CHECK(run(&a, 100, &v) == 0 && v == 104);
    CHECK(guest_cpu_context_current() == &own);
    __asm__ volatile("mrs %0, fpcr" : "=r"(v)); fpcr_after = (uint32_t)v;
    CHECK(fpcr_after == fpcr_before);
    CHECK(run(&a, 105, &v) == 0 && v == 112);
    CHECK(plain_starts == 2);
    CHECK(finalize(&a) == 0 && finalize(&a) == E_STATE && run(&a, 0, NULL) == E_STATE);
    CHECK(finalize(&b) == 0 && finalize(&plain) == 0);
}

/* ---- many fibers over many threads: each runs, hops to others, returns to whatever thread runs it ---- */
enum { FIBERS = 400, THREADS = 8, ROUNDS = 300, CTX = 1024 };
typedef struct { Fiber fiber; _Alignas(16) unsigned char context[CTX]; uint64_t steps, migrations, last_thread, expect; _Atomic int busy; } Worker;
static Worker *workers;
static _Atomic uint64_t total_hops, total_runs;

static __attribute__((noinline)) uint64_t deep(Worker *w, int depth, uint64_t seed) { /* switches from inside nested host frames */
    volatile uint64_t pad[64];
    for (int i = 0; i < 64; ++i) pad[i] = seed + (uint64_t)i;
    double f = (double)seed * 0.5;
    if (depth) deep(w, depth - 1, seed + 1);
    else {
        Worker *other = &workers[seed % FIBERS];
        uint64_t got = 0;
        const int32_t r = switch_to(&other->fiber, (uint64_t)(uintptr_t)other ^ 0x5a5a, &got);
        if (r == 0) { CHECK(got == ((uint64_t)(uintptr_t)w ^ 0x5a5a)); atomic_fetch_add(&total_hops, 1); }
        else CHECK(r == E_STATE);
    }
    for (int i = 0; i < 64; ++i) CHECK(pad[i] == seed + (uint64_t)i);
    CHECK(f == (double)seed * 0.5);
    return pad[0];
}
static void worker_main(uint64_t init_arg, uint64_t arg) {
    Worker *w = (Worker *)(uintptr_t)init_arg;
    CHECK(arg == ((uint64_t)(uintptr_t)w ^ 0x5a5a));
    uint64_t random = init_arg * 2654435761u;
    for (;;) {
        CHECK(!atomic_exchange(&w->busy, 1));
        Fiber *me = NULL; CHECK(get_self(&me) == 0 && me == &w->fiber);
        const uint64_t now = tid();
        if (w->last_thread && w->last_thread != now) ++w->migrations;
        w->last_thread = now;
        ++w->steps;
        random = random * 6364136223846793005ull + 1442695040888963407ull;
        atomic_store(&w->busy, 0);
        uint64_t got = 0;
        if ((random >> 60) < 9) deep(w, (int)(random >> 40) % 12, random >> 8);
        else { CHECK(return_to_thread(init_arg, &got) == 0); CHECK(got == (init_arg ^ 0x5a5a)); }
    }
}
static void *thread_main(void *p) {
    uint64_t random = (uintptr_t)p * 977 + 13;
    guest_cpu_context_current()->rsp = 0x20000;
    for (int i = 0; i < ROUNDS * FIBERS / THREADS; ++i) {
        random = random * 6364136223846793005ull + 1442695040888963407ull;
        Worker *w = &workers[(random >> 33) % FIBERS];
        uint64_t got = 0;
        const int32_t r = run(&w->fiber, (uint64_t)(uintptr_t)w ^ 0x5a5a, &got);
        if (r == 0) { CHECK(got >= (uintptr_t)workers && got < (uintptr_t)(workers + FIBERS)); atomic_fetch_add(&total_runs, 1); }
        else CHECK(r == E_STATE);
        CHECK(guest_cpu_context_current() == &own);
    }
    return NULL;
}
static void stress(void) {
    workers = aligned_alloc(16, sizeof(Worker) * FIBERS);
    for (int pass = 0; pass < 3; ++pass) { /* again with the same memory: executions are reused, some without finalize */
        memset(workers, 0, sizeof(Worker) * FIBERS);
        for (int i = 0; i < FIBERS; ++i)
            CHECK(init(&workers[i].fiber, "worker", address(worker_main), (uintptr_t)&workers[i], workers[i].context, CTX, NULL, 0) == 0);
        pthread_t threads[THREADS];
        for (int i = 0; i < THREADS; ++i) pthread_create(&threads[i], NULL, thread_main, (void *)(uintptr_t)(i + pass * 100));
        for (int i = 0; i < THREADS; ++i) pthread_join(threads[i], NULL);
        uint64_t migrations = 0, started = 0;
        for (int i = 0; i < FIBERS; ++i) { migrations += workers[i].migrations; started += workers[i].steps != 0; }
        printf("pass %d: %llu runs, %llu switches fiber to fiber, %llu migrations, %llu of %d fibers ran\n", pass, (unsigned long long)atomic_load(&total_runs),
               (unsigned long long)atomic_load(&total_hops), (unsigned long long)migrations, (unsigned long long)started, FIBERS);
        CHECK(migrations > 1000);
        if (pass != 1) for (int i = 0; i < FIBERS; ++i) CHECK(finalize(&workers[i].fiber) == 0);
    }
}

/* ---- a stop: the guard page and the signature ---- */
static void over(uint64_t x, uint64_t y) { (void)x; (void)y; memset(ctx_b, 0, 16); return_to_thread(0, NULL); }
static void returns(uint64_t x, uint64_t y) { (void)x; (void)y; }
static void stops(void (*entry)(uint64_t, uint64_t)) {
    fflush(NULL);
    const pid_t pid = fork();
    if (!pid) {
        freopen("/dev/null", "w", stderr);
        init(&b, "stop", address(entry), 0, ctx_b, sizeof(ctx_b), NULL, 0);
        run(&b, 0, NULL);
        _exit(0);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 21);
}

int main(void) {
    init = (void *)runtime_fiber_resolve("_sceFiberInitializeImpl");
    finalize = (void *)runtime_fiber_resolve("sceFiberFinalize");
    run = (void *)runtime_fiber_resolve("sceFiberRun");
    switch_to = (void *)runtime_fiber_resolve("sceFiberSwitch");
    return_to_thread = (void *)runtime_fiber_resolve("sceFiberReturnToThread");
    get_self = (void *)runtime_fiber_resolve("sceFiberGetSelf");
    CHECK(init && finalize && run && switch_to && return_to_thread && get_self && table_count == 6);
    guest_cpu_context_current();
    basics();
    stops(over);
    stops(returns);
    stress();
    puts("fiber test: ok");
    return 0;
}

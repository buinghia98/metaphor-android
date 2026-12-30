// SPDX-License-Identifier: GPL-2.0-or-later
// The game's clock across a pause: a real process with a thread in each kind of timed wait is stopped and let go on as
// the app does it (bbpause.c), on the runtime's own clocks and waits (runtime_pause.h).
//   tests/mt/run_all.sh pause_clock
#define _GNU_SOURCE
#include "runtime.h"
#include "runtime_pause.h"
#include "runtime_sema_fast.h"
#include "guest_cpu.h"
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

typedef struct BbPause BbPause;
BbPause *bb_pause_new(const char *path);
void bb_pause_free(BbPause *p);
int bb_pause_saving(const BbPause *p);
int bb_pause_stop(BbPause *p, int pid);
void bb_pause_go(BbPause *p, int pid);

/* ---- what the runtime's sources need of the rest: a library's function is asked for by its name here */
uintptr_t runtime_lookup(const RuntimeExport *table, size_t count, const char *name) {
    for (size_t i = 0; i < count; ++i) if (!strcmp(name, table[i].name)) return (uintptr_t)table[i].function;
    return 0;
}
int32_t *runtime_errno(void) { static __thread int32_t e; return &e; }
void runtime_thread_testcancel(void) {}
void runtime_thread_cancel_cond(pthread_cond_t *c) { (void)c; }
int runtime_thread_current_priority(void) { return 700; }
static const volatile uint64_t *paused_ticks;
void guest_cpu_set_paused_ticks(const volatile uint64_t *ticks) { paused_ticks = ticks; }
uintptr_t runtime_kernel_resolve(const char *name);
uintptr_t runtime_event_flag_resolve(const char *name);

static uint64_t host(void) { return runtime_wait_clock(); }
static uint64_t ticks(void) {
    uint64_t v = 0;
#ifdef __aarch64__
    __asm__ volatile("isb\n mrs %0, cntvct_el0" : "=r"(v));
#endif
    return v;
}
static uint64_t hz(void) {
    uint64_t v = 0;
#ifdef __aarch64__
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(v));
#endif
    return v;
}

#define WAIT_US 1500000u
enum { SEMA, OLD_SEMA, FLAG, COND, COND_ABSOLUTE, MUTEX, SLEEP, LAST };
static const char *const names[LAST] = {"semaphore", "semaphore, the old way", "event flag", "condition variable", "condition variable, a date", "mutex", "sleep"};
static void *held_mutex, *mutex[2], *cond[3];
static int32_t (*cond_wait_for)(void **, void **, uint32_t);
static int32_t (*cond_wait_date)(void **, void **, const int64_t *);
static int32_t (*mutex_for)(void **, uint32_t);
static int32_t (*lock_)(void **), (*unlock_)(void **);
static uint32_t fast_id, old_id;
static uint64_t flag_id;
static int failed;

static void *waiter(void *which_) {
    const int which = (int)(intptr_t)which_;
    const uint64_t host0 = host(), game0 = runtime_guest_clock();
    uint32_t left = WAIT_US;
    int32_t r = -1, want = (int32_t)0x8002003c;
    switch (which) {
    case SEMA: r = fast_sema_wait(fast_id, 1, &left, 1); break;
    case OLD_SEMA: r = ((int32_t (*)(uint32_t, int32_t, uint32_t *))runtime_sema_resolve("Zxa0VhQVTsk#p#J"))(old_id, 1, &left); break;
    case FLAG: r = ((int32_t (*)(uint64_t, uint64_t, uint32_t, uint64_t *, uint32_t *))runtime_event_flag_resolve("sceKernelWaitEventFlag"))(flag_id, 1, 1, NULL, &left); break;
    case COND: lock_(&mutex[0]); r = cond_wait_for(&cond[0], &mutex[0], WAIT_US); unlock_(&mutex[0]); break;
    case COND_ABSOLUTE: {
        struct timespec t;
        clock_gettime(CLOCK_REALTIME, &t);
        const int64_t end[2] = {t.tv_sec + 1, t.tv_nsec};
        lock_(&mutex[1]); r = cond_wait_date(&cond[2], &mutex[1], end); unlock_(&mutex[1]);
        want = 60;
        break;
    }
    case MUTEX: r = mutex_for(&held_mutex, WAIT_US); break;
    case SLEEP: r = ((int32_t (*)(uint32_t))runtime_kernel_resolve("sceKernelUsleep"))(WAIT_US); want = 0; break;
    }
    const double game = (double)(runtime_guest_clock() - game0) / 1e9, real = (double)(host() - host0) / 1e9;
    const double wait = which == COND_ABSOLUTE ? 1.0 : 1.5;
    const int good = r == want && game > wait - 0.02 && game < wait + 0.3 && real > wait + 1.9;
    printf("%-28s answer %x, %.2f s for the game, %.2f s in truth%s\n", names[which], (unsigned)r, game, real, good ? "" : "  WRONG");
    if (!good) failed = 1;
    return NULL;
}

/* A wait that is answered while it lasts beyond a pause still gets its answer. */
static atomic_int woken;
static void *woken_waiter(void *unused) {
    (void)unused;
    lock_(&mutex[0]);
    if (cond_wait_for(&cond[1], &mutex[0], 3000000) == 0) atomic_store(&woken, 1);
    unlock_(&mutex[0]);
    return NULL;
}

/* Reads every clock in a row: none may jump or run back, and all must tell the same time. */
static atomic_int done;
static void *reader(void *unused) {
    (void)unused;
    uint64_t (*process_time)(void) = (uint64_t (*)(void))runtime_kernel_resolve("sceKernelGetProcessTime");
    uint64_t (*counter)(void) = (uint64_t (*)(void))runtime_kernel_resolve("sceKernelGetProcessTimeCounter");
    int32_t (*gettime)(uint32_t, int64_t *) = (int32_t (*)(uint32_t, int64_t *))runtime_kernel_resolve("sceKernelClockGettime");
    uint64_t last = process_time(), step = 0, host_last = host(), host_step = 0, last_ticks = 0, tick_step = 0;
    const uint64_t start = last;
    const uint64_t first_ticks = ticks() - *paused_ticks;
    int back = 0;
    while (!atomic_load(&done)) {
        const uint64_t now = process_time(), h = host();
        uint64_t t, p;
        do { p = *paused_ticks; t = ticks() - p; } while (*paused_ticks != p); /* as bbnative::Tsc */
        if (now < last || (last_ticks && t < last_ticks)) back = 1;
        if (now - last > step) step = now - last;
        if (last_ticks && t - last_ticks > tick_step) tick_step = t - last_ticks;
        if (h - host_last > host_step) host_step = h - host_last;
        last = now; host_last = h; last_ticks = t;
    }
    int64_t mono[2];
    assert(!gettime(4, mono));
    const uint64_t a = (uint64_t)mono[0] * 1000000000 + (uint64_t)mono[1], b = runtime_guest_clock(), c = counter();
    const double by_ticks = hz() ? (double)(ticks() - *paused_ticks - first_ticks) / (double)hz() : (double)(last - start) / 1e6;
    const double by_time = (double)(process_time() - start) / 1e6;
    const int good = !back && step < 300000 && host_step > 1450000000 && (!hz() || tick_step < hz() * 3 / 10) && b - a < 50000000 &&
                     c / 1000 - process_time() + 50000 < 100000 && by_ticks - by_time < 0.01 && by_time - by_ticks < 0.01;
    printf("clocks: longest step %.1f ms for the game, %.1f ms in truth; %.4f s by the time, %.4f s by the counter%s\n",
           (double)step / 1e3, (double)host_step / 1e6, by_time, by_ticks, good ? "" : "  WRONG");
    if (!good) failed = 1;
    return NULL;
}

static int game(void) {
    assert(runtime_pause_page != &runtime_pause_none && paused_ticks == &runtime_pause_page->ticks);
#define KERNEL(n) runtime_mutex_resolve(n)
    lock_ = (int32_t (*)(void **))KERNEL("9UK1vLZQft4#p#J");
    unlock_ = (int32_t (*)(void **))KERNEL("tn3VlD0hG60#p#J");
    mutex_for = (int32_t (*)(void **, uint32_t))KERNEL("IafI2PxcPnQ#p#J");
    cond_wait_for = (int32_t (*)(void **, void **, uint32_t))KERNEL("BmMjYxmew1w#p#J");
    cond_wait_date = (int32_t (*)(void **, void **, const int64_t *))KERNEL("27bAgiJmOh0#I#J");
    assert(lock_ && unlock_ && mutex_for && cond_wait_for && cond_wait_date);
    assert(!fast_sema_create(&fast_id, 1, 0, 1));
    assert(!((int32_t (*)(uint32_t *, const char *, uint32_t, int32_t, int32_t, const void *))runtime_sema_resolve("188x57JYp0g#p#J"))(&old_id, "s", 1, 0, 1, NULL));
    assert(!((int32_t (*)(uint64_t *, const char *, uint32_t, uint64_t, const void *))runtime_event_flag_resolve("sceKernelCreateEventFlag"))(&flag_id, "f", 0x11, 0, NULL));
    lock_(&held_mutex);
    pthread_t t[LAST], r, w;
    pthread_create(&r, NULL, reader, NULL);
    pthread_create(&w, NULL, woken_waiter, NULL);
    for (int i = 0; i < LAST; ++i) pthread_create(&t[i], NULL, waiter, (void *)(intptr_t)i);
    for (int i = 0; i < LAST; ++i) pthread_join(t[i], NULL);
    if (atomic_load(&woken)) failed = 1;
    lock_(&mutex[0]); unlock_(&mutex[0]);
    ((int32_t (*)(void **))KERNEL("kDh-NfxgMtE#p#J"))(&cond[1]);
    pthread_join(w, NULL);
    if (!atomic_load(&woken)) { puts("a signal after the pause was lost"); failed = 1; }
    atomic_store(&done, 1);
    pthread_join(r, NULL);
    runtime_pause_saving(1); /* the app sees a save that is being written */
    usleep(300000);
    runtime_pause_saving(-1);
    return failed;
}

static void cost(void) {
    enum { N = 5000000 };
    volatile uint64_t sink = 0;
    double best[2] = {1e9, 1e9};
    for (int round = 0; round < 5; ++round) {
        uint64_t a = host();
        for (int i = 0; i < N; ++i) sink = sink + runtime_wait_clock();
        const uint64_t b = host();
        for (int i = 0; i < N; ++i) sink = sink + runtime_guest_clock();
        const uint64_t c = host();
        const double plain = (double)(b - a) / N, ours = (double)(c - b) / N;
        if (plain < best[0]) best[0] = plain;
        if (ours < best[1]) best[1] = ours;
    }
    printf("a read of the clock: %.1f ns, less the pauses %.1f ns\n", best[0], best[1]);
}

int main(int argc, char **argv) {
    (void)argc;
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (getenv("BB_PAUSE_FILE")) return game();
    cost();
    const char *path = "pause.page";
    BbPause *p = bb_pause_new(path);
    assert(p);
    const pid_t pid = fork();
    if (!pid) {
        setenv("BB_PAUSE_FILE", path, 1);
        setenv("BB_FAST_SEMA", "0", 1); /* the fast ones are called by name */
        execv(argv[0], argv);
        _exit(9);
    }
    /* two pauses, one of them asked for twice */
    usleep(500000);
    assert(bb_pause_stop(p, pid) && bb_pause_stop(p, pid));
    int status;
    assert(waitpid(pid, &status, WUNTRACED) == pid && WIFSTOPPED(status));
    usleep(1500000);
    assert(waitpid(pid, &status, WNOHANG) == 0);
    bb_pause_go(p, pid);
    bb_pause_go(p, pid);
    usleep(200000);
    assert(bb_pause_stop(p, pid));
    usleep(500000);
    bb_pause_go(p, pid);
    int saw_saving = 0, ended = 0;
    for (int i = 0; i < 2000 && !ended; ++i) {
        saw_saving |= bb_pause_saving(p);
        ended = waitpid(pid, &status, WNOHANG) == pid;
        usleep(5000);
    }
    assert(ended && WIFEXITED(status) && !WEXITSTATUS(status));
    assert(saw_saving && !bb_pause_saving(p));
    bb_pause_free(p);
    puts("pause clock: all right");
    return 0;
}

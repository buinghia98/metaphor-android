/* SPDX-License-Identifier: GPL-3.0-or-later
 * See runtime_heap_check.h. The game's allocator is a two-level segregated fit one (the public "TLSF" layout), one pool for each control
 * structure, which lies at the pool's start; the first block starts 0x1980 behind it. A block `b`: [b] the block before it (only while that one
 * is free), [b+8] its size, bit 0 "free", bit 1 "the one before is free"; the memory given out starts at b+16; the next block is at
 * b+8+size; a block of size 0 ends the pool. A free block has its list links at b+16 (next) and b+24 (previous); the control structure
 * itself ends every list.
 * The two functions that every allocation and every release go through are wrapped (guest_cpu_wrap); resizing in place and aligning only
 * change sizes, which the walk reads from the blocks themselves. The game holds the heap's lock during those calls, so the walk may read
 * other blocks of that heap then, and only then. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "runtime_heap_check.h"
#include "guest_cpu.h"
#include "runtime_title.h"
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/syscall.h>
#include <sys/uio.h>
#endif

#define AT_ALLOC 0xfe84a0u   /* (control, block taken from the lists, size) -> memory */
#define AT_FREE 0xfe87b0u    /* (control, memory) */
/* FNV-1a of their code. */
#define ALLOC_HASH 0xbce14fba42b2df00ull
#define FREE_HASH 0xf2e7adb2e60aa5b0ull
#define FIRST_BLOCK 0x1980u
#define EVENTS 65536u
#define WRITES 65536u
#define POOLS 64u

int runtime_heap_check_on;

typedef struct { uint64_t memory, size; uint32_t ms, tid; uint32_t callers[5]; uint32_t kind; } Event;   /* kind: 1 allocated, 2 released */
typedef struct { uint64_t address, size, first; const char *source; uint32_t ms, tid; } Write;
typedef struct {
    _Atomic uint64_t control;
    uint64_t end, cursor;          /* cursor: the next block the walk looks at (0: the first) */
    _Atomic uint32_t inside;       /* the thread in an allocator call on this heap */
    uint32_t broken;
    uint64_t rounds;
} Pool;

static Event *events;
static Write *writes[2];              /* our own; the copies the game asked for */
static _Atomic uint64_t event_count, write_count[2], own_seen, walked;
static Pool pools[POOLS];
static _Atomic unsigned pool_count, reports;
static pthread_mutex_t pools_lock = PTHREAD_MUTEX_INITIALIZER, report_lock = PTHREAD_MUTEX_INITIALIZER;
static uintptr_t image_base;
static unsigned steps = 32;
static _Atomic uint32_t next_line_ms;
static _Thread_local uint32_t own_tid;
static _Thread_local struct { uint64_t control, memory; int kind; } current;

static uint32_t now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)((uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u);
}
static uint32_t my_tid(void) {
    if (!own_tid) {
#ifdef __linux__
        own_tid = (uint32_t)syscall(SYS_gettid);
#else
        uint64_t id = 0;
        pthread_threadid_np(NULL, &id);
        own_tid = (uint32_t)id;
#endif
    }
    return own_tid;
}
static void thread_name(uint32_t tid, char out[32]) {
    strcpy(out, "?");
#ifdef __linux__
    char path[64];
    snprintf(path, sizeof(path), "/proc/self/task/%u/comm", tid);
    FILE *f = fopen(path, "r");
    if (!f) { strcpy(out, "ended"); return; }
    if (fgets(out, 32, f)) out[strcspn(out, "\n")] = 0;
    fclose(f);
#else
    (void)tid;
#endif
}
/* A guest word that may lie anywhere: no fault. */
static int read_safe(uint64_t at, uint64_t *value) {
#ifdef __linux__
    struct iovec local = {value, 8}, remote = {(void *)(uintptr_t)at, 8};
    return process_vm_readv(getpid(), &local, 1, &remote, 1, 0) == 8;
#else
    /* The test (macOS): its heaps only. */
    for (unsigned i = 0; i < atomic_load(&pool_count); ++i) {
        const uint64_t control = atomic_load(&pools[i].control);
        if (at >= control && (!pools[i].end || at + 8 <= pools[i].end)) { memcpy(value, (void *)(uintptr_t)at, 8); return 1; }
    }
    return 0;
#endif
}
static uint64_t load(uint64_t at) { return __atomic_load_n((const uint64_t *)(uintptr_t)at, __ATOMIC_RELAXED); }

typedef struct { const char *why; uint64_t at, value, block, size, other; } Fault;   /* other: a second block that may be the broken one */
#define BROKEN(text, address, word) do { f->why = (text); f->at = (address); f->value = (word); f->block = b; f->size = h & ~3ull; f->other = peer; return 0; } while (0)
/* One block against itself and its neighbours. 1: sound; *next is the block after it, 0 at the pool's end. `end` 0: not known yet. */
static int check_block(uint64_t control, uint64_t end, uint64_t b, int safe, uint64_t *next, Fault *f) {
    uint64_t h = 0, nh = 0, v = 0, peer = 0;
#define READ(at, to) do { if (!safe) (to) = load(at); else if (!read_safe((at), &(to))) BROKEN("points outside mapped memory", (at), 0); } while (0)
    const uint64_t first = control + FIRST_BLOCK;
    if ((b & 7) || b < first || (end && b + 16 > end)) BROKEN("not a block of this heap", b, b);
    READ(b + 8, h);
    const uint64_t size = h & ~3ull;
    *next = 0;
    if (!size) {
        if (end && b + 16 != end) BROKEN("size 0 before the heap's end", b + 8, h);
        return 1;
    }
    if ((size & 7) || size < 24 || size > (1ull << 32) || (end && size > end - b - 24)) BROKEN("impossible size", b + 8, h);
    const uint64_t n = b + 8 + size;
    peer = n;
    READ(n + 8, nh);
    if (((nh >> 1) & 1) != (h & 1)) BROKEN("the next block disagrees on whether this one is free (its size field, or this one's)", n + 8, nh);
    if (h & 1) {
        READ(n, v);
        if (v != b) BROKEN("the next block does not point back at this free one", n, v);
        for (unsigned k = 0; k < 2; ++k) {
            uint64_t link = 0, back = 0;
            peer = 0;
            READ(b + 16 + 8 * k, link);
            if (link == control) continue;
            if ((link & 7) || link < first || (end && link + 32 > end)) BROKEN(k ? "previous link of a free block" : "next link of a free block", b + 16 + 8 * k, link);
            peer = link;
            READ(link + (k ? 16 : 24), back);
            if (back != b) BROKEN(k ? "previous link of a free block: that block does not link back" : "next link of a free block: that block does not link back",
                                  b + 16 + 8 * k, link);
        }
    }
    *next = n;
    return 1;
#undef READ
}
static int walk_all(uint64_t control, uint64_t *end, Fault *f, uint64_t *blocks) {
    uint64_t b = control + FIRST_BLOCK, next = 0;
    for (*blocks = 0;; ++*blocks) {
        if (!check_block(control, *end, b, 1, &next, f)) return 0;
        if (!next) { *end = b + 16; return 1; }
        b = next;
    }
}

static void print_callers(const uint32_t *callers) {
    for (unsigned i = 0; i < 5 && callers[i]; ++i) fprintf(stderr, " +%#x", callers[i]);
}
/* What is known of [from, to), a block's own words: the last calls that gave out or released it, and our own writes over it. */
static void print_history(uint64_t from, uint64_t to) {
    const uint32_t now = now_ms();
    char name[32];
    uint64_t n = atomic_load(&event_count);
    unsigned shown = 0;
    for (uint64_t i = n; i-- > (n > EVENTS ? n - EVENTS : 0) && shown < 5;) {
        const Event e = events[i % EVENTS];
        if (!e.kind || e.memory >= to || e.memory + (e.size ? e.size : 1) <= from) continue;
        thread_name(e.tid, name);
        fprintf(stderr, "  %s %#llx +%#llx, %.3f s ago, thread %s (%u), callers", e.kind == 1 ? "allocated" : "released ", (unsigned long long)e.memory,
                (unsigned long long)e.size, (now - e.ms) / 1e3, name, e.tid);
        print_callers(e.callers);
        fputc('\n', stderr);
        ++shown;
    }
    if (!shown) fprintf(stderr, "  no allocation or release of it among the last %llu\n", (unsigned long long)(n < EVENTS ? n : EVENTS));
    for (unsigned k = 0; k < 2; ++k) {
        n = atomic_load(&write_count[k]);
        shown = 0;
        for (uint64_t i = n; i-- > (n > WRITES ? n - WRITES : 0) && shown < 12;) {
            const Write w = writes[k][i % WRITES];
            if (!w.source || w.address >= to || w.address + w.size <= from) continue;
            thread_name(w.tid, name);
            fprintf(stderr, "  %s: %s, %#llx +%#llx", k ? "copy over it" : "OWN WRITE OVER IT",
                    w.source, (unsigned long long)w.address, (unsigned long long)w.size);
            if (!k) fprintf(stderr, ", first %#llx", (unsigned long long)w.first);
            fprintf(stderr, ", %.3f s ago, thread %s (%u)\n", (now - w.ms) / 1e3, name, w.tid);
            ++shown;
        }
        if (!shown) fprintf(stderr, "  no %s over it among the last %llu into the heaps\n", k ? "copy" : "own write", (unsigned long long)(n < WRITES ? n : WRITES));
    }
}
void runtime_heap_check_history(uint64_t from, uint64_t to) {
    if (runtime_heap_check_on) print_history(from, to);
}
static void report(const Pool *p, const Fault *f, const char *when, const uint32_t *callers) {
    const unsigned number = atomic_fetch_add(&reports, 1) + 1;
    if (number > 20) return;
    pthread_mutex_lock(&report_lock);
    char name[32];
    thread_name(my_tid(), name);
    fprintf(stderr, "HEAP CHECK %u: %s: [%#llx] = %#llx; block %#llx size %#llx, heap %#llx..%#llx; seen %s by thread %s (%u)", number, f->why,
            (unsigned long long)f->at, (unsigned long long)f->value, (unsigned long long)f->block, (unsigned long long)f->size, (unsigned long long)p->control,
            (unsigned long long)p->end, when, name, my_tid());
    if (callers) { fputs(", callers", stderr); print_callers(callers); }
    fputc('\n', stderr);
    const uint64_t around[2] = {f->block, f->other};
    for (unsigned k = 0; k < 2 && around[k]; ++k) {
        fprintf(stderr, "  words from %#llx:", (unsigned long long)(around[k] - 16));
        for (unsigned i = 0; i < 8; ++i) {
            uint64_t v = 0;
            if (read_safe(around[k] - 16 + i * 8, &v)) fprintf(stderr, " %016llx", (unsigned long long)v); else fputs(" -", stderr);
        }
        fputc('\n', stderr);
        print_history(around[k], around[k] + 32);
    }
    fflush(stderr);
    pthread_mutex_unlock(&report_lock);
}

static Pool *pool_at(uint64_t address) {
    for (unsigned i = 0, n = atomic_load_explicit(&pool_count, memory_order_acquire); i < n; ++i)
        if (address >= pools[i].control && address < pools[i].end) return &pools[i];
    return NULL;
}
static Pool *known_pool(uint64_t control) {
    for (unsigned i = 0, n = atomic_load_explicit(&pool_count, memory_order_acquire); i < n; ++i)
        if (pools[i].control == control) return &pools[i];
    return NULL;
}
/* A heap seen for the first time is walked once: only when all its blocks are in their lists (not at the start of an allocation). */
static Pool *pool_of(uint64_t control) {
    Pool *known = known_pool(control);
    if (known) return known;
    pthread_mutex_lock(&pools_lock);
    const unsigned n = atomic_load(&pool_count);
    Pool *p = NULL;
    if (n < POOLS) {
        p = &pools[n];
        memset(p, 0, sizeof(*p));
        atomic_store(&p->control, control);
        atomic_store_explicit(&pool_count, n + 1, memory_order_release);   /* before the walk: read_safe of the test asks for it */
        Fault f;
        uint64_t blocks, end = 0;
        if (walk_all(control, &end, &f, &blocks)) {
            p->end = end;
            fprintf(stderr, "Heap check: heap %#llx..%#llx, %llu blocks when first seen\n", (unsigned long long)control, (unsigned long long)end, (unsigned long long)blocks);
        } else {
            p->broken = 1;
            fprintf(stderr, "Heap check: heap %#llx cannot be read (%s at %#llx): not watched\n", (unsigned long long)control, f.why, (unsigned long long)f.at);
        }
    }
    pthread_mutex_unlock(&pools_lock);
    return p;
}

static void callers_of(const uint64_t *gpr, uint32_t out[5]) {
    const uint64_t sp = gpr[GUEST_RSP];
    uint64_t bp = gpr[GUEST_RBP];
    memset(out, 0, 5 * sizeof(*out));
    if (!sp) return;
    out[0] = (uint32_t)(load(sp) - image_base);
    for (unsigned i = 1; i < 5 && bp > sp && bp - sp < (1u << 16) && !(bp & 7); ++i) {   /* the frame chain, within this stack */
        out[i] = (uint32_t)(load(bp + 8) - image_base);
        const uint64_t up = load(bp);
        if (up <= bp) break;
        bp = up;
    }
}
static void note_event(uint32_t kind, uint64_t memory, uint64_t size, const uint32_t callers[5]) {
    Event *e = &events[atomic_fetch_add_explicit(&event_count, 1, memory_order_relaxed) % EVENTS];
    e->kind = 0;
    e->memory = memory; e->size = size; e->ms = now_ms(); e->tid = my_tid();
    memcpy(e->callers, callers, sizeof(e->callers));
    e->kind = kind;
}
static void enter(Pool *p) {
    uint32_t before = atomic_exchange(&p->inside, my_tid());
    static _Atomic unsigned told;
    if (before && atomic_fetch_add(&told, 1) < 8) {
        char a[32], b[32];
        thread_name(before, a); thread_name(my_tid(), b);
        fprintf(stderr, "HEAP CHECK: two threads in heap %#llx at once: %s (%u) and %s (%u): its lock does not exclude\n", (unsigned long long)p->control, a, before, b, my_tid());
    }
}
/* The whole heap, its end found anew: the game may have made it anew at the same place with another size. */
static int whole_heap_sound(Pool *p, Fault *f) {
    uint64_t end = 0, blocks;
    p->cursor = 0;
    if (!walk_all(p->control, &end, f, &blocks)) return 0;
    if (end != p->end) fprintf(stderr, "Heap check: heap %#llx was made anew, it ends at %#llx now\n", (unsigned long long)p->control, (unsigned long long)end);
    p->end = end;
    return 1;
}
/* What a release needs sound: the block, a free one before it, a free one after it. */
static int check_release(const Pool *p, uint64_t b, Fault *f, uint64_t *size) {
    uint64_t next = 0, after = 0;
    if (!check_block(p->control, p->end, b, 0, &next, f)) return 0;
    const uint64_t h = load(b + 8);
    *size = h & ~3ull;
    if (!next || (h & 1)) { *f = (Fault){next ? "released although it is free already" : "the heap's end is released", b + 8, h, b, *size, next}; return 0; }
    if (h & 2) {
        const uint64_t before = load(b);
        if (!check_block(p->control, p->end, before, 0, &after, f)) return 0;
        if (after != b) { *f = (Fault){"the pointer to the free block before it", b, before, b, *size, before}; return 0; }
    }
    return !(load(next + 8) & 1) || check_block(p->control, p->end, next, 0, &after, f);
}
/* The slow walk: a few blocks of this heap at each call. */
static void walk_some(Pool *p, const char *when, const uint32_t *callers) {
    uint64_t b = p->cursor ? p->cursor : p->control + FIRST_BLOCK, next = 0;
    Fault f;
    for (unsigned i = 0; i < steps; ++i) {
        if (!check_block(p->control, p->end, b, 0, &next, &f)) {
            /* A resize in place may have swallowed the block the walk stood at: the whole heap decides. */
            if (!whole_heap_sound(p, &f)) { report(p, &f, when, callers); p->broken = 1; }
            return;
        }
        if (!next) { ++p->rounds; b = p->control + FIRST_BLOCK; break; }
        b = next;
    }
    p->cursor = b;
    atomic_fetch_add_explicit(&walked, steps, memory_order_relaxed);
}
static void minute_line(void) {
    const uint32_t now = now_ms();
    uint32_t due = atomic_load_explicit(&next_line_ms, memory_order_relaxed);
    if ((int32_t)(now - due) < 0 || !atomic_compare_exchange_strong(&next_line_ms, &due, now + 60000)) return;
    uint64_t rounds = 0;
    for (unsigned i = 0; i < atomic_load(&pool_count); ++i) rounds += pools[i].rounds;
    fprintf(stderr, "Heap check: %u heaps, %llu allocations and releases, %llu blocks walked (%llu whole rounds), %llu own writes into the heaps of %llu seen, %u reports\n",
            atomic_load(&pool_count), (unsigned long long)atomic_load(&event_count), (unsigned long long)atomic_load(&walked), (unsigned long long)rounds,
            (unsigned long long)atomic_load(&write_count[0]), (unsigned long long)atomic_load(&own_seen), atomic_load(&reports));
}

void runtime_heap_check_allocated(uint64_t *gpr, int returned, uint64_t keep[4]) {
    if (!returned) {
        keep[0] = gpr[GUEST_RDI]; keep[1] = gpr[GUEST_RSI]; keep[2] = gpr[GUEST_RSP];
        uint32_t c[5];
        callers_of(gpr, c);
        keep[3] = c[0];
        if (keep[1]) { Pool *p = known_pool(keep[0]); if (p) enter(p); current.control = keep[0]; current.memory = keep[1] + 16; current.kind = 1; }
        return;
    }
    if (!keep[1]) return;   /* no memory left: the function answered null */
    Pool *p = pool_of(keep[0]);
    uint32_t callers[5];
    callers_of(gpr, callers);   /* the stack is the caller's again: [rsp] is not the return address any more */
    callers[0] = (uint32_t)keep[3];
    if (p) {
        const uint64_t memory = gpr[GUEST_RAX];
        note_event(1, memory, p->broken ? 0 : load(memory - 8) & ~3ull, callers);
        if (!p->broken) walk_some(p, "after an allocation", callers);
        atomic_store(&p->inside, 0);
    }
    current.kind = 0;
    minute_line();
}

void runtime_heap_check_freed(uint64_t *gpr, int returned, uint64_t keep[4]) {
    if (!returned) {
        keep[0] = gpr[GUEST_RDI]; keep[1] = gpr[GUEST_RSI];
        if (!keep[1]) return;
        uint32_t callers[5];
        callers_of(gpr, callers);
        current.control = keep[0]; current.memory = keep[1]; current.kind = 2;
        Pool *p = pool_of(keep[0]);
        if (!p) return;
        enter(p);
        uint64_t size = 0;
        if (!p->broken) {
            Fault f, whole;
            if (!check_release(p, keep[1] - 16, &f, &size) && (!whole_heap_sound(p, &whole) || !check_release(p, keep[1] - 16, &f, &size))) {
                report(p, &f, "at a release", callers);
                p->broken = 1;
            }
        }
        note_event(2, keep[1], size, callers);
        return;
    }
    if (!keep[1]) return;
    Pool *p = pool_of(keep[0]);
    if (p) {
        if (!p->broken) {
            /* The block may be part of a larger one now, from the free block before it on: the walk must not stand inside that. Its own
             * words are as they were at the release (the function changes the flags of its size only). */
            const uint64_t b = keep[1] - 16, h = load(b + 8);
            if (p->cursor > b - 1 && p->cursor <= b + 8 + (h & ~3ull)) p->cursor = h & 2 ? load(b) : b;
            walk_some(p, "after a release", NULL);
        }
        atomic_store(&p->inside, 0);
    }
    current.kind = 0;
    minute_line();
}

static void note_write(unsigned kind, uint64_t address, uint64_t size, const void *data, const char *source) {
    Write *w = &writes[kind][atomic_fetch_add_explicit(&write_count[kind], 1, memory_order_relaxed) % WRITES];
    w->source = NULL;
    w->address = address; w->size = size; w->first = 0; w->ms = now_ms(); w->tid = my_tid();
    if (data) memcpy(&w->first, data, size < 8 ? (size_t)size : 8);
    w->source = source;
}
void runtime_own_write(uintptr_t address, uint64_t size, const void *data, const char *source) {
    if (!runtime_heap_check_on || !size) return;
    atomic_fetch_add_explicit(&own_seen, 1, memory_order_relaxed);
    if (pool_at(address) || pool_at(address + size - 1)) note_write(0, address, size, data, source);
}
void runtime_own_copy(uintptr_t address, uint64_t size) {
    if (runtime_heap_check_on && size && (pool_at(address) || pool_at(address + size - 1))) note_write(1, address, size, NULL, "the game's memcpy, memset, memmove or unpacking");
}

unsigned runtime_heap_check_reports(void) { return atomic_load(&reports); }

void runtime_heap_check_fault(uintptr_t fault) {
    if (!runtime_heap_check_on) return;
    fprintf(stderr, "Heap check: at the fault: %llu allocations and releases, %llu own writes into the heaps, %u reports before\n",
            (unsigned long long)atomic_load(&event_count), (unsigned long long)atomic_load(&write_count[0]), atomic_load(&reports));
    if (current.kind) {
        fprintf(stderr, "Heap check: this thread was %s %#llx in heap %#llx\n", current.kind == 1 ? "allocating" : "releasing", (unsigned long long)current.memory,
                (unsigned long long)current.control);
        print_history(current.memory - 16, current.memory + 16);
    }
    /* The faulting address itself, and what it would be with sound upper bytes (addresses have 40 bits). */
    const uint64_t low = fault & 0xffffffffffull;
    if (pool_at(low)) {
        fprintf(stderr, "Heap check: around %#llx%s\n", (unsigned long long)low, low == fault ? "" : " (the address without its upper 24 bits)");
        print_history(low & ~63ull, (low & ~63ull) + 128);
    }
    for (unsigned i = 0; i < atomic_load(&pool_count); ++i) {
        Pool *p = &pools[i];
        Fault f;
        uint64_t end = p->end, blocks = 0;
        if (!end) continue;
        const int ok = walk_all(p->control, &end, &f, &blocks);
        fprintf(stderr, "Heap check: heap %#llx: %llu blocks %s\n", (unsigned long long)p->control, (unsigned long long)blocks,
                ok ? "are sound" : "are sound, then:");
        if (!ok) report(p, &f, "at the fault (other threads were running: a block they were changing can look broken)", NULL);
    }
    fflush(stderr);
}

static uint64_t hash(const unsigned char *p, size_t n) {
    uint64_t h = 1469598103934665603ull;
    while (n--) { h ^= *p++; h *= 1099511628211ull; }
    return h;
}
static int begin(void) {
    const char *n = getenv("BB_HEAP_CHECK_STEPS");
    if (n && *n) steps = (unsigned)strtoul(n, NULL, 10);
    events = calloc(EVENTS, sizeof(*events));
    for (unsigned k = 0; k < 2; ++k) writes[k] = calloc(WRITES, sizeof(*writes[k]));
    if (!events || !writes[0] || !writes[1]) return 0;
    atomic_store(&next_line_ms, now_ms() + 60000);
    return 1;
}
int runtime_heap_check_test_start(void) { return runtime_heap_check_on = begin(); }
void runtime_heap_check_start(uintptr_t image) {
    const char *on = getenv("BB_HEAP_CHECK");
    if (!on || strcmp(on, "0") == 0 || !*on) return;
    if (strcmp(on, "1") != 0) { fprintf(stderr, "Heap check: BB_HEAP_CHECK=%s is not known (1: on)\n", on); return; }
    if (strcmp(runtime_title()->key, "metaphor") != 0) { fprintf(stderr, "Heap check: only for Metaphor\n"); return; }
    /* The two functions as in version 1.09, told by a hash: another version has other addresses. */
    if (hash((const unsigned char *)image + AT_ALLOC, 0x12b) != ALLOC_HASH || hash((const unsigned char *)image + AT_FREE, 0x267) != FREE_HASH) {
        fprintf(stderr, "Heap check: off: the game's allocator is not where version 1.09 has it\n");
        return;
    }
    if (!begin()) return;
    image_base = image;
    if (!guest_cpu_wrap(image + AT_ALLOC, runtime_heap_check_allocated) || !guest_cpu_wrap(image + AT_FREE, runtime_heap_check_freed)) {
        fprintf(stderr, "Heap check: off: this library's functions cannot be wrapped\n");
        return;
    }
    runtime_heap_check_on = 1;
    fprintf(stderr, "Heap check: on: the last %u allocations and releases and %u own writes are kept, %u blocks walked at each call (BB_HEAP_CHECK_STEPS)\n", EVENTS, WRITES, steps);
}

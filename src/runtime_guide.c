/* SPDX-License-Identifier: GPL-3.0-or-later
 * What the guide on the second screen needs from the running game (docs/mt/guide-live.md): which part of it runs, the
 * date, the time of day, whether a fight begins and the enemies of a battle. A thread of its own glances ten times a second,
 * looks closely twice a second (in a fight ten times) and writes the file named by BB_GUIDE_STATE_FILE when something changed:
 * aside, then renamed. Without that variable nothing here runs.
 * It only reads the game's memory, through calls that answer "not there" instead of faulting, and never writes to it.
 *
 * The places are those of Metaphor: ReFantazio 1.09, found by reading the program: the natives its scripts call by name
 * lead to each. They are checked by a sum over the code that uses them; with any other program this stays off.
 *   BB_GUIDE_STATE_LOG=1      every place and value, when one changes
 *   BB_GUIDE_SCAN=<file>      when that file appears: search the memory for the enemies or the date it names */
#define _GNU_SOURCE
#include "runtime.h"
#include "runtime_pause.h"
#include "runtime_title.h"
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <pthread.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <time.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach/mach.h>
#include <mach/mach_vm.h>
#endif

/* ---- The program: offsets from where it is loaded */
enum {
    TOTAL_DAY = 0x2a1aac0,     /* i32, days since the first of the sixth month (script native GetMonth and GetDay) */
    TIME_OF_DAY = 0x2a1aac8,   /* i32, 0 to 6: dawn, morning, forenoon, noon, evening, night, midnight (GetCalendarTime) */
    SEQUENCE_TASK = 0x2c28108, /* pointer to the task that runs the game's parts; its work + 4: the part (SeqExistCalendar) */
    TASKS = 0x2db78b0,         /* the lists of tasks: heads at + 0x5530 (next at 0x78) and + 0x5520 (next at 0x68) */
    FIELD_BATTLE = 0x2c23ee0,  /* pointer to what the field keeps for a battle begun in it (fldEvacuation); + 0x20: {the battle's task, ..} */
    PACKAGE_VT = 0x2416cd0,    /* a battle's own object (btl::Package): what it begins with */
    IMAGE_LEAST = 0x2df03e0,
};
/* A task: + 0 its state (1 waits to begin, 2 runs, 3 is over: set at once when it ends or is ended), + 0x10 its name, one of the program's
 * own strings: {kind, pointer to the letters, u32 how many, u32 their sum} (compared at +0xffbec0), + 0xb0 a number no other task had. */
enum { TASK_NAME = 0x10, NAME_LETTERS = 0x8, NAME_LENGTH = 0x10, NAME_MOST = 0x40, TASK_WORK = 0x48, TASK_SIZE = 0x80, TASK_SERIAL = 0xb0 };
/* btl::Package: three lists of nodes, + 0x110 the enemies' or the party's side, + 0x130 the other, + 0x150 everyone
 * (+0x28dac0 and +0x28e270 add to a side and to everyone). + 0x150: who takes part, a list of nodes {next, previous, smart pointer}; the action object lies at
 * node + 0x28, its unit at action + 0x30, the unit's numbers at unit + 8 (script natives BTL_GET_ID_HP, BTL_CHECK_ID_DEAD). */
enum { PACKAGE_ACTIONS = 0x150, PACKAGE_SIDE_A = 0x110, PACKAGE_SIDE_B = 0x130, NODE_ACTION = 0x28, ACTION_FLAGS = 0x8, ACTION_GONE = 4, ACTION_UNIT = 0x30, UNIT_DATA = 0x8 };
/* A unit's numbers. */
enum {
    DATA_KIND = 0x4,  /* u16: 1 the party, 2 an enemy, 3 an ally */
    DATA_ID = 0x8, DATA_HP = 0xc, DATA_BASE_HP = 0x14, DATA_STATE = 0x1c, STATE_DEAD = 0x80000, DATA_LEVEL = 0x20,
    DATA_HP_ADDED = 0x1648, /* i16 */
    DATA_SKILLS = 0x1650,   /* u32[8], an enemy's */
    DATA_HEAD = 0x24,
};
enum { SKILL_HP_30 = 0x448, SKILL_HP_15 = 0x4d4 }; /* two passive skills that raise the most HP by so many percent */

typedef struct { uint32_t at, size; uint64_t sum; } Sign;
static const Sign signs_109[] = {
    {0x433430, 0x7, 0x65befbb675abc852ull},    /* the total day */
    {0x433460, 0x7, 0xcf182fb54f998dbaull},    /* the time of day */
    {0x7a7cc0, 0xf, 0x20bd6778d371a69bull},    /* the running part */
    {0xff0170, 0x79, 0xcc1136b5cf4eba3eull},   /* a task by its name */
    {0x281510, 0x1a5, 0x828a7e4edd37b50bull},  /* a battle's object is made */
    {0x3e4b90, 0x3ce, 0x47a7843c01bf4d3aull},  /* an enemy's HP for a script */
    {0x47d790, 0x18b, 0x7e8182e3e0ec3c4dull},  /* the most HP */
    {0x422460, 0x2f, 0x736d4239bda2443eull},   /* dead */
    {0x11dbb0, 0x2a, 0x5eaeaa51b16d7637ull},   /* gone */
    {0x47d620, 0x5, 0xdff8e6333229d7ddull},    /* the level */
    {0x625600, 0x24, 0x6858e42a6a714c27ull},   /* the field keeps a battle's task */
    {0x28dac0, 0x50, 0xf4a642fe2be16e62ull},   /* one more takes part */
    {0xff00e0, 0x88, 0x24ff851ce1bcfa97ull},   /* a task's state and number */
    {0, 0, 0},
};

enum { MOST_ENEMIES = 16, MOST_NODES = 64, MOST_TASKS = 4096 };
typedef struct { uint32_t id; int level, hp, most, alive; uintptr_t data; } Enemy;
typedef struct {
    int part;           /* the part of the game, -1: none runs, -2: not known yet */
    const char *mode;
    int dated;          /* total and time are the game's, not what is left from before */
    int32_t total, time;
    int enemies;        /* -1: no battle, or it could not be read */
    Enemy enemy[MOST_ENEMIES];
    uintptr_t part_at, task, package;
    int battle;         /* a battle's object is there and holds an enemy */
    const char *way;    /* how its task was found: "name" or "field" */
    int by_name, by_field; /* whether each of the two ways leads to a battle's object */
    uintptr_t named, kept; /* the battle's task by its name, by what the field keeps */
    int fight;          /* 0 none, 1 it begins, 2 enemies are there */
    char why[640];      /* what was not as expected */
} State;
/* The fight, from its first sign to its end. */
enum { FIGHT_LOAD_MOST = 30000, FIGHT_GAP_MOST = 1000 }; /* milliseconds */
typedef struct {
    int is, signs;
    int seen;           /* its enemies were there */
    uintptr_t task, package;
    uint64_t serial, over; /* its task's number; the number of one left behind at the title: that is no fight */
    int64_t begun, met, changed; /* when it began, when enemies were last there, when `is` last changed */
    int part_used;      /* this stay in the battle's part has had its fight, or waited too long for it */
    int64_t part_since;
} Fight;
typedef struct {
    uintptr_t image;
    const char *file;
    int log, wrote;
    unsigned long seq;
    int playing;        /* a game was begun or loaded since the title */
    const char *mode;
    char body[2048], logged[4096], tasks[16384];
    int lists;          /* how often the lists of tasks were logged */
    int64_t now;        /* milliseconds */
    Fight fight;
    struct { unsigned long n; double us, most; } glances, looks; /* what they cost */
} Guide;

/* ---- Reading */
static int read_memory(uintptr_t at, void *to, size_t size) {
    if (at < 0x10000 || at > 0x7fffffffffffull - size) return 0;
#ifdef __APPLE__
    mach_vm_size_t got = 0;
    return mach_vm_read_overwrite(mach_task_self(), at, size, (mach_vm_address_t)(uintptr_t)to, &got) == KERN_SUCCESS && got == size;
#else
    struct iovec local = {to, size}, remote = {(void *)at, size};
    ssize_t got = process_vm_readv(getpid(), &local, 1, &remote, 1, 0);
    if (got >= 0 || errno == EFAULT) return got == (ssize_t)size;
    /* The call is not allowed here: a pipe says EFAULT as well for what is not mapped. */
    static __thread int ends[2] = {-1, -1};
    if (ends[0] < 0 && pipe2(ends, O_CLOEXEC | O_NONBLOCK)) return 0;
    for (size_t done = 0; done < size;) {
        const size_t part = size - done < 4096 ? size - done : 4096;
        const ssize_t in = write(ends[1], (const char *)at + done, part);
        if (in <= 0 || read(ends[0], (char *)to + done, (size_t)in) != in) return 0;
        done += (size_t)in;
    }
    return 1;
#endif
}
static int read_u32(uintptr_t at, uint32_t *to) { return read_memory(at, to, 4); }
static int read_pointer(uintptr_t at, uintptr_t *to) {
    return read_memory(at, to, 8) && !(*to & 7);
}
static uint16_t u16_of(const unsigned char *d, size_t at) { uint16_t v; memcpy(&v, d + at, 2); return v; }
static uint32_t u32_of(const unsigned char *d, size_t at) { uint32_t v; memcpy(&v, d + at, 4); return v; }
static uint64_t u64_of(const unsigned char *d, size_t at) { uint64_t v; memcpy(&v, d + at, 8); return v; }

static uint64_t sum_of(const unsigned char *d, size_t size) { /* FNV-1a */
    uint64_t v = 0xcbf29ce484222325ull;
    while (size--) v = (v ^ *d++) * 0x100000001b3ull;
    return v;
}
static int known_program(uintptr_t image, const Sign *s) {
    unsigned char code[0x400];
    for (; s->size; ++s)
        if (s->size > sizeof(code) || !read_memory(image + s->at, code, s->size) || sum_of(code, s->size) != s->sum) {
            printf("Guide state: the code at +0x%x is not that of version 1.09\n", s->at);
            return 0;
        }
    return 1;
}

/* ---- The date, as GetMonth and GetDay work it out: twelve months of 30 days, the last one has 35 */
static void date_of(int32_t total, int *month, int *day, int *weekday) {
    const int of_year = (int)((((int64_t)total + 150) % 365 + 365) % 365);
    *month = of_year / 30 + 1 > 12 ? 12 : of_year / 30 + 1;
    *day = of_year - 30 * (*month - 1) + 1;
    *weekday = (total % 5 + 5) % 5; /* weeks have five days */
}
static int32_t total_of(int month, int day) { /* in the first year */
    const int of_year = 30 * (month - 1) + day - 1;
    return of_year >= 150 ? of_year - 150 : of_year + 215;
}

static void add(char *to, size_t size, const char *format, ...) {
    const size_t used = strlen(to);
    va_list args;
    va_start(args, format);
    if (used < size) vsnprintf(to + used, size - used, format, args);
    va_end(args);
}

/* The name of a task whose first bytes are t. 0: it has none, or it cannot be read; longer ones are cut. */
static int name_of(const unsigned char *t, char called[NAME_MOST + 1]) {
    const uintptr_t letters = (uintptr_t)u64_of(t, TASK_NAME + NAME_LETTERS);
    uint32_t length = u32_of(t, TASK_NAME + NAME_LENGTH);
    *called = 0;
    if (!letters || !length || length > 0xffff) return 0;
    if (length > NAME_MOST) length = NAME_MOST;
    if (!read_memory(letters, called, length)) { *called = 0; return 0; }
    called[length] = 0;
    return 1;
}

/* ---- The battle */
/* The program's lists of tasks: running, waiting to begin, ending. */
static const struct { uint32_t head, next; } task_lists[] = {{0x5530, 0x78}, {0x5520, 0x68}, {0x5550, 0x68}};
/* The task of that name (the lists the program itself looks through: the first two); with `all`, every name and work instead. */
static uintptr_t task_named(uintptr_t image, const char *name, char *all, size_t size) {
    for (int l = 0; l < (all ? 3 : 2); ++l) {
        uintptr_t task = 0;
        const int there = read_pointer(image + TASKS + task_lists[l].head, &task);
        if (all) add(all, size, "%slist +0x%x%s", l ? "\n" : "", TASKS + task_lists[l].head, there ? "" : " cannot be read");
        if (!there) continue;
        unsigned char t[TASK_SIZE];
        for (int i = 0; task; ++i) {
            if (i == MOST_TASKS || (task & 7) || !read_memory(task, t, sizeof(t))) {
                if (all) add(all, size, " | breaks off at 0x%zx after %d", (size_t)task, i);
                break;
            }
            char called[NAME_MOST + 1];
            const int known = name_of(t, called);
            if (all) {
                for (char *c = called; *c; ++c) if (*c < 32 || *c > 126) *c = '?';
                add(all, size, " | %s 0x%zx", called, (size_t)u64_of(t, TASK_WORK));
            } else if (known && !strcmp(called, name)) return task;
            task = (uintptr_t)u64_of(t, task_lists[l].next);
        }
    }
    return 0;
}
static int is_battle(uintptr_t task) {
    unsigned char t[TASK_SIZE];
    char called[NAME_MOST + 1];
    return read_memory(task, t, sizeof(t)) && name_of(t, called) && !strcmp(called, "battle");
}
/* The task of a battle begun in the field, by what the field keeps of it. That stays after the battle: the task's state (1 waits, 2 runs,
 * 3 is over) and its name are checked. */
static uintptr_t task_of_field(uintptr_t image) {
    uintptr_t keeps, held, task;
    uint32_t state;
    if (!read_pointer(image + FIELD_BATTLE, &keeps) || !keeps || !read_pointer(keeps + 0x20, &held) || !held || !read_pointer(held, &task) || !task ||
        !read_u32(task, &state) || state < 1 || state > 2 || !is_battle(task)) return 0;
    return task;
}
static uintptr_t package_of(uintptr_t image, uintptr_t task, const char *way, State *s) {
    uintptr_t package = 0, begins = 0;
    if (!task) { add(s->why, sizeof(s->why), "; %s: no battle task", way); return 0; }
    if (!read_pointer(task + TASK_WORK, &package) || !package) { add(s->why, sizeof(s->why), "; %s: task 0x%zx has no object", way, (size_t)task); return 0; }
    if (!read_memory(package, &begins, 8)) { add(s->why, sizeof(s->why), "; %s: object 0x%zx cannot be read", way, (size_t)package); return 0; }
    if (begins != image + PACKAGE_VT) {
        add(s->why, sizeof(s->why), "; %s: object 0x%zx begins with 0x%zx (+0x%zx), not +0x%x", way, (size_t)package, (size_t)begins, (size_t)(begins - image), PACKAGE_VT);
        return 0;
    }
    return package;
}
/* The most HP an enemy can have, as the program works it out from the base. */
static int most_hp(uintptr_t data, int32_t base) {
    uint32_t skills[8];
    int16_t added;
    if (!read_memory(data + DATA_SKILLS, skills, sizeof(skills)) || !read_memory(data + DATA_HP_ADDED, &added, 2)) return -1;
    int64_t most = (int64_t)base + added;
    for (int i = 0; i < 8; ++i) if (skills[i] == SKILL_HP_30) { most += (int64_t)base * 30 / 100; break; }
    for (int i = 0; i < 8; ++i) if (skills[i] == SKILL_HP_15) { most += (int64_t)base * 15 / 100; break; }
    return most < 0 || most > INT32_MAX ? -1 : (int)most;
}
/* The enemies of one of the object's lists. Who cannot be read is left out and said in `why`; returns how many those were, -1: the list breaks off. */
static int read_list(State *s, uint32_t list) {
    uintptr_t node;
    int bad = 0;
    s->enemies = 0;
    if (!read_pointer(s->package + list, &node)) { add(s->why, sizeof(s->why), "; list +0x%x cannot be read", list); return -1; }
    if (!node) add(s->why, sizeof(s->why), "; list +0x%x is empty", list);
    for (int i = 0; node; ++i) {
        uintptr_t action = 0, unit = 0, data = 0;
        uint32_t flags = 0;
        unsigned char d[DATA_HEAD];
        if (i == MOST_NODES) { add(s->why, sizeof(s->why), "; list +0x%x has no end", list); return -1; }
        if (!read_pointer(node + NODE_ACTION, &action) || !read_u32(action + ACTION_FLAGS, &flags) || !read_pointer(action + ACTION_UNIT, &unit) ||
            !read_pointer(unit + UNIT_DATA, &data) || !read_memory(data, d, sizeof(d))) {
            if (++bad <= 3) add(s->why, sizeof(s->why), "; list +0x%x, %d: node 0x%zx action 0x%zx unit 0x%zx numbers 0x%zx: not there", list, i, (size_t)node, (size_t)action,
                (size_t)unit, (size_t)data);
        } else if (u16_of(d, DATA_KIND) == 2) {
            const Enemy e = {.data = data, .id = u32_of(d, DATA_ID), .hp = (int32_t)u32_of(d, DATA_HP), .level = u16_of(d, DATA_LEVEL),
                             .most = most_hp(data, (int32_t)u32_of(d, DATA_BASE_HP)),
                             .alive = (int32_t)u32_of(d, DATA_HP) > 0 && !(u32_of(d, DATA_STATE) & STATE_DEAD) && !(flags & ACTION_GONE)};
            if (!e.id || e.id > 4095 || e.level > 999 || e.most < 0 || e.hp < 0) {
                if (++bad <= 3) add(s->why, sizeof(s->why), "; list +0x%x, %d: numbers 0x%zx are no enemy's: id %u level %d HP %d/%d", list, i, (size_t)data, e.id, e.level, e.hp, e.most);
            } else if (s->enemies < MOST_ENEMIES) s->enemy[s->enemies++] = e;
        } else if (u16_of(d, DATA_KIND) < 1 || u16_of(d, DATA_KIND) > 3)
            add(s->why, sizeof(s->why), "; list +0x%x, %d: numbers 0x%zx of kind %u, id %u", list, i, (size_t)data, u16_of(d, DATA_KIND), u32_of(d, DATA_ID));
        if (!read_pointer(node, &node)) { add(s->why, sizeof(s->why), "; list +0x%x breaks off after %d", list, i + 1); return -1; }
    }
    return bad;
}
/* Fills the enemies; 0 when something was not as it must be (it may have changed while it was read: then it is read again). */
static int read_enemies(uintptr_t image, State *s) {
    s->enemies = -1;
    *s->why = 0;
    const uintptr_t named = task_named(image, "battle", NULL, 0), kept = task_of_field(image);
    const uintptr_t a = package_of(image, named, "by name", s), b = kept && kept == named ? a : package_of(image, kept, "by field", s);
    s->named = named;
    s->kept = kept;
    s->by_name = a != 0;
    s->by_field = b != 0;
    s->way = a ? "name" : b ? "field" : NULL;
    s->task = a || !b ? named : kept;
    if (!(s->package = a ? a : b)) return 0;
    static const uint32_t lists[] = {PACKAGE_ACTIONS, PACKAGE_SIDE_A, PACKAGE_SIDE_B};
    int bad = 0;
    for (int l = 0; l < 3; ++l) { /* everyone; the sides only when that gives no enemy */
        const int r = read_list(s, lists[l]);
        bad |= r;
        if (s->enemies > 0 && r >= 0) { s->battle = 1; return !bad; }
    }
    if (bad) s->enemies = -1;
    return !bad;
}

/* ---- Whether there is a fight: 1 from its first sign until an enemy can be read, 2 while enemies are there.
 * The signs: the battle's part of the game (5) runs; the task "battle" waits or runs; the field keeps such a task (state 1 or 2);
 * the battle's object is there; an enemy is. The task ends with the fight, however that ends (won, lost, fled); a retry makes a new
 * object in the same task. No sign counts for ever: */
enum { SIGN_PART = 1, SIGN_WAITS = 2, SIGN_RUNS = 4, SIGN_FIELD = 8, SIGN_OBJECT = 16, SIGN_ENEMIES = 32 };
static const char *const sign_names[] = {"part 5", "task waits", "task runs", "field's battle", "battle's object", "enemies"};
static int task_lives(uintptr_t task, uint32_t *state, uint64_t *serial) {
    return task && read_u32(task, state) && *state >= 1 && *state <= 2 && read_memory(task + TASK_SERIAL, serial, 8);
}
static int fight_of(Guide *g, const State *s) {
    Fight *f = &g->fight;
    uint32_t state = 0;
    uint64_t serial = 0;
    uintptr_t task = s->named;
    f->signs = 0;
    if (s->part == 1) { /* the title: a battle's task that is still there was left behind */
        if (task_lives(task_named(g->image, "battle", NULL, 0), &state, &serial) || task_lives(task_of_field(g->image), &state, &serial)) f->over = serial;
        f->part_used = 0;
        f->serial = 0;
        return 0;
    }
    int live = task_lives(task, &state, &serial) || task_lives(task = s->kept, &state, &serial);
    /* The lists may have changed under our reading: the fight's own task is asked itself. */
    if (!live && f->serial) live = task_lives(task = f->task, &state, &serial) && serial == f->serial;
    if (live && serial == f->over) live = 0;
    if (s->part == 5) f->signs |= SIGN_PART;
    else if (s->part != -1) f->part_used = 0;
    if (live) {
        f->signs |= (state == 1 ? SIGN_WAITS : SIGN_RUNS) | (s->kept ? SIGN_FIELD : 0) | (s->package ? SIGN_OBJECT : 0) | (s->battle ? SIGN_ENEMIES : 0);
        if (serial != f->serial || (s->package && f->package && s->package != f->package)) {
            f->serial = serial;
            f->package = 0;
            f->seen = 0;
            f->begun = g->now;
        }
        f->task = task;
        if (s->package) f->package = s->package;
        if (s->part == 5) f->part_used = 1;
        f->part_since = 0;
        if (s->battle) {
            f->seen = 1;
            f->met = g->now;
            return 2;
        }
        /* No enemy: before the first it begins; afterwards the fight is over (its results are shown), unless they are back at once. */
        return f->seen ? (g->now - f->met < FIGHT_GAP_MOST ? 2 : 0) : g->now - f->begun < FIGHT_LOAD_MOST;
    }
    f->serial = 0;
    /* The part alone: before its task is made, not after the fight. */
    if (s->part != 5 || f->part_used) { f->part_since = 0; return 0; }
    if (!f->part_since) f->part_since = g->now ? g->now : 1;
    if (g->now - f->part_since < FIGHT_LOAD_MOST) return 1;
    f->part_used = 1;
    return 0;
}
static void fight_changes(Guide *g, const State *s) {
    Fight *f = &g->fight;
    if (s->fight == f->is) return;
    char signs[128] = "";
    for (int i = 0; i < 6; ++i) if (f->signs >> i & 1) add(signs, sizeof(signs), "%s%s", *signs ? ", " : "", sign_names[i]);
    printf("Guide fight: %d -> %d after %lld ms; signs: %s; part %d, task %llu, enemies %d; a glance costs %.0f us, a look %.0f us (most %.0f)\n", f->is, s->fight,
           (long long)(g->now - f->changed), *signs ? signs : "none", s->part, (unsigned long long)f->serial, s->enemies,
           g->glances.n ? g->glances.us / (double)g->glances.n : 0, g->looks.n ? g->looks.us / (double)g->looks.n : 0, g->looks.most);
    fflush(stdout);
    f->is = s->fight;
    f->changed = g->now;
}

static void look_at_battle(Guide *g, State *s) {
    /* A battle begun in the field stays in the field's part (seen on the Thor): its task tells, not the part. */
    if (s->part != 5 && !g->playing) return;
    for (int again = 0; again < 3; ++again) {
        if (read_enemies(g->image, s) || !s->package) break;
        usleep(2000);
    }
    if (s->battle) s->mode = "battle"; /* not kept in g->mode: that is the part's */
}
static void look(Guide *g, State *s) {
    memset(s, 0, sizeof(*s));
    s->part = -2;
    s->enemies = -1;
    uintptr_t task, work;
    uint32_t part;
    if (read_pointer(g->image + SEQUENCE_TASK, &task) && task && read_pointer(task + TASK_WORK, &work) && work && read_u32(work + 4, &part)) {
        s->part = (int32_t)part;
        s->part_at = work + 4;
    }
    /* The program's own table of its parts: 1 title, 2 calendar, 3 field, 5 battle, 6 event, 7 novel, 8 town map, 10 camp,
     * 11 first reading, 13 movie; the others are tools of its makers. */
    switch (s->part) {
        case 1: s->mode = "title"; g->playing = 0; break;
        case 3: s->mode = "field"; g->playing = 1; break;
        case 5: s->mode = "battle"; g->playing = 1; break;
        case 2: case 6: case 7: case 8: case 10: s->mode = "other"; g->playing = 1; break;
        case -1: s->mode = g->mode ? g->mode : "other"; break; /* between two parts */
        default: s->mode = "other"; break;
    }
    g->mode = s->mode;
    uint32_t total, time;
    if (read_u32(g->image + TOTAL_DAY, &total) && read_u32(g->image + TIME_OF_DAY, &time)) {
        s->total = (int32_t)total;
        s->time = (int32_t)time;
        s->dated = g->playing && s->total >= 0 && s->total < 3650;
    }
    look_at_battle(g, s);
    s->fight = fight_of(g, s);
}
/* What tells at once that something may have changed: a few words at fixed places. */
typedef struct { uint32_t part, total, time, state; uintptr_t task, waits; } Glance;
static void glance(uintptr_t image, Glance *a) {
    uintptr_t task, work, keeps, held;
    memset(a, 0, sizeof(*a));
    if (read_pointer(image + SEQUENCE_TASK, &task) && task && read_pointer(task + TASK_WORK, &work) && work) (void)read_u32(work + 4, &a->part);
    (void)read_u32(image + TOTAL_DAY, &a->total);
    (void)read_u32(image + TIME_OF_DAY, &a->time);
    if (read_pointer(image + FIELD_BATTLE, &keeps) && keeps && read_pointer(keeps + 0x20, &held) && held && read_pointer(held, &a->task) && a->task)
        (void)read_u32(a->task, &a->state);
    (void)read_pointer(image + TASKS + task_lists[1].head, &a->waits);
}

static void compose(const State *s, char *to, size_t size) {
    *to = 0;
    add(to, size, "mode=%s\nfight=%d\n", s->mode, s->fight);
    if (s->dated) {
        int month, day, weekday;
        date_of(s->total, &month, &day, &weekday);
        add(to, size, "month=%d\nday=%d\nweekday=%d\n", month, day, weekday);
        if (s->time >= 0 && s->time <= 6) add(to, size, "time=%d\n", s->time);
    }
    for (int i = 0; i < s->enemies; ++i) {
        const Enemy *e = &s->enemy[i];
        add(to, size, "enemy%d=%u,%d,%d,%d,%d\n", i + 1, e->id, e->level, e->hp, e->most, e->alive);
    }
}
static int write_state(Guide *g, const char *body) {
    char aside[1024];
    if (snprintf(aside, sizeof(aside), "%s.tmp", g->file) >= (int)sizeof(aside)) return 0;
    FILE *f = fopen(aside, "w");
    if (!f) return 0;
    const int ok = fprintf(f, "seq=%lu\n%s", g->seq + 1, body) > 0;
    if (fclose(f) || !ok || rename(aside, g->file)) { unlink(aside); return 0; }
    ++g->seq;
    return 1;
}
/* Without a battle: which tasks there are, whenever that has changed (not without end: some come and go). */
static void log_tasks(Guide *g) {
    static char now[sizeof(g->tasks)];
    if (g->lists >= 60) return;
    *now = 0;
    (void)task_named(g->image, "", now, sizeof(now));
    if (!strcmp(now, g->tasks)) return;
    ++g->lists;
    memcpy(g->tasks, now, sizeof(now));
    char *rest = now;
    for (char *line; (line = strsep(&rest, "\n"));) printf("Guide tasks: %s\n", line);
    fflush(stdout);
}
static void log_state(Guide *g, const State *s) {
    char text[sizeof(g->logged)] = "";
    add(text, sizeof(text), "part %d (at 0x%zx), total day %d (+0x%x), time %d (+0x%x), %s", s->part, (size_t)s->part_at, s->total,
        TOTAL_DAY, s->time, TIME_OF_DAY, s->dated ? "dated" : "not dated");
    if (s->part == 5 || g->playing) {
        add(text, sizeof(text), "; battle task 0x%zx (way: %s; by name %s, by field %s), package 0x%zx, enemies %d", (size_t)s->task, s->way ? s->way : "none",
            s->by_name ? "holds" : "no", s->by_field ? "holds" : "no", (size_t)s->package, s->enemies);
        for (int i = 0; i < s->enemies; ++i)
            add(text, sizeof(text), "; [0x%zx] id %u level %d HP %d/%d%s", (size_t)s->enemy[i].data, s->enemy[i].id, s->enemy[i].level,
                s->enemy[i].hp, s->enemy[i].most, s->enemy[i].alive ? "" : " gone");
        add(text, sizeof(text), "%s", s->why);
        if (!s->battle) log_tasks(g);
    }
    if (!strcmp(text, g->logged)) return;
    memcpy(g->logged, text, sizeof(text));
    printf("Guide state: %s\n", text);
    fflush(stdout);
}
static void step(Guide *g) {
    State s;
    char body[sizeof(g->body)];
    look(g, &s);
    fight_changes(g, &s);
    if (g->log) log_state(g, &s);
    compose(&s, body, sizeof(body));
    if (g->wrote && !strcmp(body, g->body)) return;
    if (write_state(g, body)) {
        memcpy(g->body, body, sizeof(body));
        g->wrote = 1;
    } else {
        static int said;
        if (!said++) printf("Guide state: cannot write its file: %s\n", strerror(errno));
    }
}

/* ---- The search (BB_GUIDE_SCAN): for a game version or a place that the above does not fit. The file has lines
 * enemy=<id>[,<HP now>] and date=<month>,<day>; it is removed once read. Only memory that is there is read: a page nobody
 * has used yet stays unused. */
enum { MOST_WANTED = 8, MOST_HITS = 24, CHUNK = 1 << 20, OVERLAP = 0x80 };
typedef struct { uint32_t id; int32_t hp; } Wanted;
typedef struct {
    uintptr_t image, image_end;
    Wanted enemy[MOST_WANTED];
    int enemies, month, day, hits, loose, pointers, days;
    uintptr_t hit[MOST_HITS];
    int packages, finds, round;
    uintptr_t package[8];
    struct Find { uintptr_t at; int what, from; } find[256]; /* what leads to a unit's numbers: from them up to the battle's object */
    unsigned long long bytes, absent;
} Scan;
static const char *place(const Scan *s, uintptr_t at, char *to, size_t size) {
    if (at >= s->image && at < s->image_end) snprintf(to, size, "+0x%zx", (size_t)(at - s->image));
    else snprintf(to, size, "0x%zx", (size_t)at);
    return to;
}
static void scan_enemies(Scan *s, uintptr_t at, const unsigned char *d, size_t size) {
    char where[40];
    for (size_t i = 0; i + OVERLAP <= size; i += 4) {
        if (!(i & 7) && u64_of(d, i) == s->image + PACKAGE_VT && s->packages < 8) {
            s->package[s->packages++] = at + i;
            printf("Guide scan: a battle's object at %s\n", place(s, at + i, where, sizeof(where)));
        }
        for (int w = 0; w < s->enemies; ++w) {
            const Wanted *e = &s->enemy[w];
            if (u16_of(d, i + DATA_KIND) == 2 && u32_of(d, i + DATA_ID) == e->id && !(i & 7) &&
                (e->hp < 0 || (int32_t)u32_of(d, i + DATA_HP) == e->hp) && u32_of(d, i + DATA_HP) / 2 <= u32_of(d, i + DATA_BASE_HP) &&
                u32_of(d, i + DATA_BASE_HP) - 1 < 10000000 && u16_of(d, i + DATA_LEVEL) - 1u < 999) {
                if (s->hits < MOST_HITS) {
                    s->hit[s->hits++] = at + i;
                    printf("Guide scan: unit of enemy %u at %s: HP %d, base HP %d, level %u, state 0x%x\n", e->id, place(s, at + i, where, sizeof(where)),
                           (int32_t)u32_of(d, i + DATA_HP), (int32_t)u32_of(d, i + DATA_BASE_HP), u16_of(d, i + DATA_LEVEL), u32_of(d, i + DATA_STATE));
                }
            } else if (e->hp > 0 && (int32_t)u32_of(d, i + 0x40) == e->hp && s->loose < MOST_HITS && (at + i < s->image || at + i >= s->image_end)) {
                /* another form: the HP with the number close by */
                for (size_t k = 0; k < 0x80; k += 2)
                    if (u16_of(d, i + k) == e->id && k != 0x40 && k != 0x42) {
                        ++s->loose;
                        printf("Guide scan: HP %d at %s, %u as 16 bits at %+d from it\n", e->hp, place(s, at + i + 0x40, where, sizeof(where)), e->id, (int)k - 0x40);
                        break;
                    }
            }
        }
        if (s->month && at + i >= s->image && at + i < s->image_end && s->days < 2 * MOST_HITS) {
            const uint32_t a = u32_of(d, i), b = u32_of(d, i + 4), c = u32_of(d, i + 8);
            const char *what = a == (uint32_t)total_of(s->month, s->day) && c <= 6 && (a > 6 || at + i == s->image + TOTAL_DAY) ? "total day, small number 8 behind" :
                               a == (uint32_t)s->month && b == (uint32_t)s->day ? "month and day" : NULL;
            if (what) { ++s->days; printf("Guide scan: %s at %s\n", what, place(s, at + i, where, sizeof(where))); }
        }
    }
}
/* From a unit's numbers upwards, one step a round: the unit (numbers at + 8), the action (unit at + 0x30), a list's node (action at + 0x28),
 * the node before it or the battle's object (list heads), and the object's task (at + 0x48). Each pointer is logged with what lies at its object's start. */
enum { F_NUMBERS, F_UNIT, F_ACTION, F_NODE, F_PACKAGE };
static void scan_pointers(Scan *s, uintptr_t at, const unsigned char *d, size_t size) {
    static const struct { int up; const char *what; } step_of[] = {{UNIT_DATA, "unit"}, {ACTION_UNIT, "action"}, {NODE_ACTION, "node"}, {0, "node before"}, {TASK_WORK, "task"}};
    char where[40], to[40];
    const int known = s->finds;
    for (size_t i = 0; i + OVERLAP <= size; i += 8) {
        const uint64_t v = u64_of(d, i);
        if (v < 0x10000) continue;
        for (int h = 0; h < known; ++h) {
            const int what = s->find[h].what; /* the battle's object in the first round as well: the battle may be over by the last */
            if (v != s->find[h].at || s->pointers >= 160 || (what != s->round && (s->round || what != F_PACKAGE))) continue;
            const uintptr_t holder = at + i, object = holder - (uintptr_t)step_of[what].up;
            uintptr_t begins = 0;
            char more[80] = "";
            (void)read_memory(object, &begins, 8);
            const int in_image = begins >= s->image && begins < s->image_end;
            if (in_image) snprintf(more, sizeof(more), ", begins with +0x%zx", (size_t)(begins - s->image));
            for (int p = 0; p < s->packages; ++p)
                if (holder > s->package[p] && holder - s->package[p] < 0x8d0)
                    snprintf(more, sizeof(more), ", inside the battle's object 0x%zx at + 0x%zx", (size_t)s->package[p], (size_t)(holder - s->package[p]));
            if (what == F_PACKAGE) {
                char called[NAME_MOST + 1] = "";
                unsigned char t[TASK_SIZE];
                if (read_memory(object, t, sizeof(t)) && name_of(t, called)) for (char *c = called; *c; ++c) if (*c < 32 || *c > 126) *c = 0;
                snprintf(more, sizeof(more), ", name \"%s\"", called);
            }
            ++s->pointers;
            printf("Guide scan: %s holds a pointer to %s; as %s 0x%zx%s\n", place(s, holder, where, sizeof(where)), place(s, v, to, sizeof(to)), step_of[what].what,
                   (size_t)object, more);
            /* Units and actions begin with a place in the program; a node with the next node. */
            if (what < F_NODE && (what == F_ACTION || in_image) && s->finds < (int)(sizeof(s->find) / sizeof(*s->find)))
                s->find[s->finds++] = (struct Find){object, what + 1, h};
        }
    }
}
static void scan_region(Scan *s, uintptr_t lo, uintptr_t hi, unsigned char *buffer, void (*what)(Scan *, uintptr_t, const unsigned char *, size_t)) {
    const size_t page = (size_t)sysconf(_SC_PAGESIZE);
    unsigned char there[CHUNK / 4096 + 1];
    for (uintptr_t at = lo; at < hi; at += CHUNK) {
        const size_t size = hi - at < CHUNK ? hi - at : CHUNK, pages = (size + page - 1) / page;
        if (mincore((void *)at, size, (void *)there)) continue;
        for (size_t p = 0; p < pages;) {
            if (!(there[p] & 1)) { ++p; s->absent += page; continue; }
            size_t q = p;
            while (q < pages && there[q] & 1) ++q;
            const size_t part = (q - p) * page;
            /* A little of what follows, so that nothing is cut at the seam; else zeros. */
            memset(buffer + part, 0, OVERLAP);
            if (read_memory(at + p * page, buffer, part)) {
                if (q == pages && at + part < hi) (void)read_memory(at + q * page, buffer + part, OVERLAP);
                s->bytes += part;
                what(s, at + p * page, buffer, part + OVERLAP);
            }
            p = q;
        }
    }
}
#ifdef __APPLE__
static uintptr_t test_regions[4][2]; /* tests: there is no /proc here */
#endif
static void scan_memory(Scan *s, unsigned char *buffer, void (*what)(Scan *, uintptr_t, const unsigned char *, size_t)) {
#ifdef __APPLE__
    for (int i = 0; i < 4; ++i) scan_region(s, test_regions[i][0], test_regions[i][1], buffer, what);
#else
    FILE *maps = fopen("/proc/self/maps", "r");
    if (!maps) return;
    char line[512];
    while (fgets(line, sizeof(line), maps)) {
        unsigned long lo, hi;
        char access[8], name[256] = "";
        if (sscanf(line, "%lx-%lx %7s %*s %*s %*s %255[^\n]", &lo, &hi, access, name) < 3 || access[0] != 'r') continue;
        /* Not the files and libraries, not the graphics chip's memory. */
        if (name[0] == '/' && strncmp(name, "/memfd:", 7)) continue;
        if ((uintptr_t)buffer >= lo && (uintptr_t)buffer < hi) continue; /* our own copy */
        scan_region(s, lo, hi, buffer, what);
    }
    fclose(maps);
#endif
}
static void scan_when_asked(uintptr_t image, uintptr_t image_end, const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return;
    Scan s = {.image = image, .image_end = image_end};
    char line[128];
    while (fgets(line, sizeof(line), f)) {
        unsigned id;
        int hp = -1, month, day;
        if (s.enemies < MOST_WANTED && sscanf(line, "enemy=%u,%d", &id, &hp) >= 1) s.enemy[s.enemies++] = (Wanted){id, hp};
        else if (sscanf(line, "date=%d,%d", &month, &day) == 2 && month >= 1 && month <= 12 && day >= 1 && day <= 35) s.month = month, s.day = day;
    }
    fclose(f);
    unlink(path);
    const size_t room = CHUNK + OVERLAP + (size_t)sysconf(_SC_PAGESIZE);
    unsigned char *buffer = mmap(NULL, room, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (buffer == MAP_FAILED) return;
    struct timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    printf("Guide scan: %d enemies, date %d/%d\n", s.enemies, s.month, s.day);
    if (s.enemies || s.month) scan_memory(&s, buffer, scan_enemies);
    for (int h = 0; h < s.hits; ++h) s.find[s.finds++] = (struct Find){s.hit[h], F_NUMBERS, -1};
    for (int p = 0; p < s.packages; ++p) s.find[s.finds++] = (struct Find){s.package[p], F_PACKAGE, -1};
    for (s.round = F_NUMBERS; s.round <= F_NODE; ++s.round) {
        int any = !s.round && s.packages;
        for (int h = 0; h < s.finds; ++h) any |= s.find[h].what == s.round;
        if (any) scan_memory(&s, buffer, scan_pointers);
        fflush(stdout);
    }
    clock_gettime(CLOCK_MONOTONIC, &b);
    munmap(buffer, room);
    printf("Guide scan: done in %.1f s: %llu MiB read, %llu MiB not there; %d units, %d of another form, %d pointers, %d dates, %d battle objects\n",
           (double)(b.tv_sec - a.tv_sec) + (double)(b.tv_nsec - a.tv_nsec) / 1e9, s.bytes >> 20, s.absent >> 20, s.hits, s.loose, s.pointers, s.days, s.packages);
    fflush(stdout);
}

/* ---- The thread */
static double microseconds(void) {
    return (double)runtime_guest_clock() / 1e3; /* a pause does not count */
}
enum { GLANCE_EVERY = 100, LOOK_EVERY = 500 }; /* milliseconds */
static void *watch(void *unused) {
    (void)unused;
    static Guide g;
    uintptr_t end;
    runtime_title_text_range(&g.image, &end);
    g.file = getenv("BB_GUIDE_STATE_FILE");
    const char *log = getenv("BB_GUIDE_STATE_LOG"), *scan = getenv("BB_GUIDE_SCAN");
    g.log = log && *log && *log != '0';
    if (g.file && !*g.file) g.file = NULL;
    if (scan && !*scan) scan = NULL;
#ifdef __linux__
    setpriority(PRIO_PROCESS, 0, 10); /* this thread only */
#endif
    const int known = end - g.image >= IMAGE_LEAST && known_program(g.image, signs_109);
    if (g.file && !known) {
        unlink(g.file);
        printf("Guide state: off, this is not the program it knows\n");
        g.file = NULL;
    }
    if (g.file) printf("Guide state: on (a battle by its task's name or by what the field keeps)\n");
    fflush(stdout);
    Glance before = {0};
    int64_t looked = 0, asked = 0;
    while (g.file || scan) {
        const double a = microseconds();
        const int due = (int64_t)(a / 1e3) - looked >= LOOK_EVERY;
        g.now = (int64_t)(a / 1e3);
        if (g.file) {
            Glance now;
            glance(g.image, &now);
            const double b = microseconds();
            g.glances.us += b - a;
            ++g.glances.n;
            if (due || g.fight.is || memcmp(&now, &before, sizeof(now))) {
                before = now;
                step(&g);
                const double c = microseconds() - b;
                g.looks.us += c;
                ++g.looks.n;
                if (c > g.looks.most) g.looks.most = c;
                looked = g.now;
            }
        }
        if (scan && g.now - asked >= LOOK_EVERY) {
            asked = g.now;
            scan_when_asked(g.image, end, scan);
        }
        usleep(1000 * (g.file ? GLANCE_EVERY : LOOK_EVERY));
    }
    return NULL;
}
void runtime_guide_start(void) {
    const char *file = getenv("BB_GUIDE_STATE_FILE"), *scan = getenv("BB_GUIDE_SCAN");
    if (!((file && *file) || (scan && *scan)) || strcmp(runtime_title()->key, "metaphor")) return;
    pthread_t thread;
    if (!pthread_create(&thread, NULL, watch, NULL)) pthread_detach(thread);
}
#else
void runtime_guide_start(void) {}
#endif

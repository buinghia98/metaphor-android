/* The guide's state (src/runtime_guide.c) on a made-up program image: the places are the game's, every value is ours.
 * cc -std=c11 -O1 -g -Wall -Wextra -Werror -pthread -I. -Isrc tests/test_guide_state.c src/runtime_title.c -o t && ./t */
#include "../src/runtime_guide.c"
#include <assert.h>

static unsigned char *image, *heap;
static size_t used;
static void *take(size_t size) { void *p = heap + used; used += (size + 15) & ~(size_t)15; assert(used < 1 << 20); return p; }
static void put(void *at, size_t off, uint64_t v, size_t n) { memcpy((char *)at + off, &v, n); }
#define PTR(p) ((uint64_t)(uintptr_t)(p))

static int fight; /* what the file last read says */
static const char *text_of(const char *path) {
    static char t[65536];
    FILE *f = fopen(path, "r");
    if (!f) return NULL;
    t[fread(t, 1, sizeof(t) - 1, f)] = 0;
    fclose(f);
    fight = -1;
    char *line = strstr(t, "\nfight="); /* always there, right behind the mode; taken out for the comparisons below */
    if (line) { assert(line[8] == '\n'); fight = line[7] - '0'; memmove(line, line + 8, strlen(line + 8) + 1); }
    return t;
}
static unsigned char *tail;
static unsigned char *package;
static unsigned char *join(int kind, int id, int level, int hp, int base, uint32_t state, int flags) {
    unsigned char *node = take(0x30), *action = take(0x40), *unit = take(0x40), *data = take(0x1680);
    put(node, 0, 0, 8);
    put(node, NODE_ACTION, PTR(action), 8);
    put(action, 0, PTR(image) + 0x2400300, 8);
    put(unit, 0, PTR(image) + 0x2400400, 8);
    put(action, ACTION_FLAGS, (uint64_t)flags, 4);
    put(action, ACTION_UNIT, PTR(unit), 8);
    put(unit, UNIT_DATA, PTR(data), 8);
    put(data, DATA_KIND, (uint64_t)kind, 2);
    put(data, DATA_ID, (uint64_t)id, 4);
    put(data, DATA_HP, (uint64_t)hp, 4);
    put(data, DATA_BASE_HP, (uint64_t)base, 4);
    put(data, DATA_STATE, state, 4);
    put(data, DATA_LEVEL, (uint64_t)level, 2);
    if (tail) put(tail, 0, PTR(node), 8); else put(package, PACKAGE_ACTIONS, PTR(node), 8);
    tail = node;
    return data;
}

/* A task's name as the running game keeps it (read on the Thor in a battle): the task holds a string's kind, a pointer to its letters
 * and their number. The letters are not ended by a zero here, so that nothing counts on it. */
static void call_it(unsigned char *task, const char *name) {
    const size_t length = strlen(name);
    unsigned char *letters = take(0x40);
    memset(letters, 'x', 0x40);
    memcpy(letters, name, length);
    put(task, TASK_NAME, 3, 4);
    put(task, TASK_NAME + 8, PTR(letters), 8);
    put(task, TASK_NAME + 0x10, length, 4);
}

int main(void) {
    /* The date: the same as the program's own rounding for many days, checked at the seams. */
    int m, d, w;
    static const int days[][4] = {{0, 6, 1, 0}, {1, 6, 2, 1}, {29, 6, 30, 4}, {30, 7, 1, 0}, {179, 11, 30, 4}, {180, 12, 1, 0},
                                  {214, 12, 35, 4}, {215, 1, 1, 0}, {364, 5, 30, 4}, {365, 6, 1, 0}};
    for (size_t i = 0; i < sizeof(days) / sizeof(*days); ++i) {
        date_of(days[i][0], &m, &d, &w);
        assert(m == days[i][1] && d == days[i][2] && w == days[i][3]);
    }
    for (int t = 0; t < 365; ++t) { date_of(t, &m, &d, &w); assert(total_of(m, d) == t); }

    const size_t size = 0x2df4000;
    image = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    heap = mmap(NULL, 1 << 20, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    unsigned char *hole = mmap(NULL, 1 << 16, PROT_NONE, MAP_PRIVATE | MAP_ANON, -1, 0);
    assert(image != MAP_FAILED && heap != MAP_FAILED && hole != MAP_FAILED);

    /* Another program is refused; a known one is taken. */
    assert(!known_program(PTR(image), signs_109));
    memcpy(image + 0x1000, "made up", 7);
    const Sign ours[] = {{0x1000, 7, sum_of((const unsigned char *)"made up", 7)}, {0, 0, 0}};
    assert(known_program(PTR(image), ours));
    assert(!known_program(PTR(hole) - 0x1000, ours));

    char path[] = "guide.state";
    Guide g = {.image = PTR(image), .file = path, .log = 1};
    unlink(path);
    /* Nothing runs yet. */
    step(&g);
    assert(!strcmp(text_of(path), "seq=1\nmode=other\n"));

    /* The title: what the date places hold is not a date. */
    unsigned char *task = take(TASK_SIZE), *work = take(0x20);
    put(task, TASK_WORK, PTR(work), 8);
    put(image, SEQUENCE_TASK, PTR(task), 8);
    put(work, 4, 1, 4);
    put(image, TOTAL_DAY, 31, 4);
    put(image, TIME_OF_DAY, 5, 4);
    step(&g);
    assert(!strcmp(text_of(path), "seq=2\nmode=title\n"));
    step(&g); /* the same again: not written */
    assert(!strcmp(text_of(path), "seq=2\nmode=title\n"));

    /* The field, a change of time, and the moment between two parts. */
    put(work, 4, 3, 4);
    step(&g);
    assert(!strcmp(text_of(path), "seq=3\nmode=field\nmonth=7\nday=2\nweekday=1\ntime=5\n"));
    put(work, 4, (uint64_t)-1, 4);
    step(&g);
    assert(g.seq == 3);
    put(image, TIME_OF_DAY, 9, 4); /* not a time: left out */
    step(&g);
    assert(!strcmp(text_of(path), "seq=4\nmode=field\nmonth=7\nday=2\nweekday=1\n"));
    put(image, TIME_OF_DAY, 0, 4);

    /* A battle that is not made yet, then one with two of the party and three enemies. */
    put(work, 4, 5, 4);
    step(&g);
    assert(!strcmp(text_of(path), "seq=5\nmode=battle\nmonth=7\nday=2\nweekday=1\ntime=0\n"));
    unsigned char *other = take(0xc0), *battle = take(0xc0);
    package = take(0x8d0);
    unsigned char *nameless = take(0xc0), *lost = take(0xc0);
    call_it(other, "battle_init_read");
    call_it(battle, "battle");
    call_it(lost, "battle");
    put(lost, TASK_NAME + 8, PTR(hole), 8); /* its letters are gone */
    put(nameless, 0x68, PTR(lost), 8);
    put(lost, 0x68, PTR(battle), 8);
    put(other, 0x68, PTR(nameless), 8);
    put(image, TASKS + 0x5520, PTR(other), 8);
    put(battle, TASK_WORK, PTR(package), 8);
    put(battle, 0, 1, 4);
    put(battle, TASK_SERIAL, 41, 8);
    put(package, 0, PTR(image) + PACKAGE_VT, 8);
    join(1, 1, 9, 120, 120, 0, 0);
    unsigned char *a = join(2, 301, 7, 80, 100, 0, 0);
    join(3, 12, 9, 50, 60, 0, 0);
    unsigned char *b = join(2, 302, 12, 1000, 999, 0, 0);
    put(b, DATA_SKILLS + 8, SKILL_HP_30, 4);
    put(b, DATA_SKILLS + 12, SKILL_HP_15, 4);
    put(b, DATA_HP_ADDED, (uint64_t)-3, 2);
    join(2, 303, 1, 5, 5, STATE_DEAD, 0);
    join(2, 304, 1, 5, 5, 0, ACTION_GONE);
    step(&g);
    assert(!strcmp(text_of(path), "seq=6\nmode=battle\nmonth=7\nday=2\nweekday=1\ntime=0\nenemy1=301,7,80,100,1\nenemy2=302,12,1000,1444,1\n"
                                  "enemy3=303,1,5,5,0\nenemy4=304,1,5,5,0\n"));
    put(a, DATA_HP, 0, 4);
    step(&g);
    assert(strstr(text_of(path), "seq=7\n") && strstr(text_of(path), "enemy1=301,7,0,100,0\n"));

    /* The same battle begun in the field: the part stays the field's. Then its task is in no list, and the field's own note leads to it. */
    put(work, 4, 3, 4);
    step(&g);
    assert(g.seq == 7 && strstr(text_of(path), "mode=battle\n") && strstr(text_of(path), "enemy2=302,12,1000,1444,1\n"));
    unsigned char *keeps = take(0x28), *held = take(0x10);
    put(image, TASKS + 0x5520, 0, 8);
    step(&g);
    assert(!strcmp(text_of(path), "seq=8\nmode=field\nmonth=7\nday=2\nweekday=1\ntime=0\n"));
    put(image, FIELD_BATTLE, PTR(keeps), 8);
    put(keeps, 0x20, PTR(held), 8);
    put(held, 0, PTR(battle), 8);
    put(battle, 0, 2, 4);
    step(&g);
    assert(strstr(text_of(path), "seq=9\nmode=battle\n") && strstr(text_of(path), "enemy4=304,1,5,5,0\n") && strstr(g.logged, "way: field"));
    put(battle, 0, 3, 4); /* over */
    step(&g);
    assert(strstr(text_of(path), "seq=10\nmode=field\n") && !strstr(text_of(path), "enemy"));
    put(battle, 0, 2, 4);
    put(image, TASKS + 0x5530, PTR(battle), 8);
    step(&g);
    assert(g.seq == 11 && strstr(g.logged, "by name holds, by field holds"));

    /* Someone of an unknown kind or whose numbers are not there: the others stay, the log says it. */
    join(4, 77, 1, 5, 5, 0, 0);
    step(&g);
    assert(g.seq == 11 && strstr(g.logged, "of kind 4, id 77"));
    put(tail, NODE_ACTION, PTR(hole), 8);
    step(&g);
    assert(g.seq == 11 && strstr(g.logged, "not there"));
    /* Nobody in the list of everyone: the sides. */
    const uint64_t first = u64_of(package, PACKAGE_ACTIONS);
    put(package, PACKAGE_ACTIONS, 0, 8);
    put(package, PACKAGE_SIDE_B, first, 8);
    step(&g);
    assert(g.seq == 11 && strstr(g.logged, "list +0x150 is empty; list +0x110 is empty"));
    put(package, PACKAGE_ACTIONS, first, 8);
    put(package, PACKAGE_SIDE_B, 0, 8);

    /* Broken places: no crash, and no enemies rather than wrong ones. */
    put(tail, 0, PTR(tail), 8); /* a list without an end */
    step(&g);
    assert(strstr(text_of(path), "mode=field") && !strstr(text_of(path), "enemy") && strstr(g.logged, "has no end"));
    put(tail, 0, 0, 8);
    put(package, 0, 0x1234, 8);
    step(&g);
    assert(strstr(g.logged, "begins with 0x1234"));
    put(battle, TASK_WORK, PTR(hole) + 8, 8);
    step(&g);
    assert(strstr(g.logged, "cannot be read"));
    put(image, TASKS + 0x5530, 3, 8);
    put(image, FIELD_BATTLE, PTR(hole), 8);
    step(&g);
    put(image, SEQUENCE_TASK, PTR(hole), 8);
    step(&g);
    assert(strstr(text_of(path), "\nmode=other\nmonth=7\nday=2\nweekday=1\ntime=0\n"));
    put(package, 0, PTR(image) + PACKAGE_VT, 8);
    put(battle, TASK_WORK, PTR(package), 8);
    assert(access("guide.state.tmp", F_OK));

    /* The search. */
#ifdef __APPLE__
    test_regions[0][0] = PTR(image) + (0x2600000 & ~0x3fff), test_regions[0][1] = PTR(image) + size;
    test_regions[1][0] = PTR(heap), test_regions[1][1] = PTR(heap) + (1 << 20);
    test_regions[2][0] = PTR(hole), test_regions[2][1] = PTR(hole) + (1 << 16);
#endif
    put(image, 0x2700000, PTR(b), 8);
    put(package, PACKAGE_SIDE_A, u64_of((unsigned char *)(uintptr_t)first, 0), 8); /* the first enemy's node */
    FILE *f = fopen("scan.txt", "w");
    fprintf(f, "enemy=302,1000\nenemy=301\ndate=7,2\n");
    fclose(f);
    fflush(stdout);
    const int keep = dup(1);
    assert(freopen("scan.log", "w", stdout));
    scan_when_asked(PTR(image), PTR(image) + size, "scan.txt");
    fflush(stdout);
    dup2(keep, 1);
    const char *said = text_of("scan.log");
    char want[128];
    assert(access("scan.txt", F_OK));
    snprintf(want, sizeof(want), "unit of enemy 302 at 0x%zx: HP 1000, base HP 999", (size_t)PTR(b));
    assert(strstr(said, want));
    snprintf(want, sizeof(want), "unit of enemy 301 at 0x%zx: HP 0", (size_t)PTR(a));
    assert(strstr(said, want));
    snprintf(want, sizeof(want), "a battle's object at 0x%zx\n", (size_t)PTR(package));
    assert(strstr(said, want));
    assert(strstr(said, "; as unit 0x") && strstr(said, "; as action 0x") && strstr(said, "; as node 0x"));
    assert(strstr(said, "inside the battle's object") && strstr(said, "at + 0x110"));
    snprintf(want, sizeof(want), "; as task 0x%zx, name \"battle\"", (size_t)PTR(battle));
    assert(strstr(said, want));
    snprintf(want, sizeof(want), "+0x2700000 holds a pointer to 0x%zx", (size_t)PTR(b));
    assert(strstr(said, want));
    assert(strstr(said, "total day, small number 8 behind at +0x2a1aac0"));

    /* ---- fight=0|1|2: from the first sign to the end, and never longer. */
#define AT(ms, is, how) do { g.now = (ms); step(&g); (void)text_of(path); if (fight != (is)) { fprintf(stderr, "line %d: fight=%d\n", __LINE__, fight); return 1; } \
        assert(!strcmp(how, "") || strstr(text_of(path), how)); } while (0)
#define ENEMIES(on) (put(package, PACKAGE_ACTIONS, (on) ? first : 0, 8), put(package, PACKAGE_SIDE_A, 0, 8), put(package, PACKAGE_SIDE_B, 0, 8))
#define PART(n) put(work, 4, (uint64_t)(n), 4)
#define LISTS(running, waiting) (put(image, TASKS + 0x5530, PTR(running), 8), put(image, TASKS + 0x5520, PTR(waiting), 8))
    memset(&g.fight, 0, sizeof(g.fight));
    put(image, SEQUENCE_TASK, PTR(task), 8);
    put(image, FIELD_BATTLE, 0, 8);
    put(held, 0, 0, 8);
    put(keeps, 0x20, PTR(held), 8);
    put(battle, 0x68, 0, 8);
    put(battle, 0x78, 0, 8);
    LISTS(0, 0);
    PART(3);
    AT(1000, 0, "mode=field\n");
    /* Begun in the field: the task waits and has no object, then it runs and is loaded, then the enemies are there. */
    put(battle, 0, 1, 4), put(battle, TASK_SERIAL, 50, 8), put(battle, TASK_WORK, 0, 8);
    LISTS(0, battle);
    AT(1100, 1, "mode=field\n");
    put(battle, 0, 2, 4), put(battle, TASK_WORK, PTR(package), 8), ENEMIES(0);
    LISTS(battle, 0);
    AT(9000, 1, "mode=field\n");
    ENEMIES(1);
    AT(9100, 2, "mode=battle\n");
    /* A reading that misses the lists or the enemies for a moment does not end it. */
    LISTS(0, 0);
    AT(9200, 2, "");
    LISTS(battle, 0);
    ENEMIES(0);
    AT(9300, 2, "mode=field\n");
    ENEMIES(1);
    AT(9400, 2, "mode=battle\n");
    /* Won: the enemies are gone while the results are shown; it does not begin again. */
    ENEMIES(0);
    AT(10300, 2, "");
    AT(10400, 0, "mode=field\n");
    AT(60000, 0, "");
    /* Tried again: a new object in the same task. */
    unsigned char *again = take(0x8d0);
    memcpy(again, package, 0x8d0);
    put(battle, TASK_WORK, PTR(again), 8);
    AT(60100, 1, "");
    put(again, PACKAGE_ACTIONS, first, 8);
    AT(60200, 2, "mode=battle\n");
    /* Fled or lost: the task is over at once, though still in the list, with its enemies. */
    put(battle, 0, 3, 4);
    AT(60300, 0, "");
    LISTS(0, 0);
    AT(60400, 0, "mode=field\n");
    /* The field's own note alone; an enemy that never can be read: not for ever. */
    put(held, 0, PTR(battle), 8), put(image, FIELD_BATTLE, PTR(keeps), 8);
    AT(60500, 0, ""); /* the last one, over */
    put(battle, 0, 1, 4), put(battle, TASK_SERIAL, 51, 8), put(again, PACKAGE_ACTIONS, 0, 8);
    AT(61000, 1, "");
    AT(90900, 1, "");
    AT(91000, 0, "");
    put(again, PACKAGE_ACTIONS, first, 8);
    AT(91100, 2, "");
    /* To the title out of the fight, with the task left behind; a save is loaded; then a real one. */
    PART(1);
    AT(91200, 0, "mode=title\n");
    PART(-1);
    AT(91300, 0, "");
    PART(3);
    AT(91400, 0, "");
    put(battle, TASK_SERIAL, 52, 8);
    AT(91500, 2, "");
    put(battle, 0, 3, 4);
    AT(91600, 0, "");
    /* The battle's part: it counts before its task is made, not after; the next one again; not for ever. */
    put(image, FIELD_BATTLE, 0, 8);
    PART(5);
    AT(92000, 1, "mode=battle\n");
    put(battle, 0, 2, 4), put(battle, TASK_SERIAL, 53, 8);
    LISTS(battle, 0);
    AT(92100, 2, "enemy1=");
    put(battle, 0, 3, 4), LISTS(0, 0);
    AT(92200, 0, "mode=battle\n");
    PART(-1);
    AT(92300, 0, "");
    PART(5);
    AT(92400, 0, "");
    PART(3);
    AT(92500, 0, "");
    PART(5);
    AT(92600, 1, "");
    AT(122500, 1, "");
    AT(122600, 0, "");
    AT(200000, 0, "");
    /* The glance sees each of the first signs, and nothing where nothing is. */
    Glance one, two;
    PART(3);
    glance(g.image, &one), glance(g.image, &two);
    assert(!memcmp(&one, &two, sizeof(one)) && one.part == 3 && one.total == 31);
    LISTS(0, battle);
    glance(g.image, &two);
    assert(memcmp(&one, &two, sizeof(one)));
    LISTS(0, 0), put(image, FIELD_BATTLE, PTR(keeps), 8);
    glance(g.image, &two);
    assert(two.task == PTR(battle) && two.state == 3);
    glance(PTR(hole), &two);
    assert(!two.part && !two.task);
    fprintf(stderr, "PASS\n");
    return 0;
}

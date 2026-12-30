/* SPDX-License-Identifier: GPL-2.0-or-later
 * The press latch of src/runtime_pad.c (BB_PAD_LATCH): the game reads the pad once a frame, and a button pressed and let
 * go between two reads must still be seen. The writer of BB_PAD_FILE is played here; reads go through scePadReadState.
 *   cc -std=c11 -Wall -Wextra -Werror -pthread -I. -Isrc $(pkg-config --cflags vulkan sdl3) tests/test_pad_latch.c \
 *      $(pkg-config --libs sdl3) -o out/pad-latch-test && out/pad-latch-test
 * (on macOS also -Dst_mtim=st_mtimespec). With an argument, a folder of files that PadBridge.java wrote
 * (tests/mt/pad/run.sh). */
#define _GNU_SOURCE
#include <assert.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/wait.h>
#include <unistd.h>
#include "../src/runtime_pad.c"

static int capture;
static BbMouseState host_mouse={.focused=1};
int bbgpu_overlay_captures_input(void) { return capture; }
void bbgpu_mouse_state(BbMouseState *state) { *state=host_mouse; }
uint64_t guest_cpu_call(uintptr_t fn, unsigned count, const uint64_t *args) { (void)fn; (void)count; (void)args; return 0; }
uintptr_t runtime_lookup(const RuntimeExport *table, size_t count, const char *name) { (void)table; (void)count; (void)name; return 0; }

static char path[]="/tmp/bbport-pad-latch-XXXXXX";
/* The writer: a whole file in place of the last one, then past the runtime's 20 ms between looks. */
static void put(const char *tokens) {
    char temp[sizeof(path)+4]; snprintf(temp,sizeof(temp),"%s.tmp",path);
    FILE *f=fopen(temp,"w"); assert(f); fputs(tokens,f); fclose(f);
    assert(!rename(temp,path));
    usleep(25000);
}
/* Put without the wait: the game does not look between this and what follows. */
static PadData read_now(void) { PadData d; assert(!pad_read_state(PAD_HANDLE,&d)); return d; }
static PadData frame(void) { usleep(25000); return read_now(); }
/* The next frames' answers for one button, '1' down, '0' up. */
static void expect(uint32_t bit, const char *answers) {
    for (size_t i=0;answers[i];++i) {
        const int down=(frame().buttons&bit)!=0;
        if (down!=(answers[i]=='1')) { fprintf(stderr,"button %#x: read %zu of \"%s\" is %d\n",bit,i,answers,down); assert(0); }
    }
}
static void open_pad(void) {
    assert(!pad_init() && pad_open(1,0,0,NULL)==PAD_HANDLE);
}

static void *other_reader(void *out) { *(PadData *)out=read_now(); return NULL; }
static void latched(void) {
    setenv("BB_PAD_LATCH","1",1);
    open_pad();
    /* What was counted before the game's first look is not owed. */
    put("presses.cross=5 presses.r2=1\n"); expect(BTN_CROSS,"000");

    /* Holding: down at once and as long as held, up at once. */
    put("cross presses.cross=6\n"); expect(BTN_CROSS,"11111");
    put("presses.cross=6\n"); expect(BTN_CROSS,"000");

    /* A tap between two reads: down once, then up. */
    put("cross presses.cross=7\n"); put("presses.cross=7\n");
    expect(BTN_CROSS,"1000");
    /* Two taps between two reads: two presses. */
    put("cross presses.cross=8\n"); put("presses.cross=8\n"); put("cross presses.cross=9\n"); put("presses.cross=9\n");
    expect(BTN_CROSS,"101000");
    /* Let go and pressed again while the game saw it held: a release, then the press. */
    put("cross presses.cross=10\n"); expect(BTN_CROSS,"11");
    put("presses.cross=10\n"); put("cross presses.cross=11\n"); expect(BTN_CROSS,"0111");
    put("presses.cross=11\n"); expect(BTN_CROSS,"00");
    /* A tap, then pressed and held. */
    put("presses.cross=12\n"); put("cross presses.cross=13\n"); expect(BTN_CROSS,"10111");
    put("presses.cross=13\n"); expect(BTN_CROSS,"0");

    /* Several reads within one frame, also from another thread, all see the press; it is not used up. */
    put("presses.cross=14\n"); usleep(25000);
    for (int i=0;i<4;++i) assert(read_now().buttons&BTN_CROSS);
    PadData other; pthread_t t;
    assert(!pthread_create(&t,NULL,other_reader,&other) && !pthread_join(t,NULL) && (other.buttons&BTN_CROSS));
    expect(BTN_CROSS,"00");

    /* Another button held, the sticks and an analog trigger are as written while a tap is reported. */
    put("square lx=10 ly=200 r2=100 presses.cross=15 presses.square=1 presses.r2=1\n");
    PadData d=frame();
    assert((d.buttons&(BTN_CROSS|BTN_SQUARE|BTN_R2))==(BTN_CROSS|BTN_SQUARE|BTN_R2) && d.left_x==10 && d.left_y==200 && d.r2==100);
    d=frame();
    assert((d.buttons&(BTN_CROSS|BTN_SQUARE|BTN_R2))==(BTN_SQUARE|BTN_R2) && d.left_x==10 && d.r2==100);
    /* A pull too light to count as the button stays as it is. */
    put("r2=20 presses.cross=15 presses.square=1 presses.r2=1\n"); expect(BTN_R2,"00"); assert(frame().r2==20);
    /* A trigger tap: the button and the full value, once. */
    put("r2=0 presses.r2=2\n"); d=frame(); assert((d.buttons&BTN_R2) && d.r2==255);
    d=frame(); assert(!(d.buttons&BTN_R2) && d.r2==0);
    put("presses.r2=2 presses.l2=1\n"); d=frame(); assert((d.buttons&BTN_L2) && d.l2==255 && !(d.buttons&BTN_R2));
    assert(frame().l2==0);
    /* A touchpad tap carries its touch. */
    put("presses.touchpad=1\n"); d=frame(); assert((d.buttons&BTN_TOUCHPAD) && d.touch_count==1);
    d=frame(); assert(!(d.buttons&BTN_TOUCHPAD) && !d.touch_count);
    /* Every button by its own count. */
    for (size_t i=0;i<PAD_NAMES;++i) {
        char tokens[64]; snprintf(tokens,sizeof(tokens),"presses.%s=900\n",pad_names[i].name);
        put(tokens); assert(frame().buttons&pad_names[i].ps);
        assert(!(frame().buttons&pad_names[i].ps));
    }

    /* Far more taps than reads: at most three wait, and it ends released. */
    put("presses.circle=1\n"); frame(); frame();
    put("presses.circle=50\n"); expect(BTN_CIRCLE,"10101000000");

    /* The settings menu has the input: what was pressed then does not reach the game afterwards. */
    put("presses.circle=50\n"); capture=1; assert(!frame().buttons);
    put("presses.circle=52\n"); frame(); capture=0;
    expect(BTN_CIRCLE,"000");
    /* A new writer counts from 0 again. */
    put("\n"); expect(BTN_CIRCLE,"00");
    put("presses.circle=1\n"); expect(BTN_CIRCLE,"100");

    /* The release is written within the same tick of the clock as the press: the file time does not move. */
    put("triangle presses.triangle=1\n"); expect(BTN_TRIANGLE,"11");
    struct stat st; assert(!stat(path,&st));
    put("presses.triangle=1\n");
    const struct timespec times[2]={st.st_mtim,st.st_mtim};
    assert(!utimensat(AT_FDCWD,path,times,0));
    expect(BTN_TRIANGLE,"00");

    /* Random taps and holds, two reads or more after each: every press is one press to the game, and none stays. */
    put("\n"); frame(); frame();
    srand(1);
    unsigned count=0, seen=0; int held=0, before=0;
    for (int step=0;step<60;++step) {
        const int tap=!held && rand()%3==0;
        if (tap) ++count; else if (rand()%2) { held=!held; if (held) ++count; }
        char tokens[64]; snprintf(tokens,sizeof(tokens),"%s presses.down=%u\n",held ? "down" : "",count);
        put(tokens);
        for (int r=0, reads=2+rand()%3;r<reads;++r) {
            const int now=(frame().buttons&BTN_DOWN)!=0;
            seen+=now && !before; before=now;
        }
        assert(before==held);
    }
    assert(seen==count && count>15);
}
static void unlatched(void) { /* the switch off: as before, the tap between two reads is lost */
    setenv("BB_PAD_LATCH","0",1);
    open_pad();
    put("presses.cross=0\n"); expect(BTN_CROSS,"0");
    put("cross presses.cross=1\n"); put("presses.cross=1\n"); expect(BTN_CROSS,"00");
    put("cross presses.cross=2\n"); expect(BTN_CROSS,"11");
}
/* What PadBridge.java wrote: "start" after it was made, "taps" after presses the game never looked at. */
static void from_bridge(const char *folder) {
    setenv("BB_PAD_LATCH","1",1);
    open_pad();
    char name[1024], text[2048];
    static const char *const files[2]={"start","taps"};
    for (int i=0;i<2;++i) {
        snprintf(name,sizeof(name),"%s/%s",folder,files[i]);
        FILE *f=fopen(name,"r"); assert(f && fgets(text,sizeof(text),f)); fclose(f);
        put(text);
        if (!i) assert(!frame().buttons);
    }
    unsigned presses[PAD_NAMES]={0}; uint32_t before=0;
    for (int r=0;r<10;++r) {
        const uint32_t now=frame().buttons;
        for (size_t i=0;i<PAD_NAMES;++i) presses[i]+=(now&~before&pad_names[i].ps)!=0;
        before=now;
    }
    assert(!before);
    for (size_t i=0;i<PAD_NAMES;++i) {
        const char *n=pad_names[i].name;
        const unsigned want=!strcmp(n,"cross") ? 2 : !strcmp(n,"up") || !strcmp(n,"square") || !strcmp(n,"r2") ? 1 : 0;
        if (presses[i]!=want) { fprintf(stderr,"%s: %u presses, %u expected\n",n,presses[i],want); assert(0); }
    }
}

static int alone(void (*run)(void)) { /* the switch is read once: each in a process of its own */
    fflush(stdout);
    const pid_t child=fork();
    assert(child>=0);
    if (!child) { run(); exit(0); }
    int status=0;
    assert(waitpid(child,&status,0)==child);
    return !WIFEXITED(status) || WEXITSTATUS(status);
}
int main(int argc, char **argv) {
    const int fd=mkstemp(path); assert(fd>=0); close(fd);
    setenv("BB_PAD_FILE",path,1); setenv("BB_PAD_QUIET","1",1); setenv("BB_ANDROID_INPUT","1",1);
    int failed=0;
    if (argc>1) { from_bridge(argv[1]); }
    else failed=alone(latched) | alone(unlatched);
    unlink(path);
    if (!failed) puts(argc>1 ? "PASS: PadBridge's presses reach the game" : "PASS: pad latch");
    return failed;
}

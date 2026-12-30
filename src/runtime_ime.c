/* libSceIme: the on-screen keyboard (sceImeOpen, which the game uses for names) and the hardware
 * keyboard interface, with no hardware keyboard connected. Nothing is drawn here: the text is typed
 * where ImeDialog's text is typed (runtime_text_begin) and reaches the game as the events the PS4
 * sends: Open, then UpdateText for each letter and PressEnter, or PressClose. One event for each
 * sceImeUpdate: Metaphor looks for Enter first and then no longer takes over a text that came with it. Behaviour and layouts follow shadPS4
 * (src/core/libraries/ime/{ime.cpp,ime_keyboard.cpp,ime_common.h}, GPL-2.0-or-later). */
#include "runtime.h"
#include "guest_cpu.h"
#include "runtime_mt.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#define IME_BUSY ((int32_t)0x80bc0001)
#define IME_NOT_OPENED ((int32_t)0x80bc0002)
#define IME_INVALID_TYPE ((int32_t)0x80bc0011)
#define IME_INVALID_LENGTH ((int32_t)0x80bc0016)
#define IME_INVALID_BUFFER ((int32_t)0x80bc0017)
#define IME_INVALID_WORK ((int32_t)0x80bc0020)
#define IME_INVALID_HANDLER ((int32_t)0x80bc0022)
#define IME_INVALID_ADDRESS ((int32_t)0x80bc0031)
#define MAX_TEXT 2048

enum { EVENT_OPEN=0, EVENT_UPDATE_TEXT=1, EVENT_PRESS_CLOSE=4, EVENT_PRESS_ENTER=5, EVENT_KEYBOARD_OPEN=256 };

typedef struct {
    int32_t user; uint32_t type; uint64_t languages; uint32_t enter_label, input_method;
    void *filter; uint32_t option, max_length; uint16_t *buffer;
    float x, y; uint32_t halign, valign; void *work, *arg; uintptr_t handler; uint8_t reserved[8];
} Param;
typedef struct { uint32_t option; uint8_t reserved1[4]; void *arg; uintptr_t handler; uint8_t reserved2[8]; } KeyboardParam;
typedef struct {
    uint32_t id, pad;
    union {
        struct { float x, y; uint32_t width, height; } rect;
        struct { uint16_t *str; uint32_t caret, areas; struct { uint32_t mode, index; int32_t length; } area[4]; } text;
        struct { int32_t user; uint32_t resource[5]; } keyboards;
        uint8_t reserved[64];
    } param;
} Event;
_Static_assert(sizeof(Param)==96 && sizeof(KeyboardParam)==32 && sizeof(Event)==72,"libSceIme layouts");

static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;
static struct {
    int open, open_pending, waiting, answer; /* answer: 0 none, 1 confirmed, 2 cancelled */
    int updating;
    unsigned generation;
    Param param;
    uint32_t width, height;
    char text[MAX_TEXT*3+1];
    int typing; uint32_t typed; /* the confirmed text goes in letter by letter: typed of them are in */
    uint16_t letters[MAX_TEXT+1];
} ime;
static struct { int open, open_pending; int32_t user; KeyboardParam param; } keyboard;

/* The text of an UpdateText event. Metaphor takes over the caret of the event only when the upper half of the text's
 * address is 2 (0xef5233 of the 1.09 program), a range the PS4 gives out memory in; without it the letters come in
 * the wrong order. So the event points to a copy there, or to the game's own buffer when that range is taken.
 * BB_IME_LOW=1: always the game's buffer. */
static uint16_t *event_text(uint16_t *text, uint32_t max) {
    static uint16_t *copy;
    static int tried;
    if (!tried) {
        tried=1;
#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0 /* an address asked for, checked below */
#endif
        for (uintptr_t at=0x280000000ull;at<0x300000000ull && !copy && !getenv("BB_IME_LOW");at+=0x10000000ull) {
            void *p=mmap((void *)at,(MAX_TEXT+1)*sizeof(uint16_t),PROT_READ|PROT_WRITE,
                         MAP_PRIVATE|MAP_ANON|MAP_FIXED_NOREPLACE,-1,0);
            if (p==MAP_FAILED) continue;
            if ((uintptr_t)p>>32==2) copy=p;
            else munmap(p,(MAX_TEXT+1)*sizeof(uint16_t));
        }
        printf("Runtime: IME text for events at %p\n",(void *)(copy ? copy : text));
    }
    if (!copy) return text;
    memcpy(copy,text,max*sizeof(uint16_t));
    copy[max]=0;
    return copy;
}

/* Panel size in the 1920x1080 space, for games built with SDK 1.70 or later (shadPS4 GetImePanelSize). */
static int32_t panel_size(const Param *p, uint32_t *width, uint32_t *height) {
    if (p->type>4) return IME_INVALID_TYPE;
    *width=p->type==4 ? 0x172 : 0x319;
    *height=p->type==4 ? 0x192 : 0x198;
    if (p->option & 0x4000) { *width*=2; *height*=2; } /* USE_OVER_2K_COORDINATES */
    return 0;
}
static ABI void ime_param_init(Param *p) {
    if (!p) return;
    memset(p,0,sizeof(*p));
    p->user=-1;
}
static ABI int32_t ime_panel_size(const Param *p, uint32_t *width, uint32_t *height) {
    if (!p || !width || !height) return IME_INVALID_ADDRESS;
    return panel_size(p,width,height);
}
static ABI int32_t ime_open(const Param *p, const void *extended) {
    (void)extended;
    if (!p) return IME_INVALID_ADDRESS;
    uint32_t width, height;
    int32_t bad=panel_size(p,&width,&height);
    if (bad) return bad;
    if (!p->max_length || p->max_length>MAX_TEXT) return IME_INVALID_LENGTH;
    if (!p->buffer) return IME_INVALID_BUFFER;
    if (!p->work) return IME_INVALID_WORK;
    if (!p->handler) return IME_INVALID_HANDLER;
    pthread_mutex_lock(&lock);
    if (ime.open) { pthread_mutex_unlock(&lock); return IME_BUSY; }
    ime.open=1; ime.open_pending=1; ime.answer=0; ime.typing=0; ++ime.generation;
    ime.param=*p; ime.width=width; ime.height=height;
    char initial[512];
    runtime_utf16_to_utf8(p->buffer,p->max_length,initial,sizeof(initial));
    ime.waiting=runtime_text_begin(initial,"Text",p->max_length,"Player",ime.text,sizeof(ime.text));
    if (!ime.waiting) ime.answer=1;
    pthread_mutex_unlock(&lock);
    printf("Runtime: IME keyboard opened (at most %u characters)\n",p->max_length);
    if (p->filter) puts("Runtime: IME text filter of the game is not run (not done)");
    return 0;
}
static ABI int32_t ime_close(void) {
    pthread_mutex_lock(&lock);
    int32_t result=ime.open ? 0 : IME_NOT_OPENED;
    /* An answer still awaited from the app is dropped with the next request. */
    if (!result) { ime.open=0; ++ime.generation; }
    pthread_mutex_unlock(&lock);
    return result;
}
static void call(uintptr_t handler, void *arg, const Event *event) {
    const uint64_t args[2]={(uint64_t)(uintptr_t)arg,(uint64_t)(uintptr_t)event};
    guest_cpu_call(handler,2,args);
}
static ABI int32_t ime_update(uintptr_t handler) {
    Event events[4];
    uintptr_t handlers[4]; void *args[4];
    int count=0, mine[4]={0};
    pthread_mutex_lock(&lock);
    const int keyboard_here=keyboard.open && keyboard.param.handler==handler;
    if (!ime.open && !keyboard_here) { pthread_mutex_unlock(&lock); return IME_NOT_OPENED; }
    if (ime.updating) { pthread_mutex_unlock(&lock); return 0; }
    const unsigned generation=ime.generation;
    memset(events,0,sizeof(events));
    if (keyboard_here && keyboard.open_pending) {
        keyboard.open_pending=0;
        events[count].id=EVENT_KEYBOARD_OPEN;
        events[count].param.keyboards.user=keyboard.user; /* no resource ids: no keyboard */
        handlers[count]=handler; args[count]=keyboard.param.arg; ++count;
    }
    if (ime.open && ime.param.handler==handler) {
        if (ime.open_pending) {
            ime.open_pending=0;
            events[count].id=EVENT_OPEN;
            events[count].param.rect.x=ime.param.x; events[count].param.rect.y=ime.param.y;
            events[count].param.rect.width=ime.width; events[count].param.rect.height=ime.height;
            handlers[count]=handler; args[count]=ime.param.arg; mine[count]=1; ++count;
        }
        if (ime.waiting) {
            const int state=runtime_text_poll(ime.text,sizeof(ime.text));
            if (state) { ime.waiting=0; ime.answer=state==1 ? 1 : 2; }
        }
        if (ime.answer==1 && !count) {
            uint16_t *const text=ime.param.buffer;
            const uint32_t max=ime.param.max_length;
            uint32_t length=0;
            while (length<max && text[length]) ++length;
            int32_t change=0; uint32_t at=0;
            if (!ime.typing) {
                memset(ime.letters,0,sizeof(ime.letters));
                runtime_utf8_to_utf16(ime.text,ime.letters,max);
                ime.typing=1; ime.typed=0;
                if (length) { /* what stood there goes first */
                    memset(text,0,length*sizeof(*text));
                    change=-(int32_t)length;
                }
            }
            if (!change && ime.typed<max && ime.letters[ime.typed] && length<max) {
                text[length]=ime.letters[ime.typed++];
                if (length+1<max) text[length+1]=0;
                at=length; change=1;
            }
            if (change) {
                events[count].id=EVENT_UPDATE_TEXT;
                events[count].param.text.str=event_text(text,max);
                events[count].param.text.caret=change>0 ? at+1 : 0;
                events[count].param.text.areas=1;
                events[count].param.text.area[0].mode=1; /* Edit */
                events[count].param.text.area[0].index=at;
                events[count].param.text.area[0].length=change;
                handlers[count]=handler; args[count]=ime.param.arg; mine[count]=1; ++count;
            }
        }
        if (ime.answer && !count) {
            events[count].id=ime.answer==1 ? EVENT_PRESS_ENTER : EVENT_PRESS_CLOSE;
            handlers[count]=handler; args[count]=ime.param.arg; mine[count]=1; ++count;
            printf("Runtime: IME keyboard %s\n",ime.answer==1 ? "confirmed" : "closed by the player");
            ime.answer=0; ime.typing=0;
        }
    }
    ime.updating=1;
    pthread_mutex_unlock(&lock);
    /* No lock held: the game calls sceImeSetText, sceImeSetCaret and sceImeClose from its handler. */
    for (int i=0;i<count;++i) {
        pthread_mutex_lock(&lock);
        const int gone=mine[i] && (!ime.open || ime.generation!=generation);
        pthread_mutex_unlock(&lock);
        if (!gone) call(handlers[i],args[i],&events[i]);
    }
    pthread_mutex_lock(&lock);
    ime.updating=0;
    pthread_mutex_unlock(&lock);
    return 0;
}
static ABI int32_t ime_set_text(const uint16_t *text, uint32_t length) {
    pthread_mutex_lock(&lock);
    int32_t result=!ime.open ? IME_NOT_OPENED : !text ? IME_INVALID_ADDRESS : 0;
    if (!result) {
        uint32_t n=0;
        while (n<length && n<ime.param.max_length && text[n]) ++n;
        memmove(ime.param.buffer,text,n*sizeof(*text));
        ime.param.buffer[n]=0;
    }
    pthread_mutex_unlock(&lock);
    return result;
}
/* The caret is where the app's own text field has it: nothing to move here. */
static ABI int32_t ime_set_caret(const void *caret) {
    pthread_mutex_lock(&lock);
    int32_t result=!ime.open ? IME_NOT_OPENED : !caret ? IME_INVALID_ADDRESS : 0;
    pthread_mutex_unlock(&lock);
    return result;
}
static ABI int32_t ime_keyboard_open(int32_t user, const KeyboardParam *p) {
    if (!p) return IME_INVALID_ADDRESS;
    if (!p->handler) return IME_INVALID_HANDLER;
    pthread_mutex_lock(&lock);
    int32_t result=keyboard.open ? IME_BUSY : 0;
    if (!result) { keyboard.open=1; keyboard.open_pending=1; keyboard.user=user; keyboard.param=*p; }
    pthread_mutex_unlock(&lock);
    return result;
}
static ABI int32_t ime_keyboard_close(int32_t user) {
    (void)user;
    pthread_mutex_lock(&lock);
    int32_t result=keyboard.open ? 0 : IME_NOT_OPENED;
    keyboard.open=0;
    pthread_mutex_unlock(&lock);
    return result;
}
static const RuntimeExport exports[]={
    {"sceImeParamInit",ime_param_init}, {"sceImeGetPanelSize",ime_panel_size}, {"sceImeOpen",ime_open},
    {"sceImeClose",ime_close}, {"sceImeUpdate",ime_update}, {"sceImeSetText",ime_set_text},
    {"sceImeSetCaret",ime_set_caret}, {"sceImeKeyboardOpen",ime_keyboard_open},
    {"sceImeKeyboardClose",ime_keyboard_close},
};
uintptr_t runtime_ime_resolve(const char *name) { return RUNTIME_LOOKUP(exports,name); }

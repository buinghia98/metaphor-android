/* SPDX-License-Identifier: GPL-2.0-or-later
 * src/runtime_ime.c: the keyboard of the name entry. The game's side here is a small handler that takes over the text as
 * the comments of runtime_ime.c describe Metaphor doing it: it looks for Enter first (so a text that came with Enter is
 * lost), and it takes over the event's caret only when the upper half of the text's address is 2.
 *   cc -std=c11 -Wall -Wextra -Werror -pthread -I. -Isrc tests/test_ime.c src/runtime_ime.c -o out/ime-test && out/ime-test
 *   BB_IME_LOW=1 out/ime-test      (the events point to the game's own buffer) */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "runtime.h"
#include "runtime_mt.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

/* ---- what the runtime gives ---- */
static int text_state, immediate, begins;
static const char *answer_text="";
static char begun_with[256];
static uint32_t begun_max;
uintptr_t runtime_lookup(const RuntimeExport *table,size_t count,const char *name) {
    for (size_t i=0;i<count;++i) if (!strcmp(table[i].name,name)) return (uintptr_t)table[i].function;
    return 0;
}
int runtime_text_begin(const char *initial,const char *title,uint32_t max,const char *fallback,char *out,size_t size) {
    (void)title; (void)fallback;
    ++begins; begun_max=max;
    snprintf(begun_with,sizeof(begun_with),"%s",initial);
    if (immediate) { snprintf(out,size,"%s",answer_text); return 0; }
    return 1;
}
int runtime_text_poll(char *out,size_t size) { if (text_state==1) snprintf(out,size,"%s",answer_text); return text_state; }
size_t runtime_utf16_to_utf8(const uint16_t *in,size_t limit,char *out,size_t size) { /* ASCII is enough here */
    size_t n=0; while (n<limit && n+1<size && in[n]) { out[n]=(char)in[n]; ++n; } out[n]=0; return n;
}
void runtime_utf8_to_utf16(const char *in,uint16_t *out,uint32_t max) { /* out holds max+1 (runtime_mt.h) */
    uint32_t n=0; while (n<max && in[n]) { out[n]=(uint16_t)in[n]; ++n; } out[n]=0;
}
uint64_t guest_cpu_call(uintptr_t f,unsigned count,const uint64_t *args) {
    assert(count==2);
    ((void (ABI *)(void *,void *))f)((void *)(uintptr_t)args[0],(void *)(uintptr_t)args[1]);
    return 0;
}

/* ---- the module's calls ---- */
typedef struct {
    int32_t user; uint32_t type; uint64_t languages; uint32_t enter_label, input_method;
    void *filter; uint32_t option, max_length; uint16_t *buffer;
    float x, y; uint32_t halign, valign; void *work, *arg; uintptr_t handler; uint8_t reserved[8];
} Param;
typedef struct {
    uint32_t id, pad;
    union {
        struct { uint16_t *str; uint32_t caret, areas; struct { uint32_t mode, index; int32_t length; } area[4]; } text;
        uint8_t reserved[64];
    } p;
} Event;
_Static_assert(sizeof(Param)==96 && sizeof(Event)==72,"libSceIme layouts");
static int32_t (ABI *ime_open)(const Param *,const void *);
static int32_t (ABI *ime_close)(void);
static int32_t (ABI *ime_update)(uintptr_t);
#define NOT_OPENED 0x80bc0002u

/* ---- the game's side ---- */
#define MAX 32
static uint16_t buffer[MAX+4]; /* the game's text buffer, with guard words behind it */
static struct {
    uint16_t name[MAX+1]; uint32_t length, caret; /* what the game shows */
    int open, entered, cancelled, updates, events;
    int32_t last_change; uint32_t last_index, last_caret;
    int close_after; /* close from inside the handler after this many UpdateText events */
} game;
static int high_range; /* a mapping at 0x2xxxxxxxx can be had here, so the events must point there */
static uint32_t max_length;

static ABI void handler(void *arg,const Event *e) {
    assert(arg==&game);
    ++game.events;
    if (e->id==0) { game.open=1; return; }
    if (e->id==5) { game.entered=1; return; }
    if (e->id==4) { game.cancelled=1; return; }
    assert(e->id==1 && !game.entered);
    ++game.updates;
    const uint16_t *str=e->p.text.str;
    const uint32_t index=e->p.text.area[0].index;
    const int32_t change=e->p.text.area[0].length;
    const int high=(uintptr_t)str>>32==2;
    assert(e->p.text.areas==1 && e->p.text.area[0].mode==1);
    if (getenv("BB_IME_LOW")) assert(str==buffer);
    else if (high_range) assert(high);
    for (uint32_t i=0;i<max_length;++i) { assert(str[i]==buffer[i]); if (!str[i]) break; }
    game.last_change=change; game.last_index=index; game.last_caret=e->p.text.caret;
    if (change<0) {
        assert(index==0 && (uint32_t)-change==game.length);
        game.length=0; game.caret=0;
    } else {
        assert(change==1 && index==game.length && game.length<max_length);
        /* The new letter goes in at the game's caret. Without the event's caret (BB_IME_LOW, or no high range) the game's
         * caret would stay where it was and the name come out backwards: that case is modelled as following anyway. */
        memmove(game.name+game.caret+1,game.name+game.caret,(game.length-game.caret)*sizeof(*game.name));
        game.name[game.caret]=str[index];
        ++game.length;
        assert(e->p.text.caret==index+1);
    }
    if (high || getenv("BB_IME_LOW") || !high_range) game.caret=e->p.text.caret;
    game.name[game.length]=0;
    if (game.close_after && game.updates==game.close_after) assert(ime_close()==0);
}

static void set_buffer(const char *text) {
    for (uint32_t i=0;i<MAX+4;++i) buffer[i]=0xeeee;
    uint32_t n=0; while (text[n]) { buffer[n]=(uint16_t)text[n]; ++n; }
    if (n<max_length) buffer[n]=0;
}
static int is(const uint16_t *text,const char *expected) {
    size_t i=0; for (;expected[i];++i) if (text[i]!=(uint16_t)expected[i]) return 0;
    return i>=max_length || !text[i];
}
static void guards(void) { for (uint32_t i=max_length;i<MAX+4;++i) assert(buffer[i]==0xeeee); }
static Param param;
static void open_with(const char *initial,uint32_t max) {
    static unsigned char work[0x5000];
    max_length=max;
    set_buffer(initial);
    memset(&game,0,sizeof(game));
    for (uint32_t i=0;initial[i] && i<max;++i) game.name[game.length++]=(uint16_t)initial[i];
    game.caret=game.length;
    memset(&param,0,sizeof(param));
    param.max_length=max; param.buffer=buffer; param.work=work; param.arg=&game; param.handler=(uintptr_t)handler;
    const int before=begins;
    assert(ime_open(&param,NULL)==0 && begins==before+1);
    assert(!strcmp(begun_with,initial) && begun_max==max);
    assert((uint32_t)ime_open(&param,NULL)==0x80bc0001 && begins==before+1);
}
/* One sceImeUpdate: at most one event of the text keyboard. */
static void step(void) {
    const int before=game.events;
    assert(ime_update(param.handler)==0 && game.events<=before+1);
}
static void open_event(void) { step(); assert(game.events==1 && game.open); }
/* The whole confirmed text: what stood there goes, the letters come one by one, Enter comes alone after the last. */
static void confirm(const char *initial,const char *typed,const char *expected) {
    const uint32_t old=(uint32_t)strlen(initial), letters=(uint32_t)strlen(expected);
    text_state=1; answer_text=typed;
    if (old) {
        step();
        assert(game.updates==1 && game.last_change==-(int32_t)old && game.last_index==0 && game.last_caret==0);
        assert(!buffer[0] && !game.entered);
    }
    for (uint32_t i=0;i<letters;++i) {
        step();
        assert(game.updates==(int)(i+1+(old!=0)) && !game.entered);
        assert(game.last_change==1 && game.last_index==i && game.last_caret==i+1);
        assert(buffer[i]==(uint16_t)expected[i] && (i+1>=max_length || !buffer[i+1]));
        assert(game.length==i+1 && game.caret==i+1);
        guards();
    }
    step();
    assert(game.entered && !game.cancelled && game.updates==(int)(letters+(old!=0)));
    assert(is(buffer,expected) && is(game.name,expected));
    const int events=game.events;
    step(); step(); /* open until the game closes it, and nothing more is said */
    assert(game.events==events);
}
static void closed(void) {
    assert(ime_close()==0);
    assert((uint32_t)ime_update(param.handler)==NOT_OPENED && (uint32_t)ime_close()==NOT_OPENED);
    text_state=0;
}

int main(void) {
    void *probe=mmap((void *)0x280000000ull,0x4000,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANON,-1,0);
    if (probe!=MAP_FAILED) { high_range=(uintptr_t)probe>>32==2; munmap(probe,0x4000); }
    ime_open=(int32_t (ABI *)(const Param *,const void *))runtime_ime_resolve("sceImeOpen");
    ime_close=(int32_t (ABI *)(void))runtime_ime_resolve("sceImeClose");
    ime_update=(int32_t (ABI *)(uintptr_t))runtime_ime_resolve("sceImeUpdate");
    assert(ime_open && ime_close && ime_update);
    assert((uint32_t)ime_update((uintptr_t)handler)==NOT_OPENED && (uint32_t)ime_close()==NOT_OPENED);

    /* Without initial text; nothing happens while the player types. */
    open_with("",MAX); open_event(); step(); step(); assert(game.events==1);
    confirm("","Alma","Alma"); closed();
    /* With initial text, and the same text confirmed. */
    open_with("Old",MAX); open_event(); confirm("Old","Newer","Newer"); closed();
    open_with("Same",MAX); open_event(); confirm("Same","Same","Same"); closed();
    /* An empty text confirmed. */
    open_with("Old",MAX); open_event(); confirm("Old","",""); closed();
    open_with("",MAX); open_event(); confirm("","",""); closed();
    /* The maximum length cuts the text; nothing is written behind the buffer. */
    open_with("",4); open_event(); confirm("","Abcdefg","Abcd"); closed();
    open_with("Full",4); open_event(); confirm("Full","Next one","Next"); guards(); closed();
    {
        Param bad=param;
        bad.max_length=0; assert((uint32_t)ime_open(&bad,NULL)==0x80bc0016);
        bad.max_length=2049; assert((uint32_t)ime_open(&bad,NULL)==0x80bc0016);
    }
    /* Cancel: PressClose alone, the text stays. */
    open_with("Old",MAX); open_event(); text_state=2; step();
    assert(game.cancelled && !game.entered && !game.updates && is(buffer,"Old"));
    step(); assert(game.events==2); closed();
    /* The answer is there before the first update: Open still comes alone. */
    text_state=1; answer_text="Q"; open_with("",MAX); open_event(); assert(!game.updates); confirm("","Q","Q"); closed();
    /* The answer is there at once (BB_IME_TEXT and the like). */
    immediate=1; answer_text="Now"; open_with("",MAX); immediate=0; open_event(); confirm("","Now","Now"); closed();
    /* The game closes in the middle of the letters, from outside and from inside its handler; then a second opening. */
    for (int inside=0;inside<2;++inside) {
        open_with("",MAX); open_event(); game.close_after=inside ? 2 : 0;
        text_state=1; answer_text="Abcd"; step(); step();
        assert(game.updates==2 && is(buffer,"Ab"));
        if (!inside) assert(ime_close()==0);
        const int events=game.events;
        assert((uint32_t)ime_update(param.handler)==NOT_OPENED && game.events==events && !game.entered);
        assert(is(buffer,"Ab"));
        text_state=0;
        open_with("Ab",MAX); open_event(); step(); assert(game.events==1); /* nothing left over from before */
        confirm("Ab","Zed","Zed"); closed();
    }
    printf("PASS: IME: one event for each update, letters in order, Enter alone (high text range %s%s)\n",
           high_range ? "available" : "not available here",getenv("BB_IME_LOW") ? ", BB_IME_LOW" : "");
    return 0;
}

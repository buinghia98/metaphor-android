/* The system dialogs. Nothing is drawn here: a dialog runs the PS4's states (none, initialized, running,
 * finished), is running at the first status query after it opens and finished at the next, with the
 * answer of the button that has the focus (never one that deletes). Dialogs without buttons (progress
 * bars, "please wait") stay running until the game closes them. States, errors and layouts follow
 * shadPS4 (system/{commondialog,msgdialog}, save_data/dialog, signin_dialog, ime/error_dialog,
 * playgo/playgo_dialog; GPL-2.0-or-later).
 * The messages Metaphor can open (save: no space or damaged; error code; store; sign-in) have nothing to choose, but the
 * player has to read them: with BB_DIALOG_FILE set (the app, tools/mt/app MtAsk) the app's own window shows them and the
 * dialog stays running until it is closed there. BB_SYSTEM_DIALOGS=0: answered unseen, as without the app. */
#define _GNU_SOURCE
#include "runtime.h"
#include "runtime_mt.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <time.h>
#include <unistd.h>
#endif

#define NOT_SYSTEM_INITIALIZED ((int32_t)0x80b80001)
#define ALREADY_SYSTEM_INITIALIZED ((int32_t)0x80b80002)
#define NOT_INITIALIZED ((int32_t)0x80b80003)
#define ALREADY_INITIALIZED ((int32_t)0x80b80004)
#define NOT_FINISHED ((int32_t)0x80b80005)
#define INVALID_STATE ((int32_t)0x80b80006)
#define DIALOG_BUSY ((int32_t)0x80b80008)
#define NOT_RUNNING ((int32_t)0x80b8000b)
#define ARG_NULL ((int32_t)0x80b8000d)

enum { NONE, INITIALIZED, RUNNING, FINISHED };
enum { RESULT_OK, RESULT_CANCELED };
enum { MSG, SAVE, PROFILE, COMMERCE, SIGNIN, ERROR, PLAYGO, DIALOGS };

/* common: needs sceCommonDialogInitialize and takes the one common dialog slot (as in shadPS4). */
typedef struct {
    const char *name; int common;
    int status, hold, polls;
    uint32_t mode, result, button;
    void *user_data;
    const char *ask; /* what the app's window is to show; NULL: nothing, or already done */
    uint64_t value;
} Dialog;
static Dialog dialogs[DIALOGS]={{.name="MsgDialog",.common=1},{.name="SaveDataDialog",.common=1},
    {.name="NpProfileDialog"},{.name="NpCommerceDialog"},{.name="SigninDialog"},{.name="ErrorDialog"},
    {.name="PlayGoDialog"}};
static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;
static int system_initialized, used;

static ABI int32_t common_initialize(void) {
    pthread_mutex_lock(&lock);
    int32_t result=system_initialized ? ALREADY_SYSTEM_INITIALIZED : 0;
    system_initialized=1;
    pthread_mutex_unlock(&lock);
    return result;
}
static ABI int32_t common_is_used(void) { return used; }

static int32_t dialog_initialize(int i) {
    Dialog *d=&dialogs[i];
    int32_t result=0;
    pthread_mutex_lock(&lock);
    if (d->common && !system_initialized) result=NOT_SYSTEM_INITIALIZED;
    else if (d->status!=NONE) result=ALREADY_INITIALIZED;
    else if (d->common && used) result=DIALOG_BUSY;
    else { d->status=INITIALIZED; if (d->common) used=1; }
    pthread_mutex_unlock(&lock);
    return result;
}
/* Opens with the answer it will have; hold: stays running until closed. */
static int32_t dialog_open(int i, int hold, uint32_t mode, uint32_t result, uint32_t button, void *user_data) {
    Dialog *d=&dialogs[i];
    pthread_mutex_lock(&lock);
    if (d->status!=INITIALIZED && d->status!=FINISHED) { pthread_mutex_unlock(&lock); return INVALID_STATE; }
    d->status=RUNNING; d->hold=hold; d->polls=0;
    d->mode=mode; d->result=result; d->button=button; d->user_data=user_data; d->ask=NULL;
    pthread_mutex_unlock(&lock);
    printf("Runtime: %s opened (mode %u; %s)\n",d->name,mode,
           hold ? "runs until the game closes it" : result==RESULT_OK ? "answered with the focused button" : "cancelled");
    return 0;
}
/* ---- the app's window ----
 * <file>: serial, kind and number, a line each. The app answers <file>.result with the serial and, while the window is
 * up, writes <file>.shown again and again. A window that is not (or no longer) reported for 5 s of the game's own
 * time counts as answered: an old or dead app must not hold the game. */
#ifndef _WIN32
static int asking=-1; /* the dialog whose request is out; others wait their turn */
static uint32_t serial;
static double silent, asked_at;
static const char *window_file(void) {
    const char *off=getenv("BB_SYSTEM_DIALOGS"), *path=getenv("BB_DIALOG_FILE");
    return path && path[0] && !(off && !strcmp(off,"0")) ? path : NULL;
}
static double seconds(void) {
    struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t);
    return t.tv_sec+t.tv_nsec*1e-9;
}
static void window_path(char *out, size_t size, const char *suffix) { snprintf(out,size,"%s%s",window_file(),suffix); }
static void window_end(int i) { /* lock held */
    if (asking!=i || !window_file()) return;
    static const char *const suffixes[]={"",".result",".shown"};
    char path[1100];
    for (int k=0;k<3;++k) { window_path(path,sizeof(path),suffixes[k]); unlink(path); }
    asking=-1;
}
static int window_request(int i) {
    char path[1100], temporary[1100];
    window_path(path,sizeof(path),".result"); unlink(path);
    window_path(path,sizeof(path),".shown"); unlink(path);
    window_path(temporary,sizeof(temporary),".tmp"); window_path(path,sizeof(path),"");
    FILE *f=fopen(temporary,"w");
    if (!f) return 0;
    if (!serial) serial=(uint32_t)getpid()*1000u; /* not an answer left by an earlier run */
    int ok=fprintf(f,"%u\n%s\n%llu\n",++serial,dialogs[i].ask,(unsigned long long)dialogs[i].value)>0;
    ok=!fclose(f) && ok;
    return ok && !rename(temporary,path);
}
static void window_poll(int i) { /* lock held, dialog running */
    Dialog *d=&dialogs[i];
    const double now=seconds();
    const char *end=NULL;
    if (asking<0) {
        if (window_request(i)) { asking=i; silent=0; asked_at=now; return; }
        end="the request could not be written";
    } else if (asking!=i) return;
    else {
        /* At most 0.1 s for each query: time in which the game was stopped does not count. */
        silent+=now-asked_at<0.1 ? now-asked_at : 0.1;
        asked_at=now;
        char path[1100];
        window_path(path,sizeof(path),".result");
        FILE *f=fopen(path,"r");
        unsigned got=0;
        if (f) { if (fscanf(f,"%u",&got)!=1) got=0; fclose(f); }
        window_path(path,sizeof(path),".shown");
        if (got==serial) end="closed by the player";
        else if (!unlink(path)) silent=0;
        else if (silent>5) end="the app shows no window: answered unseen";
    }
    if (!end) return;
    printf("Runtime: %s message: %s\n",d->name,end);
    window_end(i);
    d->ask=NULL;
    d->status=FINISHED;
}
/* The program waits for "finished" in loops without sleep (0x7e9800, 0x7e9a40): give the core back while the player reads.
 * A game that asks once a picture is not slowed. */
static void window_rest(void) {
    static __thread double last;
    const double now=seconds();
    if (now-last<0.002) usleep(5000);
    last=seconds();
}
static void dialog_ask(int i, const char *kind, uint64_t value) {
    if (!window_file()) return;
    pthread_mutex_lock(&lock);
    if (dialogs[i].status==RUNNING) { dialogs[i].ask=kind; dialogs[i].value=value; }
    pthread_mutex_unlock(&lock);
}
#else
static void window_end(int i) { (void)i; }
static void window_poll(int i) { (void)i; }
static void window_rest(void) {}
static void dialog_ask(int i, const char *kind, uint64_t value) { (void)i; (void)kind; (void)value; }
#endif
static int32_t dialog_status(int i, int update) {
    Dialog *d=&dialogs[i];
    pthread_mutex_lock(&lock);
    if (update && d->status==RUNNING && !d->hold) {
        if (d->ask) window_poll(i);
        else if (d->polls++) d->status=FINISHED;
    }
    int32_t status=d->status;
    int rest=update && status==RUNNING && d->ask;
    pthread_mutex_unlock(&lock);
    if (rest) window_rest();
    return status;
}
static int32_t dialog_close(int i) {
    Dialog *d=&dialogs[i];
    pthread_mutex_lock(&lock);
    int32_t result=d->status==RUNNING ? 0 : NOT_RUNNING;
    if (!result) {
        d->status=FINISHED;
        /* A dialog without buttons closed by the game ends normally; a question is left unanswered. */
        if (!d->hold) d->result=RESULT_CANCELED;
        d->button=0;
        d->ask=NULL;
        window_end(i);
    }
    pthread_mutex_unlock(&lock);
    return result;
}
static int32_t dialog_terminate(int i) {
    Dialog *d=&dialogs[i];
    pthread_mutex_lock(&lock);
    int32_t result=d->status==NONE ? NOT_INITIALIZED : 0;
    if (!result) { d->status=NONE; d->ask=NULL; window_end(i); if (d->common) used=0; }
    pthread_mutex_unlock(&lock);
    return result;
}
#define DIALOG(tag,i) \
    static ABI int32_t tag##_initialize(void) { return dialog_initialize(i); } \
    static ABI int32_t tag##_update(void) { return dialog_status(i,1); } \
    static ABI int32_t tag##_get_status(void) { return dialog_status(i,0); } \
    static ABI int32_t tag##_close(void) { return dialog_close(i); } \
    static ABI int32_t tag##_terminate(void) { return dialog_terminate(i); }
DIALOG(msg,MSG) DIALOG(save,SAVE) DIALOG(profile,PROFILE) DIALOG(commerce,COMMERCE)
DIALOG(signin,SIGNIN) DIALOG(error,ERROR) DIALOG(playgo,PLAYGO)

static uint32_t read32(const unsigned char *p, size_t at) { uint32_t v; memcpy(&v,p+at,4); return v; }
static const unsigned char *pointer(const unsigned char *p, size_t at) { const unsigned char *v; memcpy(&v,p+at,8); return v; }

/* ---- MsgDialog: param mode +0x38, user message +0x40 (button type first) ---- */
static ABI int32_t msg_open(const unsigned char *param) {
    if (!param) return dialogs[MSG].status==NONE ? INVALID_STATE : ARG_NULL;
    const uint32_t mode=read32(param,0x38);
    int hold=mode==2; /* progress bar */
    uint32_t result=RESULT_OK, button=1;
    const unsigned char *user=pointer(param,0x40);
    if (mode==1 && user) {
        const uint32_t type=read32(user,0);
        if (type==2 || type==5 || type==6) hold=1; /* no buttons, wait, wait with cancel */
        else if (type==7) button=2;                 /* yes/no with the focus on no */
        else if (type==8) { result=RESULT_CANCELED; button=0; } /* focus on cancel */
    }
    return dialog_open(MSG,hold,mode,result,button,NULL);
}
typedef struct { uint32_t mode, result, button; uint8_t reserved[32]; } MsgResult;
static ABI int32_t msg_result(MsgResult *out) {
    if (dialogs[MSG].status!=FINISHED) return NOT_FINISHED;
    if (!out) return ARG_NULL;
    memset(out,0,sizeof(*out));
    out->mode=dialogs[MSG].mode; out->result=dialogs[MSG].result; out->button=dialogs[MSG].button;
    return 0;
}
static ABI int32_t msg_progress(int32_t target, uint32_t value) {
    (void)target; (void)value;
    return dialogs[MSG].status==RUNNING ? 0 : NOT_RUNNING;
}
static ABI int32_t msg_progress_message(int32_t target, const char *text) {
    (void)target; (void)text;
    return dialogs[MSG].status==RUNNING ? 0 : NOT_RUNNING;
}
/* ---- SaveDataDialog: mode +0x34, operation +0x38, user +0x50, system +0x58, user data +0x70 ---- */
static ABI int32_t save_open(const unsigned char *param) {
    if (!param) return dialogs[SAVE].status==NONE ? INVALID_STATE : ARG_NULL;
    const uint32_t mode=read32(param,0x34), operation=read32(param,0x38);
    int hold=mode==5; /* progress bar */
    uint32_t result=RESULT_OK, button=1;
    const unsigned char *user=pointer(param,0x50), *system=pointer(param,0x58);
    int question=0;
    if (mode==1) { result=RESULT_CANCELED; button=0; } /* a list of saves: nobody to choose one */
    else if (mode==2 && user) {
        const uint32_t type=read32(user,0); /* OK, yes/no, none, OK/cancel */
        if (type==2) hold=1;
        question=type==1 || type==3;
    } else if (mode==3 && system) {
        const uint32_t type=read32(system,0);
        if (type==5) hold=1;              /* progress */
        question=type==2 || type==3;      /* confirm, overwrite */
    }
    if (question && operation==3) { button=2; } /* delete: never confirmed unseen */
    const int32_t opened=dialog_open(SAVE,hold,mode,result,button,(void *)pointer(param,0x70));
    /* The system messages the program opens: {type, pad, blocks of 32 KiB that are missing}. */
    if (!opened && mode==3 && system) {
        const uint32_t type=read32(system,0);
        uint64_t blocks; memcpy(&blocks,system+8,8);
        if (type==4) dialog_ask(SAVE,"save-space",blocks);
        else if (type==8) dialog_ask(SAVE,"save-space-continue",blocks);
        else if (type==6) dialog_ask(SAVE,"save-damaged",0);
    }
    return opened;
}
typedef struct { uint32_t mode, result, button, pad; void *dir, *param, *user_data; uint8_t reserved[32]; } SaveResult;
_Static_assert(sizeof(SaveResult)==72,"OrbisSaveDataDialogResult layout");
static ABI int32_t save_result(SaveResult *out) {
    if (dialogs[SAVE].status!=FINISHED) return NOT_FINISHED;
    if (!out) return ARG_NULL;
    /* dir and param are the game's buffers: left as they are, no save was chosen. */
    out->mode=dialogs[SAVE].mode; out->result=dialogs[SAVE].result; out->button=dialogs[SAVE].button;
    out->user_data=dialogs[SAVE].user_data;
    return 0;
}
static ABI int32_t save_progress(int32_t target, uint32_t value) {
    (void)target; (void)value;
    return dialogs[SAVE].status==RUNNING ? 0 : NOT_RUNNING;
}
static ABI int32_t save_ready(void) { return 1; }
/* ---- PSN dialogs, offline and signed out: the player backs out ---- */
static ABI int32_t profile_open(const void *param) { (void)param; return dialog_open(PROFILE,0,0,RESULT_CANCELED,0,NULL); }
static ABI int32_t commerce_open(const void *param) {
    (void)param;
    const int32_t opened=dialog_open(COMMERCE,0,0,RESULT_CANCELED,0,NULL);
    if (!opened) dialog_ask(COMMERCE,"store",0);
    return opened;
}
static ABI int32_t signin_open(const void *param) {
    if (!param) return ARG_NULL;
    const int32_t opened=dialog_open(SIGNIN,0,0,RESULT_CANCELED,0,NULL);
    if (!opened) dialog_ask(SIGNIN,"sign-in",0);
    return opened;
}
static ABI int32_t profile_result(void *out) {
    if (!out) return ARG_NULL;
    memset(out,0,4);
    return 0;
}
static ABI int32_t signin_result(uint32_t *out) {
    if (dialogs[SIGNIN].status!=FINISHED) return NOT_FINISHED;
    if (!out) return ARG_NULL;
    *out=dialogs[SIGNIN].result;
    return 0;
}
/* ---- ErrorDialog: {size, error code, user} ---- */
static ABI int32_t error_open(const uint32_t *param) {
    if (!param) return ARG_NULL;
    printf("Runtime: the game reports error %#x\n",param[1]);
    const int32_t opened=dialog_open(ERROR,0,0,RESULT_OK,1,NULL);
    if (!opened) dialog_ask(ERROR,"error",param[1]);
    return opened;
}
/* ---- PlayGoDialog: everything is installed, it has nothing to wait for ---- */
static ABI int32_t playgo_open(const void *param) {
    if (!param) return ARG_NULL;
    return dialog_open(PLAYGO,0,0,RESULT_OK,1,NULL);
}

#define STATES(prefix,tag) \
    {prefix "Initialize",tag##_initialize}, {prefix "UpdateStatus",tag##_update}, \
    {prefix "GetStatus",tag##_get_status}, {prefix "Close",tag##_close}, {prefix "Terminate",tag##_terminate}
static const RuntimeExport exports[]={
    {"sceCommonDialogInitialize",common_initialize}, {"sceCommonDialogIsUsed",common_is_used},
    STATES("sceMsgDialog",msg), {"sceMsgDialogOpen",msg_open}, {"sceMsgDialogGetResult",msg_result},
    {"sceMsgDialogProgressBarInc",msg_progress}, {"sceMsgDialogProgressBarSetValue",msg_progress},
    {"sceMsgDialogProgressBarSetMsg",msg_progress_message},
    STATES("sceSaveDataDialog",save), {"sceSaveDataDialogOpen",save_open},
    {"sceSaveDataDialogGetResult",save_result}, {"sceSaveDataDialogProgressBarInc",save_progress},
    {"sceSaveDataDialogProgressBarSetValue",save_progress}, {"sceSaveDataDialogIsReadyToDisplay",save_ready},
    STATES("sceNpProfileDialog",profile), {"sceNpProfileDialogOpen",profile_open},
    {"sceNpProfileDialogGetResult",profile_result},
    STATES("sceNpCommerceDialog",commerce), {"sceNpCommerceDialogOpen",commerce_open},
    STATES("sceSigninDialog",signin), {"sceSigninDialogOpen",signin_open},
    {"sceSigninDialogGetResult",signin_result},
    STATES("sceErrorDialog",error), {"sceErrorDialogOpen",error_open},
    STATES("scePlayGoDialog",playgo), {"scePlayGoDialogOpen",playgo_open},
};
uintptr_t runtime_dialogs_resolve(const char *name) { return RUNTIME_LOOKUP(exports,name); }

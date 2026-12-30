// SPDX-License-Identifier: GPL-3.0-or-later
/* Stops the game's process and lets it go on, and keeps the game's clock still meanwhile (src/runtime_pause.h).
 *
 * The time of a pause is taken once every thread of the game has stopped, and the page is written before it goes on, so
 * the game never sees a clock that jumps or runs back. One caller at a time (GamePauser.java). Plain C, also built by
 * tests/test_pause_clock.c on the computer. */
#define _GNU_SOURCE
#include "runtime_pause.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

typedef struct { uint64_t ns, wall_ns, ticks; } Clocks;
typedef struct {
    RuntimePausePage *page;
    int stopped;
    Clocks at;
} BbPause;

static uint64_t clock_ns(clockid_t id) {
    struct timespec t;
    clock_gettime(id, &t);
    return (uint64_t)t.tv_sec * 1000000000 + (uint64_t)t.tv_nsec;
}
static Clocks clocks(void) {
    Clocks c;
    c.ns = clock_ns(CLOCK_MONOTONIC);
#ifdef __linux__
    c.wall_ns = clock_ns(CLOCK_BOOTTIME);
#else
    c.wall_ns = c.ns;
#endif
#ifdef __aarch64__
    __asm__ volatile("isb\n mrs %0, cntvct_el0" : "=r"(c.ticks));
#else
    c.ticks = 0;
#endif
    return c;
}

/* A new page for a new game. A new file each time: an older game that is still ending keeps its own. */
BbPause *bb_pause_new(const char *path) {
    unlink(path);
    const int fd = open(path, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0) return NULL;
    void *page = MAP_FAILED;
    if (!ftruncate(fd, RUNTIME_PAUSE_BYTES)) page = mmap(NULL, RUNTIME_PAUSE_BYTES, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    BbPause *p = page == MAP_FAILED ? NULL : calloc(1, sizeof *p);
    if (!p) { if (page != MAP_FAILED) munmap(page, RUNTIME_PAUSE_BYTES); return NULL; }
    p->page = page;
    p->page->magic = RUNTIME_PAUSE_MAGIC;
    return p;
}
void bb_pause_free(BbPause *p) {
    if (!p) return;
    munmap(p->page, RUNTIME_PAUSE_BYTES);
    free(p);
}
/* Whether the game is in the middle of writing a save. */
int bb_pause_saving(const BbPause *p) { return __atomic_load_n(&p->page->saving, __ATOMIC_SEQ_CST) > 0; }

/* Whether no thread of the process can run a step more of its program: stopped, gone, or in the kernel in a wait that
 * nothing interrupts, from which it goes straight to its stop. */
static int all_stopped(int pid) {
#ifdef __linux__
    char path[64], text[512];
    snprintf(path, sizeof path, "/proc/%d/task", pid);
    DIR *tasks = opendir(path);
    if (!tasks) return 1; /* gone */
    int all = 1;
    for (struct dirent *e; all && (e = readdir(tasks));) {
        if (e->d_name[0] == '.') continue;
        snprintf(path, sizeof path, "/proc/%d/task/%.20s/stat", pid, e->d_name);
        const int fd = open(path, O_RDONLY | O_CLOEXEC);
        if (fd < 0) continue;
        const ssize_t n = read(fd, text, sizeof text - 1);
        close(fd);
        if (n <= 0) continue;
        text[n] = 0;
        const char *name_end = strrchr(text, ')');
        all = name_end && name_end[1] == ' ' && strchr("TtZXxD", name_end[2]);
    }
    closedir(tasks);
    return all;
#else
    (void)pid;
    usleep(20000);
    return 1;
#endif
}

/* 1: the process stands still. 0: it does not exist, or was not stopped by this. */
int bb_pause_stop(BbPause *p, int pid) {
    if (p->stopped) return 1;
    if (pid <= 1 || kill(pid, SIGSTOP)) return 0;
    for (int i = 0; i < 100 && !all_stopped(pid); ++i) usleep(2000);
    p->at = clocks();
    p->stopped = 1;
    return 1;
}
void bb_pause_go(BbPause *p, int pid) {
    if (!p->stopped) return;
    const Clocks now = clocks();
    p->page->ns += now.ns - p->at.ns;
    p->page->wall_ns += now.wall_ns - p->at.wall_ns;
    p->page->ticks += now.ticks - p->at.ticks;
    p->page->count++;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    p->stopped = 0;
    if (pid > 1) kill(pid, SIGCONT);
}

#if defined(__ANDROID__) || defined(BB_PAUSE_JNI) /* the latter: tests/mt/pause */
#include <jni.h>
#define AT(handle) ((BbPause *)(uintptr_t)(handle))
JNIEXPORT jlong JNICALL Java_com_ducvd89_metaphor_GamePauser_nativeNew(JNIEnv *env, jclass cls, jstring jpath) {
    (void)cls;
    const char *path = (*env)->GetStringUTFChars(env, jpath, NULL);
    if (!path) return 0;
    BbPause *p = bb_pause_new(path);
    (*env)->ReleaseStringUTFChars(env, jpath, path);
    return (jlong)(uintptr_t)p;
}
JNIEXPORT void JNICALL Java_com_ducvd89_metaphor_GamePauser_nativeFree(JNIEnv *env, jclass cls, jlong h) {
    (void)env; (void)cls;
    bb_pause_free(AT(h));
}
JNIEXPORT jboolean JNICALL Java_com_ducvd89_metaphor_GamePauser_nativeSaving(JNIEnv *env, jclass cls, jlong h) {
    (void)env; (void)cls;
    return bb_pause_saving(AT(h)) ? JNI_TRUE : JNI_FALSE;
}
JNIEXPORT jboolean JNICALL Java_com_ducvd89_metaphor_GamePauser_nativeStop(JNIEnv *env, jclass cls, jlong h, jint pid) {
    (void)env; (void)cls;
    return bb_pause_stop(AT(h), pid) ? JNI_TRUE : JNI_FALSE;
}
JNIEXPORT void JNICALL Java_com_ducvd89_metaphor_GamePauser_nativeGo(JNIEnv *env, jclass cls, jlong h, jint pid) {
    (void)env; (void)cls;
    bb_pause_go(AT(h), pid);
}
#endif

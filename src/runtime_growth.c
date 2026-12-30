/* SPDX-License-Identifier: GPL-2.0-or-later
 * One line a minute with the sizes of what could grow over a session of many hours (docs/mt/memory.md): the process's
 * memory, its threads, mappings and open files, the guest threads' stacks, the logs and the files under the user folder.
 * The GPU library prints its own "Growth GPU:" line. BB_GROWTH_LOG=0 turns both off, BB_GROWTH_LOG_SEC sets the period. */
#define _GNU_SOURCE
#include "runtime.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <dirent.h>
#include <stdint.h>
#include <time.h>
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>

/* A "Name:   123 kB" line of /proc/self/status; -1 when there is none (not Linux). */
static long status_value(const char *text,const char *name) {
    const char *at=strstr(text,name);
    return at ? strtol(at+strlen(name),NULL,10) : -1;
}
static long count_entries(const char *path) {
    DIR *dir=opendir(path);
    if (!dir) return -1;
    long n=0;
    for (const struct dirent *e;(e=readdir(dir));) if (e->d_name[0]!='.') ++n;
    closedir(dir);
    return n;
}
#include "runtime_growth_maps.h"
static void folder_size(const char *path,int depth,unsigned long long *bytes,unsigned long *files) {
    DIR *dir=opendir(path);
    if (!dir) return;
    for (const struct dirent *e;(e=readdir(dir));) {
        if (!strcmp(e->d_name,".") || !strcmp(e->d_name,"..")) continue;
        char child[1024];
        struct stat st;
        if (snprintf(child,sizeof(child),"%s/%s",path,e->d_name)>=(int)sizeof(child) || lstat(child,&st)) continue;
        if (S_ISDIR(st.st_mode)) { if (depth>0) folder_size(child,depth-1,bytes,files); }
        else if (S_ISREG(st.st_mode)) { *bytes+=(unsigned long long)st.st_size; ++*files; }
    }
    closedir(dir);
}
static void print_line(const struct timespec *start) {
    char status[4096]={0};
    FILE *f=fopen("/proc/self/status","r");
    if (f) { const size_t n=fread(status,1,sizeof(status)-1,f); status[n]=0; fclose(f); }
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC,&now);
    RuntimeThreadStats t;
    runtime_thread_stats(&t);
    /* The run's log: the app says where it writes it; else it is stdout when that is a file. */
    struct stat st;
    long long log_bytes=-1;
    const char *log=getenv("BB_GAME_LOG");
    if (log && !stat(log,&st)) log_bytes=(long long)st.st_size;
    else if (!fstat(STDOUT_FILENO,&st) && S_ISREG(st.st_mode)) log_bytes=(long long)st.st_size;
    unsigned long long user_bytes=0;
    unsigned long user_files=0;
    const char *user=getenv("BB_GPU_USER_DIR");
    if (user) folder_size(user,3,&user_bytes,&user_files);
    MapKinds maps={0};
    f=fopen("/proc/self/maps","r");
    if (f) { count_maps(f,&maps); fclose(f); }
    printf("Growth: after %ld min: RSS %ld MiB (peak %ld), swapped %ld MiB, virtual %ld MiB; %ld threads, %ld mappings, "
           "%ld open files; guest threads %zu created, %zu ended, %zu with stacks still held, stacks %zu mapped, "
           "%zu used again, %zu free (%zu KiB); log %lld KiB, user folder %llu KiB in %lu files\n",
           (long)((now.tv_sec-start->tv_sec)/60),
           status_value(status,"VmRSS:")/1024,status_value(status,"VmHWM:")/1024,status_value(status,"VmSwap:")/1024,
           status_value(status,"VmSize:")/1024,status_value(status,"Threads:"),f ? maps.all : -1L,
           count_entries("/proc/self/fd"),t.created,t.exited,t.unreclaimed,t.stacks_made,t.stacks_reused,t.stacks_free,
           t.stacks_free_bytes/1024,log_bytes<0 ? -1 : log_bytes/1024,user_bytes/1024,user_files);
    /* Which of them grow: pieces of the game's memory cut by page protection, or new mappings. */
    if (f) printf("Growth mappings: game memory %ld writable, %ld read-only, %ld closed; chip (kgsl, dma-buf) %ld, %ld KiB; "
                  "malloc %ld; other nameless %ld, %ld closed; the rest %ld\n",
                  maps.game_rw,maps.game_ro,maps.game_none,maps.chip,maps.chip_kib,maps.heap,maps.nameless,maps.guard,maps.rest);
    fflush(stdout);
}
static void *watch(void *seconds) {
    struct timespec start;
    clock_gettime(CLOCK_MONOTONIC,&start);
    for (;;) {
        sleep((unsigned)(uintptr_t)seconds);
        print_line(&start);
    }
    return NULL;
}
void runtime_growth_start(void) {
    const char *on=getenv("BB_GROWTH_LOG"), *every=getenv("BB_GROWTH_LOG_SEC");
    if (on && !strcmp(on,"0")) return;
    long seconds=every && *every ? strtol(every,NULL,10) : 60;
    if (seconds<1) seconds=1;
    pthread_t thread;
    if (!pthread_create(&thread,NULL,watch,(void *)(uintptr_t)seconds)) pthread_detach(thread);
}
#else
void runtime_growth_start(void) {}
#endif

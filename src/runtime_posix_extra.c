/* The rest of what Metaphor's program, libc.prx and libSceFios2.prx take from libkernel and
 * libScePosix: scheduling, cancellation, thread names, POSIX rwlocks, files by name, and the answers
 * of a base console to questions about developer tools. */
#define _GNU_SOURCE
#include "runtime.h"
#include "guest_cpu.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <errno.h>
#include <sys/stat.h>
#include <sys/time.h>
#define ERR(n) ((int32_t)(UINT32_C(0x80020000)|(n)))
#define PRIO_HIGHEST 256 /* smaller numbers are higher priorities */
#define PRIO_LOWEST 767

/* ---- scheduling (recorded, not applied to the host) and names ---- */
static ABI int32_t priority_max(int policy) {
    if (policy!=1 && policy!=3) { *runtime_errno()=22; return -1; } /* FIFO, round robin */
    return PRIO_HIGHEST;
}
static ABI int32_t priority_min(int policy) {
    if (policy!=1 && policy!=3) { *runtime_errno()=22; return -1; }
    return PRIO_LOWEST;
}
static ABI int32_t get_schedparam(void *thread,int32_t *policy,int32_t *priority) {
    if (!policy || !priority) return 22;
    return runtime_thread_sched(thread,policy,priority,0);
}
static ABI int32_t set_schedparam(void *thread,int32_t policy,const int32_t *priority) {
    if (!priority || policy<1 || policy>3) return 22;
    int32_t prio=*priority;
    return runtime_thread_sched(thread,&policy,&prio,1);
}
static ABI int32_t cancel(void *thread) { return runtime_thread_cancel(thread); }
static ABI int32_t get_name(void *thread,char *name) {
    if (!name) return ERR(22);
    const int e=runtime_thread_name(thread,name);
    return e ? ERR(e) : 0;
}
static ABI int32_t mutexattr_protocol(void **attr,int protocol) {
    int32_t (ABI *set)(void **,int)=(void *)runtime_mutex_resolve("1FGvU0i9saQ#p#J");
    const int32_t r=set(attr,protocol);
    return r ? r&0xffff : 0;
}
/* POSIX rwlocks: the sce ones, with a plain errno as the answer. */
static int32_t rwlock(const char *nid,void **handle) {
    int32_t (ABI *call)(void **)=(void *)runtime_rwlock_resolve(nid);
    const int32_t r=call(handle);
    return r ? r&0xffff : 0;
}
static ABI int32_t rdlock(void **l) { return rwlock("Ox9i0c7L5w0#p#J",l); }
static ABI int32_t wrlock(void **l) { return rwlock("mqdNorrB+gI#p#J",l); }
static ABI int32_t unlock(void **l) { return rwlock("+L98PIbGttk#p#J",l); }

/* ---- files ---- */
static int32_t host_path(const char *guest,char *out,size_t size) {
    if (!guest) return ERR(14);
    if (runtime_file_read_only(guest)) return ERR(30); /* EROFS: the game's files, read-only save mounts */
    const int e=runtime_file_translate(guest,out,size);
    return e ? ERR(runtime_guest_errno(e)) : 0;
}
static ABI int32_t kernel_chmod(const char *path,uint32_t mode) {
    char host[1024];
    const int32_t r=host_path(path,host,sizeof(host));
    if (r) return r;
    /* The owner keeps read and write, as shadPS4: the runtime must reach the file again. */
    return chmod(host,(mode&07777)|0600) ? ERR(runtime_guest_errno(errno)) : 0;
}
typedef struct { int64_t sec, usec; } GuestTimeval;
static ABI int32_t kernel_utimes(const char *path,const GuestTimeval *times) {
    char host[1024];
    const int32_t r=host_path(path,host,sizeof(host));
    if (r) return r;
    struct timeval t[2];
    for (int i=0;i<2 && times;++i) { t[i].tv_sec=(time_t)times[i].sec; t[i].tv_usec=(int)times[i].usec; }
    return utimes(host,times ? t : NULL) ? ERR(runtime_guest_errno(errno)) : 0;
}
static ABI int64_t kernel_getdents(int fd,char *buffer,uint64_t size) {
    const int64_t r=runtime_file_getdents(fd,buffer,size,NULL);
    return r<0 ? ERR(runtime_guest_errno((int)-r)) : r;
}

/* ---- the console and its process ---- */
static ABI int32_t is_neo_mode(void) { return 0; } /* base PS4, as gpu/shim */
static ABI int32_t no(void) { return 0; }          /* no address sanitizer, not a signal frame */
static ABI void *no_replacement(void) { return NULL; }
static ABI int32_t lock_memory(const void *address,uint64_t length) {
    if (!address || !length || (uintptr_t)address+length<(uintptr_t)address) return ERR(22);
    return 0; /* nothing to pin: guest memory is not paged by the runtime (as shadPS4) */
}
/* libc asks for a region of the system's own heap; none is given (both words 0, which libc takes as
 * "there is none"). A guess: what the console answers for an application is not known. */
static ABI int32_t internal_segment(uint64_t out[2]) {
    if (!out) return ERR(14);
    out[0]=out[1]=0; return 0;
}
/* libc's heap tracing: the two tables it fills (layout from shadPS4's libc_internal_memory.cpp). */
typedef struct { uint64_t size; uint32_t flag, segment_info; uint64_t *id_mask, *tables; } HeapTraceInfo;
static uint64_t heap_id_mask, heap_tables[64];
static ABI void heap_trace_info(HeapTraceInfo *info) {
    if (!info) return;
    info->segment_info=0; info->id_mask=&heap_id_mask; info->tables=heap_tables;
}
static ABI int32_t load_module_internal(uint32_t id,uint64_t argc,const void *argv,uint64_t unknown,int32_t *result) {
    (void)id; (void)argc; (void)argv;
    if (unknown) return (int32_t)0x805A1000; /* invalid value */
    if (result) *result=0;
    return 0; /* the libraries' functions are answered by the runtime */
}
/* libkernel calls libc's destructors of thread_local objects when a thread ends. */
static uintptr_t thread_dtors, atexit_count, atexit_report;
static ABI void set_thread_dtors(uintptr_t f) { thread_dtors=f; }
static ABI void set_atexit_count(uintptr_t f) { atexit_count=f; }   /* only for unloading a module */
static ABI void set_atexit_report(uintptr_t f) { atexit_report=f; } /* (never done here) */
void runtime_thread_dtors(void) { if (thread_dtors) guest_cpu_call(thread_dtors,0,NULL); }
static ABI void cxa_thread_finalize(void *info) { (void)info; } /* only when a module is unloaded */

static const RuntimeExport exports[]={
    {"sched_get_priority_max",priority_max}, {"sched_get_priority_min",priority_min},
    {"pthread_getschedparam",get_schedparam}, {"pthread_setschedparam",set_schedparam},
    {"pthread_cancel",cancel}, {"scePthreadGetname",get_name},
    {"pthread_mutexattr_setprotocol",mutexattr_protocol},
    {"pthread_rwlock_rdlock",rdlock}, {"pthread_rwlock_wrlock",wrlock}, {"pthread_rwlock_unlock",unlock},
    {"sceKernelChmod",kernel_chmod}, {"sceKernelUtimes",kernel_utimes}, {"sceKernelGetdents",kernel_getdents},
    {"sceKernelIsNeoMode",is_neo_mode}, {"sceKernelIsAddressSanitizerEnabled",no}, {"_is_signal_return",no},
    {"sceKernelGetSanitizerMallocReplaceExternal",no_replacement},
    {"sceKernelGetSanitizerNewReplaceExternal",no_replacement},
    {"sceKernelMlock",lock_memory}, {"sceKernelInternalMemoryGetModuleSegmentInfo",internal_segment},
    {"sceLibcHeapGetTraceInfo",heap_trace_info}, {"sceSysmoduleLoadModuleInternalWithArg",load_module_internal},
    {"_sceKernelSetThreadDtors",set_thread_dtors}, {"_sceKernelSetThreadAtexitCount",set_atexit_count},
    {"_sceKernelSetThreadAtexitReport",set_atexit_report}, {"__pthread_cxa_finalize",cxa_thread_finalize},
};
uintptr_t runtime_posix_extra_resolve(const char *nid) { return RUNTIME_LOOKUP(exports,nid); }
/* Data the modules import. */
uintptr_t runtime_posix_extra_data(const char *nid) {
    static const char *progname="eboot.bin";
    const char *symbol=runtime_symbol(nid);
    return symbol && !strcmp(symbol,"__progname") ? (uintptr_t)&progname : 0;
}
#else
uintptr_t runtime_posix_extra_resolve(const char *nid) { (void)nid; return 0; }
uintptr_t runtime_posix_extra_data(const char *nid) { (void)nid; return 0; }
void runtime_thread_dtors(void) {}
#endif

/* File calls of libkernel that runtime_file.c does not have (libc.prx imports them), and the module
 * loader call of libSceFios2.prx. */
#define _GNU_SOURCE
#include "runtime.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#define ERR(n) ((int32_t)(UINT32_C(0x80020000)|(n)))

typedef struct { int64_t sec, usec; } GuestTimeval;

static int32_t fail(int host_errno) { return ERR(runtime_guest_errno(host_errno)); }
/* The game's own files are read-only (as in runtime_file.c). */
static int writable_path(const char *guest,char *out,size_t size) {
    if (!guest || !*guest) return ENOENT;
    if (guest[0]!='/' || !strncmp(guest,"/app0/",6) || !strncmp(guest,"/hostapp/",9)) return EROFS;
    return runtime_file_translate(guest,out,size);
}
static ABI int32_t kernel_getdents(int fd,char *buffer,uint64_t size) {
    const int64_t r=runtime_file_getdents(fd,buffer,size,NULL);
    return r<0 ? fail((int)-r) : (int32_t)r;
}
static ABI int32_t kernel_chmod(const char *guest,uint16_t mode) {
    char path[1024];
    int e=writable_path(guest,path,sizeof(path));
    if (e) return fail(e);
    return chmod(path,mode&0777) ? fail(errno) : 0;
}
static ABI int32_t kernel_utimes(const char *guest,const GuestTimeval *times) {
    char path[1024];
    int e=writable_path(guest,path,sizeof(path));
    if (e) return fail(e);
    struct timeval host[2];
    for (int i=0;times && i<2;++i) { host[i].tv_sec=(time_t)times[i].sec; host[i].tv_usec=(int)times[i].usec; }
    return utimes(path,times ? host : NULL) ? fail(errno) : 0;
}
/* Fios2 loads libSceDiscMap with this; the runtime is that module. */
static ABI int32_t load_module_internal(uint32_t id,uint64_t args,const void *argp,uint32_t flags,int32_t *result) {
    (void)args; (void)argp; (void)flags;
    printf("Runtime: internal system module 0x%x loaded (host implementation)\n",id);
    if (result) *result=0;
    return 0;
}

static const RuntimeExport exports[]={
    {"sceKernelGetdents",kernel_getdents}, {"sceKernelChmod",kernel_chmod}, {"sceKernelUtimes",kernel_utimes},
    {"sceSysmoduleLoadModuleInternalWithArg",load_module_internal},
};
uintptr_t runtime_io_resolve(const char *name) { return RUNTIME_LOOKUP(exports,name); }

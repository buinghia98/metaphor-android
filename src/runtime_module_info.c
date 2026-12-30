/* What the loaded program says about its own modules: for the C++ exception unwinder in libc.prx
 * (sceKernelGetModuleInfoForUnwind gives it the module's .eh_frame), for libc's thread destructors
 * and for dladdr-like lookups. Structure layouts and error codes follow shadPS4's
 * core/libraries/kernel/process.cpp (Copyright shadPS4 Emulator Project, GPL-2.0-or-later).
 * probe.c reports the modules and segments; where each .eh_frame_hdr lies comes from the translated
 * program's table bbr_eh_frame_hdr (tools/recomp). */
#define _GNU_SOURCE
#include "runtime.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <dlfcn.h>
#define ERR(n) ((int32_t)(UINT32_C(0x80020000)|(n)))
#define MODULES 16
#define SEGMENTS 4
typedef struct { uint64_t address; uint32_t size; int32_t prot; } GuestSegment;
typedef struct {
    uint64_t st_size;
    char name[256];
    uint64_t eh_frame_hdr, eh_frame, eh_frame_size, seg0_address, seg0_size;
} InfoForUnwind;
_Static_assert(sizeof(InfoForUnwind)==0x130,"OrbisModuleInfoForUnwind");
typedef struct {
    uint64_t st_size;
    char name[256];
    int32_t id;
    uint32_t tls_index;
    uint64_t tls_init_address;
    uint32_t tls_init_size, tls_size, tls_offset, tls_align;
    uint64_t init, fini, reserved1, reserved2, eh_frame_hdr, eh_frame;
    uint32_t eh_frame_hdr_size, eh_frame_size;
    GuestSegment segments[SEGMENTS];
    uint32_t segment_count, ref_count;
} InfoEx;
_Static_assert(sizeof(InfoEx)==0x1a8,"OrbisKernelModuleInfoEx");
typedef struct {
    uint64_t base, size, hdr, eh_frame, eh_frame_size;
    GuestSegment segments[SEGMENTS];
    uint32_t segment_count;
    int dtors;
} Module;
static Module modules[MODULES];
static int module_count;

/* A module of [base, base+size); hdr: its .eh_frame_hdr, 0 when unknown. In link order, eboot first. */
void runtime_module_add(uint64_t base,uint64_t size,uint64_t hdr) {
    if (module_count==MODULES || !size) return;
    modules[module_count++]=(Module){.base=base,.size=size,.hdr=hdr};
}
/* flags: ELF PF_X 1, PF_W 2, PF_R 4; reported as CPU protection bits (read 1, write 2, execute 4). */
void runtime_module_segment(uint64_t address,uint64_t size,uint64_t flags) {
    for (int i=0;i<module_count;++i) {
        Module *m=&modules[i];
        if (address<m->base || address-m->base>=m->size || m->segment_count==SEGMENTS) continue;
        const int32_t prot=((flags&4) ? 1 : 0)|((flags&2) ? 2 : 0)|((flags&1) ? 4 : 0);
        m->segments[m->segment_count++]=(GuestSegment){address,(uint32_t)size,prot};
    }
}
/* The length of the .eh_frame at `at`: its records up to the zero one, within `limit` bytes. */
uint64_t runtime_eh_frame_size(const unsigned char *at,uint64_t limit) {
    uint64_t used=0;
    while (used+4<=limit) {
        uint32_t length; memcpy(&length,at+used,4);
        if (!length) return used+4;
        if (length==0xffffffffu) { /* 64-bit record */
            uint64_t wide;
            if (used+12>limit) break;
            memcpy(&wide,at+used+4,8);
            if (wide>limit-used-12) break;
            used+=12+wide;
        } else {
            if (length>limit-used-4) break;
            used+=4+(uint64_t)length;
        }
    }
    return used;
}
/* .eh_frame from its header: version 1, pointer encoding pc-relative 4 bytes (what these modules use). */
static void find_eh_frame(Module *m) {
    if (!m->hdr || m->eh_frame) return;
    const unsigned char *h=(const unsigned char *)(uintptr_t)m->hdr;
    if (h[0]!=1 || h[1]!=0x1b) {
        fprintf(stderr,"Runtime: module at %#llx has an .eh_frame_hdr encoding that is not read (%u %#x): no unwinding\n",
                (unsigned long long)m->base,h[0],h[1]);
        m->hdr=0; return;
    }
    int32_t offset; memcpy(&offset,h+4,4);
    m->eh_frame=m->hdr+4+(int64_t)offset;
    if (m->eh_frame<m->base || m->eh_frame>=m->base+m->size) { m->eh_frame=0; return; }
    m->eh_frame_size=runtime_eh_frame_size((const unsigned char *)(uintptr_t)m->eh_frame,m->base+m->size-m->eh_frame);
}
static Module *module_at(uint64_t address) {
    for (int i=0;i<module_count;++i)
        if (address>=modules[i].base && address-modules[i].base<modules[i].size) { find_eh_frame(&modules[i]); return &modules[i]; }
    return NULL;
}
static void module_name(const Module *m,char out[256]) {
    static const char *names[]={"eboot.bin","libc.prx","libSceFios2.prx","libSceNpCppWebApi.prx"}; /* link order */
    const int i=(int)(m-modules);
    memset(out,0,256);
    if (i<4) strcpy(out,names[i]); else snprintf(out,256,"module%d",i);
}
static ABI int32_t info_for_unwind(uint64_t address,int32_t flags,InfoForUnwind *info) {
    if ((uint32_t)flags-1>=2) { if (info) memset(info,0,sizeof(*info)); return ERR(22); }
    if (!info) return ERR(14);
    if (info->st_size<sizeof(*info)) return ERR(22);
    const Module *m=module_at(address);
    if (!m) { memset(info,0,sizeof(*info)); return ERR(3); }
    memset(info,0,sizeof(*info));
    info->st_size=sizeof(*info);
    module_name(m,info->name);
    info->eh_frame_hdr=m->hdr; info->eh_frame=m->eh_frame; info->eh_frame_size=m->eh_frame_size;
    if (m->segment_count) { info->seg0_address=m->segments[0].address; info->seg0_size=m->segments[0].size; }
    return 0;
}
static ABI int32_t info_from_address(uint64_t address,int32_t flags,InfoEx *info) {
    if ((uint32_t)flags-1>=2) { if (info) memset(info,0,sizeof(*info)); return ERR(22); }
    if (!info) return ERR(14);
    const Module *m=module_at(address);
    memset(info,0,sizeof(*info));
    if (!m) return ERR(3);
    info->st_size=sizeof(*info);
    module_name(m,info->name);
    info->id=(int32_t)(m-modules);
    info->eh_frame_hdr=m->hdr; info->eh_frame=m->eh_frame; info->eh_frame_size=(uint32_t)m->eh_frame_size;
    memcpy(info->segments,m->segments,sizeof(info->segments));
    info->segment_count=m->segment_count;
    info->ref_count=1;
    return 0;
}
static ABI int32_t phdr_match_address(const InfoEx *info,uint64_t address) {
    if (!info) return 0;
    for (uint32_t i=0;i<info->segment_count && i<SEGMENTS;++i) {
        const GuestSegment *s=&info->segments[i];
        if ((s->prot&4) && address>=s->address && address-s->address<s->size) return 1;
    }
    return 0;
}
/* libc counts its thread_local destructors per module, so that a module is not unloaded under them.
 * Nothing is unloaded here. */
static ABI int32_t thread_atexit_increment(uint64_t address) {
    Module *m=module_at(address);
    if (!m) return -1;
    __atomic_add_fetch(&m->dtors,1,__ATOMIC_RELAXED); return 0;
}
static ABI void thread_atexit_decrement(uint64_t address) {
    Module *m=module_at(address);
    if (m) __atomic_sub_fetch(&m->dtors,1,__ATOMIC_RELAXED);
}
/* The table of the translated program: {base, size, .eh_frame_hdr} per module, image-relative. */
void runtime_module_load(uint64_t image,const char *aot) {
    void *so=aot ? dlopen(aot,RTLD_NOW|RTLD_NOLOAD) : NULL;
    const uint64_t *table=so ? (const uint64_t *)dlsym(so,"bbr_eh_frame_hdr") : NULL;
    const uint64_t *count=so ? (const uint64_t *)dlsym(so,"bbr_eh_frame_hdr_count") : NULL;
    int found=0;
    for (int i=0;i<module_count && table && count;++i)
        for (uint64_t n=0;n<*count;++n)
            if (table[3*n]==modules[i].base-image) { modules[i].hdr=image+table[3*n+2]; ++found; }
    if (found!=module_count)
        fprintf(stderr,"Runtime: unwind tables known for %d of %d modules: C++ exceptions elsewhere end the game\n",found,module_count);
    if (so) dlclose(so);
}
static const RuntimeExport exports[]={
    {"sceKernelGetModuleInfoForUnwind",info_for_unwind}, {"sceSysmoduleGetModuleInfoForUnwind",info_for_unwind},
    {"sceKernelGetModuleInfoFromAddr",info_from_address}, {"__elf_phdr_match_addr",phdr_match_address},
    {"_sceKernelRtldThreadAtexitIncrement",thread_atexit_increment},
    {"_sceKernelRtldThreadAtexitDecrement",thread_atexit_decrement},
};
uintptr_t runtime_module_info_resolve(const char *nid) { return RUNTIME_LOOKUP(exports,nid); }
#else
uintptr_t runtime_module_info_resolve(const char *nid) { (void)nid; return 0; }
void runtime_module_add(uint64_t b,uint64_t s,uint64_t h) { (void)b;(void)s;(void)h; }
void runtime_module_segment(uint64_t a,uint64_t s,uint64_t f) { (void)a;(void)s;(void)f; }
void runtime_module_load(uint64_t i,const char *a) { (void)i;(void)a; }
#endif

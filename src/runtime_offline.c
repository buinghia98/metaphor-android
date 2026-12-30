/* A fully installed game on a console that is offline and signed out of PSN, with no broadcast and no
 * recording: PlayGo, the NP functions Bloodborne did not use, WebApi2, Http2, screenshots and video,
 * entitlements. Follows shadPS4 (playgo, core/file_format/playgo_chunk, np, network/http.cpp;
 * GPL-2.0-or-later). */
#include "runtime.h"
#include "runtime_mt.h"
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NP_SIGNED_OUT ((int32_t)0x80550006)
#define NP_INVALID_ARGUMENT ((int32_t)0x80550003)
#define ENTITLEMENT_BUSY ((int32_t)0x817d0003)
#define HTTP_OUT_OF_MEMORY ((int32_t)0x80431022)
#define HTTP_INVALID_VALUE ((int32_t)0x804311fe)
#define PLAYGO_INVALID_ARGUMENT ((int32_t)0x80b20004)
#define PLAYGO_NOT_INITIALIZED ((int32_t)0x80b20005)
#define PLAYGO_ALREADY_INITIALIZED ((int32_t)0x80b20006)
#define PLAYGO_BAD_HANDLE ((int32_t)0x80b20009)
#define PLAYGO_BAD_POINTER ((int32_t)0x80b2000a)
#define PLAYGO_BAD_SIZE ((int32_t)0x80b2000b)
#define PLAYGO_BAD_CHUNK ((int32_t)0x80b2000c)
#define PLAYGO_BAD_LOCUS ((int32_t)0x80b20010)
#define LOCAL_FAST 3

static _Atomic int next_id=0x400;
static int new_id(void) { return atomic_fetch_add(&next_id,1); }
static ABI int32_t ok(void) { return 0; }
static ABI int32_t object(void) { return new_id(); }
static ABI int32_t signed_out(void) { return NP_SIGNED_OUT; }

/* ---- PlayGo ---- */
static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;
static int playgo_initialized, chunk_count;
static uint64_t *chunk_bytes;

static uint32_t le(const unsigned char *p, int bytes) {
    uint32_t v=0;
    for (int i=0;i<bytes;++i) v|=(uint32_t)p[i]<<(8*i);
    return v;
}
/* playgo-chunk.dat: chunk count at 10; tables of offset and length at 0xc0 (chunk attributes), 0xc8
 * (their mchunk numbers) and 0xd8 (mchunk attributes); a chunk's size is the sum of its mchunks'. */
static void read_chunks(const unsigned char *data, size_t size) {
    if (size<0xe0 || memcmp(data,"plgo",4)) return;
    const int count=(int)le(data+10,2);
    if (!count) return;
    uint64_t *bytes=calloc((size_t)count,sizeof(*bytes));
    if (!bytes) return;
    const size_t attrs=le(data+0xc0,4), lists=le(data+0xc8,4), mchunks=le(data+0xd8,4);
    for (int i=0;i<count;++i) {
        const size_t a=attrs+(size_t)i*32;
        if (a+32>size) break;
        const uint32_t n=le(data+a+14,2), first=le(data+a+24,4);
        for (uint32_t k=0;k<n;++k) {
            const size_t at=lists+first+2*(size_t)k;
            if (at+2>size) break;
            const size_t m=mchunks+(size_t)le(data+at,2)*16+8;
            if (m+6>size) break;
            bytes[i]+=le(data+m,4)|(uint64_t)le(data+m+4,2)<<32;
        }
    }
    chunk_count=count; chunk_bytes=bytes;
}
static void load_chunks(void) {
    chunk_count=1;
    const int fd=(int)runtime_file_open("/app0/sce_sys/playgo-chunk.dat",0,0);
    if (fd<0) return;
    const size_t capacity=1u<<22;
    unsigned char *data=malloc(capacity);
    size_t size=0;
    for (int64_t n; data && size<capacity && (n=runtime_file_read(fd,data+size,capacity-size))>0;) size+=(size_t)n;
    runtime_file_close(fd);
    if (data) read_chunks(data,size);
    free(data);
}
static ABI int32_t playgo_initialize(const struct { const void *buffer; uint32_t size, reserved; } *init) {
    if (!init || !init->buffer) return PLAYGO_BAD_POINTER;
    if (init->size<0x200000) return PLAYGO_BAD_SIZE;
    pthread_mutex_lock(&lock);
    if (playgo_initialized) { pthread_mutex_unlock(&lock); return PLAYGO_ALREADY_INITIALIZED; }
    playgo_initialized=1;
    if (!chunk_bytes) load_chunks();
    pthread_mutex_unlock(&lock);
    printf("Runtime: PlayGo initialized; %d chunks, all installed locally\n",chunk_count);
    return 0;
}
static ABI int32_t playgo_terminate(void) {
    pthread_mutex_lock(&lock);
    const int32_t result=playgo_initialized ? 0 : PLAYGO_NOT_INITIALIZED;
    playgo_initialized=0;
    pthread_mutex_unlock(&lock);
    return result;
}
static ABI int32_t playgo_open(uint32_t *handle, const void *param) {
    if (!handle) return PLAYGO_BAD_POINTER;
    if (param) return PLAYGO_INVALID_ARGUMENT;
    if (!playgo_initialized) return PLAYGO_NOT_INITIALIZED;
    *handle=1;
    return 0;
}
/* Every call on a handle: the handle, the library's state, the two pointers, the number of entries. */
static int32_t check(uint32_t handle, const void *ids, const void *out, uint32_t count) {
    if (handle!=1) return PLAYGO_BAD_HANDLE;
    if (!ids || !out) return PLAYGO_BAD_POINTER;
    if (!count) return PLAYGO_BAD_SIZE;
    return playgo_initialized ? 0 : PLAYGO_NOT_INITIALIZED;
}
static ABI int32_t playgo_close(uint32_t handle) {
    if (handle!=1) return PLAYGO_BAD_HANDLE;
    return playgo_initialized ? 0 : PLAYGO_NOT_INITIALIZED;
}
static ABI int32_t playgo_chunk_ids(uint32_t handle, uint16_t *ids, uint32_t count, uint32_t *out) {
    if (handle!=1) return PLAYGO_BAD_HANDLE;
    if (!out) return PLAYGO_BAD_POINTER;
    if (ids && !count) return PLAYGO_BAD_SIZE;
    if (!playgo_initialized) return PLAYGO_NOT_INITIALIZED;
    if (!ids) { *out=(uint32_t)chunk_count; return 0; }
    const uint32_t n=count<(uint32_t)chunk_count ? count : (uint32_t)chunk_count;
    for (uint32_t i=0;i<n;++i) ids[i]=(uint16_t)i;
    *out=n;
    return 0;
}
static ABI int32_t playgo_locus(uint32_t handle, const uint16_t *ids, uint32_t count, int8_t *loci) {
    const int32_t bad=check(handle,ids,loci,count);
    if (bad) return bad;
    for (uint32_t i=0;i<count;++i) {
        if (ids[i]>=chunk_count) { loci[i]=0; return PLAYGO_BAD_CHUNK; }
        loci[i]=LOCAL_FAST;
    }
    return 0;
}
static ABI int32_t playgo_progress(uint32_t handle, const uint16_t *ids, uint32_t count, uint64_t *progress) {
    const int32_t bad=check(handle,ids,progress,count);
    if (bad) return bad;
    uint64_t total=0;
    for (uint32_t i=0;i<count;++i) {
        if (ids[i]>=chunk_count) return PLAYGO_BAD_CHUNK;
        if (chunk_bytes) total+=chunk_bytes[ids[i]];
    }
    progress[0]=total; progress[1]=total; /* done, of */
    return 0;
}
static ABI int32_t playgo_eta(uint32_t handle, const uint16_t *ids, uint32_t count, int64_t *eta) {
    const int32_t bad=check(handle,ids,eta,count);
    if (bad) return bad;
    *eta=0;
    return 0;
}
static ABI int32_t playgo_prefetch(uint32_t handle, const uint16_t *ids, uint32_t count, int32_t locus) {
    const int32_t bad=check(handle,ids,ids,count);
    if (bad) return bad;
    const int8_t l=(int8_t)locus;
    return l==0 || l==2 || l==LOCAL_FAST ? 0 : PLAYGO_BAD_LOCUS;
}
static ABI int32_t playgo_speed(uint32_t handle, int32_t speed) {
    const int32_t bad=playgo_close(handle);
    return bad ? bad : speed>=0 && speed<=2 ? 0 : PLAYGO_INVALID_ARGUMENT;
}

/* ---- NP ---- */
/* A request made by sceNpCreateAsyncRequest carries this bit. A call on it is accepted (0) and its
 * answer, signed out, is what sceNpPollAsync then gives, as in shadPS4. Metaphor only starts to poll
 * when the call was accepted: with the error returned at once it waited for good on a black screen
 * (its question about network features, answered yes). BB_NP_ASYNC=0: the error at once. */
#define NP_ASYNC_REQUEST 0x40000000
static ABI int32_t np_async_request(const void *param) { (void)param; return NP_ASYNC_REQUEST|new_id(); }
static ABI int32_t np_availability(int32_t request, int32_t user) {
    (void)user;
    const char *async=getenv("BB_NP_ASYNC");
    if (request<0 || !(request&NP_ASYNC_REQUEST) || (async && !strcmp(async,"0"))) return NP_SIGNED_OUT;
    printf("Runtime: NP availability check accepted; the request answers signed out\n");
    return 0;
}
static ABI int32_t np_signed_up(int32_t user, uint8_t *signed_up) {
    (void)user;
    if (!signed_up) return NP_INVALID_ARGUMENT;
    *signed_up=0;
    return 0;
}
static ABI int32_t np_reachability(int32_t user, int32_t *state) {
    (void)user;
    if (!state) return NP_INVALID_ARGUMENT;
    *state=0; /* unavailable */
    return 0;
}
/* ---- NpWebApi2: the library starts (setup code runs on), nothing can be asked of it ---- */
static ABI int32_t webapi_initialize(int32_t http, size_t pool) { (void)http; (void)pool; return new_id(); }
static ABI int32_t webapi_memory(int32_t context, uint64_t *stats) {
    (void)context;
    if (!stats) return NP_INVALID_ARGUMENT;
    stats[0]=stats[1]=stats[2]=0; /* pool size, most used, used */
    return 0;
}
/* ---- Entitlements: nothing is bought from the store here ---- */
static int entitlement_initialized;
static ABI int32_t entitlement_initialize(const void *init, void *boot) {
    (void)init; (void)boot;
    if (entitlement_initialized) return ENTITLEMENT_BUSY;
    entitlement_initialized=1;
    return 0;
}
/* ---- Http and Net ---- */
static ABI int32_t uri_escape(char *out, uint64_t *required, uint64_t prepared, const char *in) {
    if (!in) return HTTP_INVALID_VALUE;
    uint64_t need=1;
    for (const unsigned char *p=(const unsigned char *)in;*p;++p)
        need+=(*p>='A' && *p<='Z') || (*p>='a' && *p<='z') || (*p>='0' && *p<='9') || strchr("-_.~",*p) ? 1 : 3;
    if (required) *required=need;
    if (!out) return 0;
    if (prepared<need) return HTTP_OUT_OF_MEMORY;
    for (const unsigned char *p=(const unsigned char *)in;*p;++p) {
        if ((*p>='A' && *p<='Z') || (*p>='a' && *p<='z') || (*p>='0' && *p<='9') || strchr("-_.~",*p)) *out++=(char)*p;
        else out+=snprintf(out,4,"%%%02X",*p);
    }
    *out=0;
    return 0;
}
/* A console has a network card without a cable: a fixed locally administered address, the same for
 * everybody (nothing of the device is read). */
static ABI int32_t mac_address(uint8_t *address, int32_t flags) {
    (void)flags;
    if (!address) return (int32_t)0x80410116; /* EINVAL */
    static const uint8_t fixed[6]={0x02,0,0,0,0,0x01};
    memcpy(address,fixed,sizeof(fixed));
    return 0;
}
/* ---- System modules ---- */
static ABI int32_t load_internal(uint32_t id, uint64_t args, const void *argp, uint32_t flags, const void *option,
                                 int32_t *result) {
    (void)args; (void)argp; (void)flags; (void)option;
    printf("Runtime: internal system module %#x loaded (host implementation)\n",id);
    if (result) *result=0;
    return 0;
}
static const RuntimeExport exports[]={
    {"scePlayGoInitialize",playgo_initialize}, {"scePlayGoTerminate",playgo_terminate}, {"scePlayGoOpen",playgo_open},
    {"scePlayGoClose",playgo_close}, {"scePlayGoGetChunkId",playgo_chunk_ids}, {"scePlayGoGetLocus",playgo_locus},
    {"scePlayGoGetProgress",playgo_progress}, {"scePlayGoGetEta",playgo_eta}, {"scePlayGoPrefetch",playgo_prefetch},
    {"scePlayGoSetInstallSpeed",playgo_speed},
    {"sceNpHasSignedUp",np_signed_up}, {"sceNpGetNpReachabilityState",np_reachability},
    {"sceNpCreateAsyncRequest",np_async_request}, {"sceNpCheckNpAvailabilityA",np_availability},
    {"sceNpGetAccountIdA",signed_out}, {"sceNpCreateRequest",object},
    {"sceNpTrophyDestroyContext",ok}, {"sceNpTrophyDestroyHandle",ok},
    {"sceNpWebApi2Initialize",webapi_initialize}, {"sceNpWebApi2Terminate",ok},
    {"sceNpWebApi2CreateUserContext",signed_out}, {"sceNpWebApi2DeleteUserContext",ok},
    {"sceNpWebApi2CreateRequest",signed_out}, {"sceNpWebApi2SendRequest",signed_out},
    {"sceNpWebApi2AddHttpRequestHeader",signed_out}, {"sceNpWebApi2ReadData",signed_out},
    {"sceNpWebApi2DeleteRequest",ok}, {"sceNpWebApi2AbortRequest",ok},
    {"sceNpWebApi2GetHttpResponseHeaderValue",signed_out}, {"sceNpWebApi2GetHttpResponseHeaderValueLength",signed_out},
    {"sceNpWebApi2GetMemoryPoolStats",webapi_memory},
    {"sceNpEntitlementAccessInitialize",entitlement_initialize},
    {"sceHttp2Init",object}, {"sceHttp2Term",ok}, {"sceHttp2CreateTemplate",object}, {"sceHttp2DeleteTemplate",ok},
    {"sceHttpUriEscape",uri_escape}, {"sceNetGetMacAddress",mac_address},
    {"sceScreenShotEnable",ok}, {"sceScreenShotDisable",ok}, {"sceScreenShotSetOverlayImageWithOrigin",ok},
    {"sceVideoRecordingSetInfo",ok},
    {"sceGameLiveStreamingInitialize",ok}, {"sceGameLiveStreamingTerminate",ok},
    {"sceGameLiveStreamingEnableLiveStreaming",ok},
    {"sceSysmoduleLoadModuleInternalWithArg",load_internal},
};
uintptr_t runtime_offline_resolve(const char *name) { return RUNTIME_LOOKUP(exports,name); }

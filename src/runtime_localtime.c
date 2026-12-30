/* sceKernelConvertUtcToLocaltime / ConvertLocaltimeToUtc, after shadPS4's core/libraries/kernel/
 * time.cpp (Copyright shadPS4 Emulator Project, GPL-2.0-or-later). The host's time zone is the
 * console's; summer time is taken to be one hour. */
#define _DEFAULT_SOURCE
#include "runtime.h"
#ifndef _WIN32
#define DST 3600
typedef struct { int64_t t; uint32_t west_sec, dst_sec; } GuestTimesec;
/* offset: the zone's distance from UTC without summer time, in seconds (east positive). */
static void zone_at(int64_t utc,int32_t *offset,int32_t *dst) {
    const time_t t=(time_t)utc;
    struct tm local={0};
    if (!localtime_r(&t,&local)) { *offset=0; *dst=0; return; }
    *dst=local.tm_isdst>0 ? DST : 0;
    *offset=(int32_t)local.tm_gmtoff-*dst;
}
static void fill(GuestTimesec *st,int32_t *dst_out,int64_t utc,int32_t offset,int32_t dst) {
    if (st) { st->t=utc; st->west_sec=(uint32_t)offset; st->dst_sec=(uint32_t)dst; }
    if (dst_out) *dst_out=dst;
}
static ABI int32_t utc_to_local(int64_t utc,int64_t *local,GuestTimesec *st,int32_t *dst_out) {
    int32_t offset,dst;
    zone_at(utc,&offset,&dst);
    if (local) *local=utc+offset+dst;
    fill(st,dst_out,utc,offset,dst);
    return 0;
}
static ABI int32_t local_to_utc(int64_t local,int32_t dst_hint,int64_t *utc_out,GuestTimesec *st,int32_t *dst_out) {
    int32_t offset,dst;
    zone_at(local,&offset,&dst);
    const int64_t standard=local-offset, summer=standard-DST;
    zone_at(standard,&offset,&dst);
    const int standard_ok=!dst;
    zone_at(summer,&offset,&dst);
    const int summer_ok=dst!=0;
    /* The hour that happens twice goes by the hint; the hour that never happens is standard time. */
    const int64_t utc=summer_ok && (!standard_ok || dst_hint>0) ? summer : standard;
    zone_at(utc,&offset,&dst);
    if (utc_out) *utc_out=utc;
    fill(st,dst_out,utc,offset,dst);
    return 0;
}
static const RuntimeExport exports[]={
    {"sceKernelConvertUtcToLocaltime",utc_to_local}, {"sceKernelConvertLocaltimeToUtc",local_to_utc},
};
uintptr_t runtime_localtime_resolve(const char *nid) { return RUNTIME_LOOKUP(exports,nid); }
#else
uintptr_t runtime_localtime_resolve(const char *nid) { (void)nid; return 0; }
#endif

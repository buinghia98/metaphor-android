/* The system services added for Metaphor, looked up by the game's own scoped NIDs, on the host:
 *   cc -std=c11 -Wall -Wextra -Werror -I. -Isrc tests/test_mt_services.c src/runtime_ime.c \
 *      src/runtime_dialogs.c src/runtime_offline.c src/runtime_content.c src/runtime_savedata.c src/runtime_title.c -o out/mt-services-test
 * With arguments <playgo-chunk.dat> <add-on parent folder>: also reads those (prints numbers only). */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "runtime.h"
#include "runtime_mt.h"
#include "runtime_title.h"
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* ---- what the runtime gives ---- */
static const struct { const char *nid, *symbol; } names[]={
#include "import_names_mt_services.inc"
};
static const char *nid_of(const char *symbol) {
    for (size_t i=0;i<sizeof(names)/sizeof(*names);++i) if (!strcmp(names[i].symbol,symbol)) return names[i].nid;
    printf("no NID for %s\n",symbol); exit(1);
}
uintptr_t runtime_lookup(const RuntimeExport *table,size_t count,const char *nid) {
    for (size_t i=0;i<sizeof(names)/sizeof(*names);++i) {
        if (strcmp(names[i].nid,nid)) continue;
        for (size_t k=0;k<count;++k) if (!strcmp(names[i].symbol,table[k].name)) return (uintptr_t)table[k].function;
    }
    return 0;
}
static void *fn(const char *symbol) {
    const char *nid=nid_of(symbol);
    uintptr_t f=runtime_ime_resolve(nid);
    if (!f) f=runtime_dialogs_resolve(nid);
    if (!f) f=runtime_offline_resolve(nid);
    if (!f) f=runtime_content_resolve(nid);
    if (!f) f=runtime_savedata_resolve(nid);
    if (!f) { printf("%s not resolved\n",symbol); exit(1); }
    return (void *)f;
}
static char user_dir[64]="/tmp/mt-services-XXXXXX";
static const char *playgo_file;
static char last_mount[1024];
const char *runtime_file_user_dir(void) { return user_dir; }
int runtime_file_mount(const char *guest,const char *host) { (void)guest; snprintf(last_mount,sizeof(last_mount),"%s",host); return 0; }
void runtime_file_unmount(const char *guest) { (void)guest; last_mount[0]=0; }
static int read_only_marks;
void runtime_file_mount_read_only(const char *guest) { assert(!strncmp(guest,"/savedata",9)); ++read_only_marks; }
int64_t runtime_file_open(const char *path,int flags,int mode) { (void)path; (void)flags; (void)mode; return playgo_file ? open(playgo_file,O_RDONLY) : -1; }
int64_t runtime_file_read(int fd,void *buffer,uint64_t size) { return read(fd,buffer,size); }
int64_t runtime_file_close(int fd) { return close(fd); }
void *runtime_memory_io_begin(uintptr_t a,uint64_t s) { (void)a; (void)s; return NULL; }
void runtime_memory_io_end(void *t) { (void)t; }

static int text_state;
static const char *typed="Test";
int runtime_text_begin(const char *initial,const char *title,uint32_t max,const char *fallback,char *out,size_t size) {
    (void)initial; (void)title; (void)max; (void)fallback; (void)out; (void)size; return 1;
}
int runtime_text_poll(char *out,size_t size) { if (text_state==1) snprintf(out,size,"%s",typed); return text_state; }
size_t runtime_utf16_to_utf8(const uint16_t *in,size_t limit,char *out,size_t size) {
    size_t n=0; while (n<limit && n+1<size && in[n]) { out[n]=(char)in[n]; ++n; } out[n]=0; return n;
}
void runtime_utf8_to_utf16(const char *in,uint16_t *out,uint32_t max) {
    uint32_t n=0; while (in[n] && n<max) { out[n]=(uint16_t)in[n]; ++n; } out[n]=0;
}
uint64_t guest_cpu_call(uintptr_t f,unsigned count,const uint64_t *args) {
    assert(count==2);
    ((void (ABI *)(void *,void *))f)((void *)(uintptr_t)args[0],(void *)(uintptr_t)args[1]);
    return 0;
}

/* ---- the game's side ---- */
static uint32_t events[16]; static unsigned event_count;
static int (ABI *ime_close)(void);
static int close_on_enter;
static ABI void handler(void *arg,const unsigned char *event) {
    (void)arg;
    uint32_t id; memcpy(&id,event,4);
    events[event_count++]=id;
    if (close_on_enter && (id==5 || id==4)) assert(ime_close()==0);
}
typedef int32_t (ABI *F0)(void);
typedef int32_t (ABI *F1)(void *);
#define F(t,s) ((t)fn(s))

static void test_ime(void) {
    unsigned char param[96]={0};
    uint16_t text[33]={0};
    static unsigned char work[0x5000];
    ((void (ABI *)(void *))fn("sceImeParamInit"))(param);
    uint32_t max=32; uint16_t *buffer=text; void *w=work; uintptr_t h=(uintptr_t)handler;
    memcpy(param+0x24,&max,4); memcpy(param+0x28,&buffer,8); memcpy(param+0x40,&w,8); memcpy(param+0x50,&h,8);
    uint32_t width=0,height=0;
    assert(F(int32_t (ABI *)(void *,uint32_t *,uint32_t *),"sceImeGetPanelSize")(param,&width,&height)==0 && width==793 && height==408);
    int32_t (ABI *update)(uintptr_t)=F(int32_t (ABI *)(uintptr_t),"sceImeUpdate");
    int32_t (ABI *open_)(void *,void *)=F(int32_t (ABI *)(void *,void *),"sceImeOpen");
    ime_close=F(F0,"sceImeClose");
    assert((uint32_t)update(h)==0x80bc0002);
    /* keyboard: succeeds, one event (no resources) to the handler it was opened with */
    struct { uint32_t option; uint8_t r1[4]; void *arg; uintptr_t handler; uint8_t r2[8]; } kb={.option=4,.handler=h};
    int32_t (ABI *kopen)(int32_t,void *)=F(int32_t (ABI *)(int32_t,void *),"sceImeKeyboardOpen");
    assert(kopen(1,&kb)==0 && (uint32_t)kopen(1,&kb)==0x80bc0001);
    assert(update(h)==0 && event_count==1 && events[0]==256);
    assert(update(h)==0 && event_count==1);
    assert(F(int32_t (ABI *)(int32_t),"sceImeKeyboardClose")(1)==0);
    event_count=0;
    assert(open_(param,NULL)==0 && (uint32_t)open_(param,NULL)==0x80bc0001);
    assert(update(h)==0 && event_count==1 && events[0]==0);
    text_state=1; close_on_enter=1;
    for (int i=0;i<5;++i) assert(update(h)==0); /* a letter for each update, then Enter */
    assert(event_count==6 && events[1]==1 && events[4]==1 && events[5]==5);
    assert(text[0]=='T' && text[3]=='t' && !text[4]);
    assert((uint32_t)update(h)==0x80bc0002);
    text_state=2; event_count=0;
    assert(open_(param,NULL)==0 && update(h)==0 && update(h)==0 && event_count==2 && events[0]==0 && events[1]==4);
}
static void test_dialogs(void) {
    F0 common=F(F0,"sceCommonDialogInitialize");
    F0 init=F(F0,"sceSaveDataDialogInitialize"), update=F(F0,"sceSaveDataDialogUpdateStatus"), term=F(F0,"sceSaveDataDialogTerminate");
    F1 open_=F(F1,"sceSaveDataDialogOpen"), result=F(F1,"sceSaveDataDialogGetResult");
    unsigned char param[0x98]={0};
    uint32_t mode=3; uint32_t system[2]={4,0}; void *s=system;
    memcpy(param+0x34,&mode,4); memcpy(param+0x58,&s,8);
    assert((uint32_t)init()==0x80b80001);
    assert(common()==0 && (uint32_t)common()==0x80b80002);
    assert(update()==0);
    assert((uint32_t)open_(param)==0x80b80006);
    assert(init()==0 && update()==1);
    assert(open_(param)==0 && update()==2 && update()==3 && update()==3);
    unsigned char out[72];
    assert(result(out)==0 && out[4]==0 && out[8]==1);
    assert(term()==0 && update()==0 && (uint32_t)term()==0x80b80003);
    mode=5; memcpy(param+0x34,&mode,4); /* progress bar: runs until closed */
    assert(init()==0 && open_(param)==0 && update()==2 && update()==2);
    assert((uint32_t)result(out)==0x80b80005);
    assert(F(F0,"sceSaveDataDialogTerminate")()==0);
    /* the other dialogs, as the game polls them */
    const char *kinds[]={"sceSigninDialog","sceErrorDialog","scePlayGoDialog"};
    for (int i=0;i<3;++i) {
        char n[64];
        snprintf(n,sizeof(n),"%sInitialize",kinds[i]); assert(F(F0,n)()==0);
        snprintf(n,sizeof(n),"%sOpen",kinds[i]); uint32_t p[4]={16,0,1,0}; assert(F(F1,n)(p)==0);
        snprintf(n,sizeof(n),"%sUpdateStatus",kinds[i]); F0 u=F(F0,n); assert(u()==2 && u()==3);
        snprintf(n,sizeof(n),"%sTerminate",kinds[i]); assert(F(F0,n)()==0 && u()==0);
    }
}
static void test_playgo(void) {
    static unsigned char buffer[16];
    struct { void *b; uint32_t size, r; } init={buffer,0x200000,0};
    F1 start=F(F1,"scePlayGoInitialize");
    assert(start(&init)==0 && (uint32_t)start(&init)==0x80b20006);
    uint32_t handle=0, count=0;
    assert(F(int32_t (ABI *)(uint32_t *,void *),"scePlayGoOpen")(&handle,NULL)==0 && handle==1);
    int32_t (ABI *ids_)(uint32_t,uint16_t *,uint32_t,uint32_t *)=F(int32_t (ABI *)(uint32_t,uint16_t *,uint32_t,uint32_t *),"scePlayGoGetChunkId");
    assert(ids_(1,NULL,0,&count)==0 && count>=1);
    static uint16_t ids[1000];
    assert(ids_(1,ids,1000,&count)==0);
    static int8_t loci[1000];
    assert(F(int32_t (ABI *)(uint32_t,uint16_t *,uint32_t,int8_t *),"scePlayGoGetLocus")(1,ids,count,loci)==0 && loci[0]==3 && loci[count-1]==3);
    uint64_t progress[2]={1,2};
    assert(F(int32_t (ABI *)(uint32_t,uint16_t *,uint32_t,uint64_t *),"scePlayGoGetProgress")(1,ids,count,progress)==0 && progress[0]==progress[1]);
    printf("PlayGo: %u chunks, %llu bytes\n",count,(unsigned long long)progress[1]);
    int64_t eta=5;
    assert(F(int32_t (ABI *)(uint32_t,uint16_t *,uint32_t,int64_t *),"scePlayGoGetEta")(1,ids,count,&eta)==0 && eta==0);
    assert(F(int32_t (ABI *)(uint32_t),"scePlayGoClose")(1)==0 && F(F0,"scePlayGoTerminate")()==0);
}
static void put(const char *path,const void *data,size_t size) { FILE *f=fopen(path,"wb"); assert(f && fwrite(data,1,size,f)==size); fclose(f); }
/* An add-on folder with a param.sfo of three strings. */
static void make_addon(const char *parent,const char *folder,const char *category,const char *content) {
    char path[256];
    snprintf(path,sizeof(path),"%s/%s",parent,folder); mkdir(path,0755);
    strcat(path,"/sce_sys"); mkdir(path,0755);
    strcat(path,"/param.sfo");
    const char *keys[]={"CATEGORY","CONTENT_ID","TITLE_ID"}, *values[]={category,content,"TEST00001"};
    unsigned char d[512]={0,'P','S','F',1,1};
    uint32_t key_table=20+3*16, data_table=key_table+64, n=3, k=0, v=0;
    memcpy(d+8,&key_table,4); memcpy(d+12,&data_table,4); memcpy(d+16,&n,4);
    for (int i=0;i<3;++i) {
        unsigned char *e=d+20+16*i; uint16_t key_at=(uint16_t)k; uint32_t length=(uint32_t)strlen(values[i])+1;
        memcpy(e,&key_at,2); memcpy(e+4,&length,4); memcpy(e+12,&v,4);
        strcpy((char *)d+key_table+k,keys[i]); strcpy((char *)d+data_table+v,values[i]);
        k+=(uint32_t)strlen(keys[i])+1; v+=64;
    }
    put(path,d,data_table+v);
}
static void test_content_addons(const char *real) {
    char addons[128]; snprintf(addons,sizeof(addons),"%s/packages",user_dir); mkdir(addons,0755);
    make_addon(addons,"b","ac","XX0000-TEST00001_00-LABELNUMBERTWO00");
    make_addon(addons,"a","ac","XX0000-TEST00001_00-LABELNUMBERONE00");
    make_addon(addons,"game","gd","XX0000-TEST00001_00-NOTANADDON000000");
    setenv("BB_ADDCONT",addons,1);
    runtime_savedata_configure("TEST00001"); /* tells the content provider the title */
    const uint32_t profile[5]={3,0,0,0,0};
    runtime_content_configure(profile);
    assert(((int32_t (ABI *)(uint16_t))runtime_content_resolve("g8cM39EUZ6o#V#W"))(0xb4)==0);
    unsigned char zero[32]={0}, boot[40];
    assert(F(int32_t (ABI *)(void *,void *),"sceAppContentInitialize")(zero,boot)==0);
    int32_t (ABI *list)(uint32_t,void *,uint32_t,uint32_t *)=F(int32_t (ABI *)(uint32_t,void *,uint32_t,uint32_t *),"sceAppContentGetAddcontInfoList");
    uint32_t hits=0;
    static struct { char label[20]; uint32_t status; } info[64];
    assert(list(0,NULL,0,&hits)==0 && hits==2);
    assert(list(0,info,hits,&hits)==0 && info[0].status==4);
    assert(!strcmp(info[0].label,"LABELNUMBERONE00") && !strcmp(info[1].label,"LABELNUMBERTWO00"));
    int32_t (ABI *mnt)(uint32_t,const char *,char *)=F(int32_t (ABI *)(uint32_t,const char *,char *),"sceAppContentAddcontMount");
    char point[16];
    assert(mnt(0,info[1].label,point)==0 && !strcmp(point,"/addcont1") && strstr(last_mount,"/packages/b"));
    assert((uint32_t)mnt(0,"NONE",point)==0x80d90005);
    F1 unmount=F(F1,"sceAppContentAddcontUnmount");
    assert(unmount("/addcont1")==0 && (uint32_t)unmount("/addcont1")==0x80d90005);
    if (real) {
        setenv("BB_ADDCONT",real,1);
        runtime_savedata_configure("CUSA47038");
        assert(list(0,info,64,&hits)==0);
        printf("add-ons found in the given folder: %u\n",hits);
        for (uint32_t i=0;i<hits;++i) { assert(mnt(0,info[i].label,point)==0); assert(unmount(point)==0); }
    }
}
/* The app's window: the runtime writes the request, the dialog runs until the app answers or shows nothing. */
static char ask_file[96];
static int ask_read(const char *suffix, char *out, size_t size) {
    char path[128]; snprintf(path,sizeof(path),"%s%s",ask_file,suffix);
    FILE *f=fopen(path,"r");
    if (!f) return 0;
    size_t n=fread(out,1,size-1,f); out[n]=0; fclose(f);
    return 1;
}
static void ask_write(const char *suffix, const char *text) {
    char path[128]; snprintf(path,sizeof(path),"%s%s",ask_file,suffix);
    put(path,text,strlen(text));
}
static double now_s(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t); return t.tv_sec+t.tv_nsec*1e-9; }
static void test_windows(void) {
    snprintf(ask_file,sizeof(ask_file),"%s/dialog.request",user_dir);
    setenv("BB_DIALOG_FILE",ask_file,1);
    F0 init=F(F0,"sceSaveDataDialogInitialize"), update=F(F0,"sceSaveDataDialogUpdateStatus"), term=F(F0,"sceSaveDataDialogTerminate");
    F1 open_=F(F1,"sceSaveDataDialogOpen");
    F0 einit=F(F0,"sceErrorDialogInitialize"), eupdate=F(F0,"sceErrorDialogUpdateStatus"), eterm=F(F0,"sceErrorDialogTerminate");
    F1 eopen=F(F1,"sceErrorDialogOpen");
    unsigned char param[0x98]={0};
    uint32_t mode=3; uint32_t system[4]={4,0,70,0}; void *s=system;
    memcpy(param+0x34,&mode,4); memcpy(param+0x58,&s,8);
    uint32_t error[4]={16,0x80551234u,1,0};
    char text[64], answer[32]; unsigned serial; unsigned long long value; char kind[32];
    assert(init()==0 && open_(param)==0 && update()==2);
    assert(ask_read("",text,sizeof(text)) && sscanf(text,"%u %31s %llu",&serial,kind,&value)==3);
    assert(!strcmp(kind,"save-space") && value==70);
    /* a second dialog waits its turn */
    assert(einit()==0 && eopen(error)==0 && eupdate()==2);
    ask_write(".shown","");
    snprintf(answer,sizeof(answer),"%u\n",serial+7); ask_write(".result",answer); /* not this request's */
    assert(update()==2 && update()==2);
    snprintf(answer,sizeof(answer),"%u\n",serial); ask_write(".result",answer);
    assert(update()==3 && !ask_read("",text,sizeof(text)) && !ask_read(".result",text,sizeof(text)));
    assert(term()==0 && eupdate()==2);
    assert(ask_read("",text,sizeof(text)) && sscanf(text,"%u %31s %llu",&serial,kind,&value)==3);
    assert(!strcmp(kind,"error") && value==0x80551234u);
    /* no app: answered after 5 s of queries */
    const double start=now_s();
    while (eupdate()==2) assert(now_s()-start<30);
    assert(now_s()-start>4.9 && !ask_read("",text,sizeof(text)) && eterm()==0);
    /* an app that keeps showing the window holds the dialog longer than that */
    assert(einit()==0 && eopen(error)==0);
    const double held=now_s();
    while (now_s()-held<6) { ask_write(".shown",""); assert(eupdate()==2); }
    /* the game takes it back: the request goes */
    assert(eterm()==0 && eupdate()==0 && !ask_read("",text,sizeof(text)));
    /* switched off: as without the app */
    setenv("BB_SYSTEM_DIALOGS","0",1);
    assert(init()==0 && open_(param)==0 && update()==2 && update()==3 && !ask_read("",text,sizeof(text)) && term()==0);
    unsetenv("BB_SYSTEM_DIALOGS"); unsetenv("BB_DIALOG_FILE");
}
static void test_savedata(void) {
    struct { char d[32]; } dir={"SLOT"}; struct { char d[10], p[6]; } title={"TEST00002",""};
    struct { int32_t user, pad; void *dir; uint64_t blocks; uint32_t mode; uint8_t r[36]; } mount={1,0,&dir,96,4,{0}};
    struct { char point[16]; uint64_t required; uint32_t u, status; uint8_t r[32]; } result;
    struct { int32_t user, pad; void *title, *dir, *finger; uint8_t r[32]; } transfer={1,0,&title,&dir,NULL,{0}};
    int32_t (ABI *tm)(void *,void *)=F(int32_t (ABI *)(void *,void *),"sceSaveDataTransferringMount");
    assert(F(F1,"sceSaveDataInitialize3")(NULL)==0);
    assert((uint32_t)tm(&transfer,&result)==0x809f0008);
    assert(F(int32_t (ABI *)(void *,void *),"sceSaveDataMount2")(&mount,&result)==0);
    uint64_t info[6]={0};
    assert(F(int32_t (ABI *)(void *,void *),"sceSaveDataGetMountInfo")(result.point,info)==0 && info[0]==96 && info[1]==96);
    assert(F(F1,"sceSaveDataUmount")(result.point)==0);
    /* A read-only mount is marked so for the file layer, except for Bloodborne or with the switch off. */
    assert(!read_only_marks);
    mount.mode=1;
    assert(F(int32_t (ABI *)(void *,void *),"sceSaveDataMount2")(&mount,&result)==0 && read_only_marks==1);
    assert(F(F1,"sceSaveDataUmount")(result.point)==0);
    setenv("BB_SAVE_READONLY","0",1);
    assert(F(int32_t (ABI *)(void *,void *),"sceSaveDataMount2")(&mount,&result)==0 && read_only_marks==1);
    assert(F(F1,"sceSaveDataUmount")(result.point)==0);
    unsetenv("BB_SAVE_READONLY");
    runtime_title_select("CUSA03173");
    assert(F(int32_t (ABI *)(void *,void *),"sceSaveDataMount2")(&mount,&result)==0 && read_only_marks==1);
    assert(F(F1,"sceSaveDataUmount")(result.point)==0);
    runtime_title_select("CUSA47038");
    /* A new save that does not fit: the console's "no space", with the blocks missing. */
    struct { char d[32]; } big={"BIG"};
    mount.dir=&big; mount.mode=2|32; mount.blocks=1ull<<50;
    assert((uint32_t)F(int32_t (ABI *)(void *,void *),"sceSaveDataMount2")(&mount,&result)==0x809f000a);
    assert(result.required>0 && result.required<mount.blocks && !result.point[0]);
    setenv("BB_SAVE_SPACE","0",1);
    assert(F(int32_t (ABI *)(void *,void *),"sceSaveDataMount2")(&mount,&result)==0 && result.status==1);
    assert(F(F1,"sceSaveDataUmount")(result.point)==0);
    unsetenv("BB_SAVE_SPACE");
}
static void test_offline(void) {
    char out[64]; uint64_t need=0;
    int32_t (ABI *esc)(char *,uint64_t *,uint64_t,const char *)=F(int32_t (ABI *)(char *,uint64_t *,uint64_t,const char *),"sceHttpUriEscape");
    assert(esc(NULL,&need,0,"a b~")==0 && need==7 && esc(out,&need,sizeof(out),"a b~")==0 && !strcmp(out,"a%20b~"));
    uint8_t signed_up=1;
    assert(F(int32_t (ABI *)(int32_t,uint8_t *),"sceNpHasSignedUp")(1,&signed_up)==0 && !signed_up);
    /* availability: an asynchronous request takes the call (the answer is polled), others fail at once */
    int32_t (ABI *available)(int32_t,int32_t)=F(int32_t (ABI *)(int32_t,int32_t),"sceNpCheckNpAvailabilityA");
    const int32_t later=F(F1,"sceNpCreateAsyncRequest")(NULL), at_once=F(F0,"sceNpCreateRequest")();
    assert(later>0 && at_once>0 && later!=at_once);
    assert(available(later,1)==0 && (uint32_t)available(at_once,1)==0x80550006);
    setenv("BB_NP_ASYNC","0",1);
    assert((uint32_t)available(later,1)==0x80550006);
    unsetenv("BB_NP_ASYNC");
    /* every import with a name above resolves here or in the older tables of runtime_services.c */
}
int main(int argc,char **argv) {
    assert(mkdtemp(user_dir));
    if (argc>1) playgo_file=argv[1];
    test_ime(); test_dialogs(); test_playgo(); test_windows(); test_savedata(); test_content_addons(argc>2 ? argv[2] : NULL); test_offline();
    puts("PASS: Metaphor system services");
    return 0;
}

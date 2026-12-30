/* Offline AppContent provider for the configured base-game profile.
 * No downloads, entitlement or license emulation. Add-ons are folders the title's configuration
 * names (BB_ADDCONT) or that lie in <user>/addcont; they are reported as installed and mounted as
 * /addcontN (see find_addons). The Old Hunters is Bloodborne's own case. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "runtime.h"
#include <dirent.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#define INVALID_ID ((int32_t)0x805a1000)
#define NOT_LOADED ((int32_t)0x805a1001)
#define PARAMETER ((int32_t)0x80d90002)
#define BUSY ((int32_t)0x80d90003)
#define NOT_FOUND ((int32_t)0x80d90005)
static unsigned refs, initialized, configured;
static uint32_t parameters[5];
static unsigned queries, lists;
static char title_id[16];
void runtime_content_set_title(const char *title) { snprintf(title_id,sizeof(title_id),"%s",title ? title : ""); }
void runtime_content_configure(const uint32_t values[5]) {
    if (refs || initialized || (values[0]!=1 && values[0]!=3)) {
        fputs("ERROR: invalid or late content profile\n",stderr); exit(1);
    }
    memcpy(parameters,values,sizeof(parameters)); configured=1;
}
static void require_provider(void) {
    if (!configured) { fputs("STOP: AppContent needs --content-profile\n",stderr); exit(21); }
}
/* System modules: every library this eboot imports is provided by the host
 * runtime, so loading one only tracks a reference count. AppContent (0xb4)
 * additionally requires the configured content profile. */
static unsigned module_refs[0x10000];
static ABI int32_t module_load(uint16_t id) {
    if (!id) return INVALID_ID;
    if (id==0xb4) require_provider();
    if (module_refs[id]==UINT32_MAX) { fputs("STOP: module reference overflow\n",stderr); exit(21); }
    ++module_refs[id];
    if (id==0xb4) { refs=module_refs[id]; printf("Runtime: AppContent host provider loaded; references=%u\n",refs); }
    else printf("Runtime: system module 0x%x loaded (host implementation)\n",id);
    return 0;
}
static ABI int32_t module_loaded(uint16_t id) {
    if (!id) return INVALID_ID;
    return module_refs[id] ? 0 : NOT_LOADED;
}
static ABI int32_t module_unload(uint16_t id) {
    int32_t result=module_loaded(id);
    if (result) return result;
    --module_refs[id];
    if (id==0xb4) { refs=module_refs[id]; if (!refs) initialized=0; }
    return 0;
}
static void require_loaded(void) {
    require_provider();
    if (!refs) { fputs("STOP: AppContent called before module load\n",stderr); exit(21); }
}
static ABI int32_t content_init(const unsigned char *init,unsigned char *boot) {
    require_loaded();
    if (!init || !boot) return PARAMETER;
    if (initialized) return BUSY;
    /* Only the reserved-zero init profile is implemented. */
    for (unsigned i=0;i<32;++i) if (init[i]) return PARAMETER;
    memset(boot,0,40); initialized=1;
    puts("Runtime: AppContent initialized; offline base-game profile");
    return 0;
}
static void require_initialized(void) {
    require_loaded();
    if (!initialized) { fputs("STOP: AppContent query before initialization\n",stderr); exit(21); }
}
static ABI int32_t param_int(uint32_t id,int32_t *out) {
    require_provider(); /* the PS4 answers this before sceAppContentInitialize too (shadPS4) */
    if (id>4 || !out) return PARAMETER;
    memcpy(out,&parameters[id],4); ++queries;
    printf("Runtime: AppContent parameter %u = %d\n",id,*out);
    return 0;
}
/* SceAppContentAddcontInfo: entitlement label (16 chars + NUL), padding, download status. */
#define LABEL_SIZE 17
#define ADDON_INSTALLED 4u
typedef struct { char label[LABEL_SIZE]; char padding[3]; uint32_t status; } AddonInfo;
/* The Old Hunters (SPEXPANSIONDLC03) is always reported installed for Bloodborne (BB_DLC=0 turns it
 * off): no add-on data is mounted, it needs only the entitlement, its data ships with patch 1.09.
 * Other add-ons come from two places:
 *  - BB_ADDCONT, folders separated by ':', each an add-on (sce_sys/param.sfo) or holding add-ons up
 *    to two levels down. The label is read from the param.sfo: CONTENT_ID from its 21st character;
 *    CATEGORY must be "ac" and TITLE_ID the game's.
 *  - <user>/addcont/<title id>/<entitlement label> (shadPS4's layout). */
#define OLD_HUNTERS "SPEXPANSIONDLC03"
#define MAX_ADDONS 64
typedef struct { char label[LABEL_SIZE]; char path[512]; } Addon;
static Addon addons[MAX_ADDONS];
static unsigned addon_count;
static int mounted[MAX_ADDONS];

/* A string of a param.sfo (little endian: header, entries of 16 bytes, key and data tables). */
static int sfo_string(const unsigned char *d,size_t size,const char *key,char *out,size_t out_size) {
    if (size<20 || memcmp(d,"\0PSF",4)) return 0;
    uint32_t keys,data,count;
    memcpy(&keys,d+8,4); memcpy(&data,d+12,4); memcpy(&count,d+16,4);
    for (uint32_t i=0;i<count && 20+16*(size_t)(i+1)<=size;++i) {
        const unsigned char *e=d+20+16*(size_t)i;
        uint16_t key_at; uint32_t length,data_at;
        memcpy(&key_at,e,2); memcpy(&length,e+4,4); memcpy(&data_at,e+12,4);
        const size_t name=(size_t)keys+key_at, value=(size_t)data+data_at;
        if (name+strlen(key)+1>size || memcmp(d+name,key,strlen(key)+1)) continue;
        if (value>size || length>size-value) return 0;
        snprintf(out,out_size,"%.*s",(int)length,(const char *)d+value);
        return 1;
    }
    return 0;
}
static void addon_add(const char *label,const char *path) {
    if (!*label || strlen(label)>=LABEL_SIZE || strlen(path)>=sizeof(addons->path) || addon_count==MAX_ADDONS) return;
    for (unsigned i=0;i<addon_count;++i) if (!strcmp(addons[i].label,label)) return;
    Addon *a=&addons[addon_count++];
    snprintf(a->label,sizeof(a->label),"%s",label);
    snprintf(a->path,sizeof(a->path),"%s",path);
}
static int addon_from_sfo(const char *folder) {
    char path[1100];
    snprintf(path,sizeof(path),"%s/sce_sys/param.sfo",folder);
    FILE *f=fopen(path,"rb");
    if (!f) return 0;
    unsigned char data[16384];
    const size_t size=fread(data,1,sizeof(data),f);
    fclose(f);
    char category[8]="",content[64]="",title[16]="";
    sfo_string(data,size,"CATEGORY",category,sizeof(category));
    sfo_string(data,size,"CONTENT_ID",content,sizeof(content));
    sfo_string(data,size,"TITLE_ID",title,sizeof(title));
    if (!strcmp(category,"ac") && strlen(content)>20 && (!title_id[0] || !strcmp(title,title_id))) addon_add(content+20,folder);
    return 1; /* a package folder: nothing to look for inside */
}
static void scan(const char *folder,int depth) {
    if (addon_from_sfo(folder) || depth>=2) return;
    DIR *d=opendir(folder);
    for (struct dirent *e; d && (e=readdir(d));) {
        if (e->d_name[0]=='.') continue;
        char path[1024];
        struct stat st;
        if ((size_t)snprintf(path,sizeof(path),"%s/%s",folder,e->d_name)<sizeof(path) && !stat(path,&st) && S_ISDIR(st.st_mode))
            scan(path,depth+1);
    }
    if (d) closedir(d);
}
static int by_label(const void *a,const void *b) { return strcmp(((const Addon *)a)->label,((const Addon *)b)->label); }
/* Rebuilt for every list; not while something is mounted (the mount numbers are list positions). */
static void find_addons(void) {
    for (unsigned i=0;i<addon_count;++i) if (mounted[i]) return;
    addon_count=0;
    const char *list=getenv("BB_ADDCONT");
    while (list && *list) {
        const size_t n=strcspn(list,":");
        char folder[1024];
        if (n && n<sizeof(folder)) { memcpy(folder,list,n); folder[n]=0; scan(folder,0); }
        list+=n+(list[n]==':');
    }
    char root[4096];
    snprintf(root,sizeof(root),"%s/addcont",runtime_file_user_dir());
    DIR *titles=opendir(root);
    for (struct dirent *t; titles && (t=readdir(titles));) {
        if (t->d_name[0]=='.') continue;
        int title=openat(dirfd(titles),t->d_name,O_RDONLY|O_DIRECTORY);
        DIR *labels=title>=0 ? fdopendir(title) : NULL;
        if (!labels && title>=0) close(title);
        for (struct dirent *l; labels && (l=readdir(labels));) {
            struct stat entry;
            if (l->d_name[0]=='.' || fstatat(dirfd(labels),l->d_name,&entry,0) || !S_ISDIR(entry.st_mode)) continue;
            char path[4096+600];
            snprintf(path,sizeof(path),"%s/%s/%s",root,t->d_name,l->d_name);
            addon_add(l->d_name,path);
        }
        if (labels) closedir(labels);
    }
    if (titles) closedir(titles);
    if (addon_count) qsort(addons,addon_count,sizeof(*addons),by_label);
}
static int old_hunters(void) {
    static const char *const ids[]={"CUSA00207","CUSA00208","CUSA00299","CUSA00900","CUSA01363","CUSA03014","CUSA03023","CUSA03173","CUSA03179"};
    const char *dlc=getenv("BB_DLC");
    if (dlc && !strcmp(dlc,"0")) return 0;
    for (size_t i=0;i<sizeof(ids)/sizeof(*ids);++i) if (!strcmp(title_id,ids[i])) return 1;
    return !title_id[0];
}
/* Without a list the count is returned, with one at most capacity entries are written. Never touch
 * unused list slots. */
static void list_add(void *list,uint32_t capacity,uint32_t *count,const char *label) {
    if (list && capacity) {
        if (*count>=capacity) return;
        AddonInfo info;
        memset(&info,'\0',sizeof(info)); memcpy(info.label,label,strlen(label));
        info.status=ADDON_INSTALLED;
        memcpy((unsigned char *)list+(size_t)*count*sizeof(info),&info,sizeof(info));
    }
    ++*count;
}
static ABI int32_t addon_list(uint32_t service,void *list,uint32_t capacity,uint32_t *hits) {
    require_initialized();
    if ((!capacity || !list) && !hits) return PARAMETER;
    if (service) { if (hits) *hits=0; return 0; } /* add-ons are those of service label 0 */
    find_addons();
    uint32_t count=0;
    const int builtin=old_hunters();
    if (builtin) list_add(list,capacity,&count,OLD_HUNTERS);
    for (unsigned i=0;i<addon_count;++i)
        if (!builtin || strcmp(addons[i].label,OLD_HUNTERS)) list_add(list,capacity,&count,addons[i].label);
    if (hits) *hits=count;
    if (count) printf("Runtime: AppContent add-ons reported installed: %u\n",(unsigned)count);
    ++lists; return 0;
}
/* Mounts take turns, a turn lasting until the mounting thread ends. Metaphor mounts each add-on on a thread of its own and
 * that thread then enters the mount in a table all of them share, without a lock (0x9773a0). On the PS4 a mount takes long enough
 * to keep them apart; here eight ended within 2 ms of each other and now and then damaged the heap ("A heap error is detected"
 * while a save was loading). A thread that lives on gives its turn up after BB_ADDCONT_TURN_MS (250; 0: no turns). */
static pthread_mutex_t turn_lock=PTHREAD_MUTEX_INITIALIZER;
static uint64_t turn_ticket,turn_since; /* 0: free */
static __thread uint64_t my_turn;
static void take_turn(void) {
    static uint64_t tickets;
    const char *env=getenv("BB_ADDCONT_TURN_MS");
    const long ms=env && *env ? strtol(env,NULL,10) : 250;
    if (ms<=0) return;
    for (;;) {
        pthread_mutex_lock(&turn_lock);
        const uint64_t now=runtime_wait_clock();
        if (!turn_ticket || turn_ticket==my_turn || now-turn_since>=(uint64_t)ms*1000000) {
            if (!turn_ticket || turn_ticket!=my_turn) turn_ticket=my_turn=++tickets;
            turn_since=now;
            pthread_mutex_unlock(&turn_lock); return;
        }
        pthread_mutex_unlock(&turn_lock);
        struct timespec nap={0,100000}; nanosleep(&nap,NULL);
    }
}
void runtime_content_thread_end(void) {
    if (!my_turn) return;
    pthread_mutex_lock(&turn_lock);
    if (turn_ticket==my_turn) turn_ticket=0;
    pthread_mutex_unlock(&turn_lock);
    my_turn=0;
}
/* The label is 16 characters and a zero; the mount point 16 bytes. */
static ABI int32_t addon_mount(uint32_t service,const char *label,char *point) {
    require_initialized();
    if (service>7 || !label || !point) return PARAMETER;
    if (service) return NOT_FOUND;
    take_turn();
    if (!addon_count) find_addons();
    for (unsigned i=0;i<addon_count;++i) {
        if (strncmp(label,addons[i].label,LABEL_SIZE-1)) continue;
        char guest[16];
        snprintf(guest,sizeof(guest),"/addcont%u",i);
        if (runtime_file_mount(guest,addons[i].path)) return BUSY; /* no free mount */
        mounted[i]=1;
        memset(point,0,16); memcpy(point,guest,strlen(guest));
        printf("Runtime: add-on %u mounted at %s\n",i,guest);
        return 0;
    }
    return NOT_FOUND;
}
static ABI int32_t addon_unmount(const char *point) {
    require_initialized();
    if (!point) return PARAMETER;
    for (unsigned i=0;i<addon_count;++i) {
        char guest[16];
        snprintf(guest,sizeof(guest),"/addcont%u",i);
        if (!mounted[i] || strncmp(point,guest,16)) continue;
        runtime_file_unmount(guest);
        mounted[i]=0;
        return 0;
    }
    return NOT_FOUND;
}
uintptr_t runtime_content_resolve(const char *name) {
    /* Bloodborne's scoped NIDs, then Metaphor's. */
    static const struct { const char *nid[2]; void *function; } exports[]={
        {{"g8cM39EUZ6o#M#N","g8cM39EUZ6o#V#W"},(void *)module_load},
        {{"fMP5NHUOaMk#M#N",NULL},(void *)module_loaded},
        {{"eR2bZFAAU0Q#M#N","eR2bZFAAU0Q#V#W"},(void *)module_unload},
        {{"R9lA82OraNs#c#d","R9lA82OraNs#L#M"},(void *)content_init},
        {{"99b82IKXpH4#c#d","99b82IKXpH4#L#M"},(void *)param_int},
        {{"xnd8BJzAxmk#c#d","xnd8BJzAxmk#L#M"},(void *)addon_list},
        {{"VANhIWcqYak#L#M",NULL},(void *)addon_mount},
        {{"3rHWaV-1KC4#L#M",NULL},(void *)addon_unmount},
    };
    for (size_t i=0;i<sizeof(exports)/sizeof(*exports);++i)
        for (int k=0;k<2;++k)
            if (exports[i].nid[k] && !strcmp(name,exports[i].nid[k])) return (uintptr_t)exports[i].function;
    return 0;
}
void runtime_content_report(void) {
    printf("Runtime: AppContent references=%u, initialized=%u, parameter queries=%u, list queries=%u\n",refs,initialized,queries,lists);
}

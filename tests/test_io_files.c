/* Overlay, large offsets, listings and add-on mounts of src/runtime_file.c, on the host.
 * Run with a scratch directory, on a case-sensitive volume to test the case-ignoring lookup:
 *   cc -std=c11 -Isrc -I. [-Dst_atim=st_atimespec -Dst_mtim=st_mtimespec -Dst_ctim=st_ctimespec on macOS] tests/test_io_files.c src/runtime_title.c */
#include "../src/runtime_file.c"
#include <assert.h>
#include <signal.h>
#include <sys/resource.h>

void runtime_memory_note_write(uintptr_t a,uint64_t n) { (void)a; (void)n; }
unsigned runtime_memory_trap_reasons(uintptr_t a) { (void)a; return 0; }
void *runtime_memory_io_begin(uintptr_t a,uint64_t n) { (void)a; (void)n; return NULL; }
void runtime_memory_io_end(void *t) { (void)t; }
/* runtime_file.c's close asks the sockets first; there are none here. */
int runtime_socket_close(int fd) { (void)fd; return -1; }
static int32_t guest_errno_value;
int32_t *runtime_errno(void) { return &guest_errno_value; }
int32_t runtime_guest_errno(int e) { return e; }
uintptr_t runtime_lookup(const RuntimeExport *t,size_t n,const char *s) { (void)t; (void)n; (void)s; return 0; }

static char root[512];
static const char *at(const char *rel) { static char p[4][1024]; static int i; i=(i+1)%4; snprintf(p[i],sizeof(p[i]),"%s/%s",root,rel); return p[i]; }
static void put(const char *rel,const char *text) { FILE *f=fopen(at(rel),"w"); assert(f); fputs(text,f); fclose(f); }
static int reads_as(const char *guest,const char *want) {
    char got[64]={0};
    int64_t fd=do_open(guest,0,0);
    if (fd<0) return 0;
    do_read((int)fd,got,sizeof(got)-1);
    do_close((int)fd);
    return !strcmp(got,want);
}

int main(int argc,char **argv) {
    assert(argc==2);
    snprintf(root,sizeof(root),"%s",argv[1]);
    mkdir(at("game"),0755); mkdir(at("update"),0755); mkdir(at("game/sce_sys"),0755); mkdir(at("update/sce_sys"),0755);
    put("game/a.bin","game a"); put("update/a.bin","update a"); put("game/b.bin","game b"); put("update/new.cpk","new");
    put("game/sce_sys/param.sfo","old"); put("update/sce_sys/param.sfo","new"); put("game/sce_sys/icon","icon");
    put("game/Mixed.Name","mixed"); put("game/c.bin","game c"); put("update/C.BIN","update c");
    setenv("BB_UPDATE_DIR",at("update"),1);
    runtime_file_configure(at("game"),at("user"));

    assert(reads_as("/app0/a.bin","update a"));
    assert(reads_as("/app0/b.bin","game b"));
    assert(reads_as("a.bin","update a"));
    assert(reads_as("/hostapp/a.bin","update a"));
    assert(reads_as("/app0/sce_sys/param.sfo","new"));
    assert(reads_as("/app0/sce_sys/icon","icon"));
    assert(reads_as("/app0/mixed.name","mixed"));
    assert(reads_as("/APP0/a.bin","")==0);
    assert(reads_as("/app0/C.bin","update c"));   /* the update wins although the case differs */
    assert(reads_as("/app0/SCE_SYS/PARAM.SFO","new"));
    GuestStat st;
    assert(do_stat("/app0/new.cpk",&st)==0 && st.size==3);
    assert(do_stat("/app0/nothing",&st)==-ENOENT);
    assert(do_access("/app0/B.BIN",0)==0);
    assert(do_open("/app0/a.bin",1,0)==-EROFS);
    assert(do_open("/app0/../x",0,0)==-EACCES);

    /* Listing: both folders, each name once. */
    static char buffer[4096];
    int64_t fd=do_open("/app0",0x20000,0);
    assert(fd>=3);
    int names=0,a=0,news=0,c=0;
    for (int64_t n; (n=do_getdents((int)fd,buffer,512,NULL))>0;)
        for (int64_t o=0;o<n;) {
            uint16_t len; memcpy(&len,buffer+o+4,2);
            const char *name=buffer+o+8;
            if (name[0]!='.') { ++names; a+=!strcmp(name,"a.bin"); news+=!strcmp(name,"new.cpk"); c+=!strcasecmp(name,"c.bin"); }
            o+=len;
        }
    do_close((int)fd);
    assert(names==6 && a==1 && news==1 && c==1); /* a.bin b.bin new.cpk sce_sys Mixed.Name C.BIN */

    /* A sparse file past 4 GB: size, pread and lseek+read. */
    int h=open(at("game/big.cpk"),O_WRONLY|O_CREAT,0644);
    assert(h>=0);
    const int64_t far=(int64_t)5<<30;
    assert(pwrite(h,"deep",4,far)==4); close(h);
    assert(do_stat("/app0/big.cpk",&st)==0 && st.size==far+4);
    fd=do_open("/app0/BIG.CPK",0,0);
    assert(fd>=3);
    char got[8]={0};
    assert(do_pread((int)fd,got,4,far)==4 && !strcmp(got,"deep"));
    assert(do_lseek((int)fd,-4,SEEK_END)==far);
    memset(got,0,sizeof(got));
    assert(do_read((int)fd,got,8)==4 && !strcmp(got,"deep"));
    assert(do_fstat((int)fd,&st)==0 && st.size==far+4);
    do_close((int)fd);
    unlink(at("game/big.cpk"));

    /* Many open files. */
    int fds[600];
    for (int i=0;i<600;++i) { fds[i]=(int)do_open("/app0/a.bin",0,0); assert(fds[i]>=3); }
    for (int i=0;i<600;++i) assert(do_close(fds[i])==0);

    /* Writable mounts. */
    fd=do_open("/download0/f",0x202,0644);
    assert(fd>=3 && do_write((int)fd,"x",1)==1 && do_close((int)fd)==0);
    assert(reads_as("/download0/f","x") && reads_as("/temp0/f","")==0);

    /* A read-only mount (save data) refuses every write and still reads. */
    assert(!runtime_file_mount("/savedata1",at("save")) && !mkdir(at("save"),0755));
    put("save/s","old");
    runtime_file_mount_read_only("/savedata1");
    assert(reads_as("/savedata1/s","old"));
    assert(do_open("/savedata1/s",1,0)==-EROFS && do_open("/savedata1/t",0x202,0644)==-EROFS);
    assert(do_rename("/savedata1/s","/savedata1/t")==-EROFS && do_rename("/download0/f","/savedata1/f")==-EROFS);
    assert(do_truncate("/savedata1/s",0)==-EROFS && path_op("/savedata1/d",0,0)==-EROFS && path_op("/savedata1/s",2,0)==-EROFS);
    assert(!runtime_file_read_only("/savedata10/s") && !runtime_file_read_only("/download0/f"));
    assert(!runtime_file_mount("/savedata1",at("save"))); /* mounted again: writable */
    fd=do_open("/savedata1/s",1,0);
    assert(fd>=3 && do_write((int)fd,"new",3)==3 && do_close((int)fd)==0 && reads_as("/savedata1/s","new"));
    runtime_file_unmount("/savedata1");
    /* Places for every add-on and save slot at once. */
    for (int i=0;i<64+16;++i) { char guest[24]; snprintf(guest,sizeof(guest),"/many%d",i); assert(runtime_file_mount(guest,at("game"))==0); }
    assert(reads_as("/many79/b.bin","game b"));
    for (int i=0;i<64+16;++i) { char guest[24]; snprintf(guest,sizeof(guest),"/many%d",i); runtime_file_unmount(guest); }

    /* A save that cannot be written in full leaves the old one, closed or left open (BB_SAVE_STRICT). */
    mkdir(at("save"),0755); put("save/data","old save");
    assert(runtime_file_mount("/savedata0",at("save"))==0);
    static char big[16384];
    struct rlimit all, small;
    getrlimit(RLIMIT_FSIZE,&all); small=all; small.rlim_cur=4096;
    signal(SIGXFSZ,SIG_IGN);
    for (int closed=0;closed<2;++closed) {
        fd=do_open("/savedata0/data",0x601,0777);
        assert(fd>=3);
        assert(setrlimit(RLIMIT_FSIZE,&small)==0);
        assert(do_write((int)fd,big,sizeof(big))==-EFBIG);
        assert(setrlimit(RLIMIT_FSIZE,&all)==0);
        if (closed) assert(do_close((int)fd)==-EFBIG);
        assert(reads_as("/savedata0/data","old save"));
    }
    fd=do_open("/savedata0/data",0x601,0777);
    assert(fd>=3 && do_write((int)fd,"new save",8)==8 && do_close((int)fd)==0);
    assert(reads_as("/savedata0/data","new save"));
    runtime_file_unmount("/savedata0");
    puts("PASS: overlay, case, listing, large offsets, open files, read-only, failed saves");
    return 0;
}

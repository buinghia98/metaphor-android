/* Add-on mounts take turns (src/runtime_content.c, take_turn): what each mounting thread does after its mount, up to its end,
 * never overlaps another's. Without turns (BB_ADDCONT_TURN_MS=0) it does. */
#undef NDEBUG
#include <assert.h>
#include <stdatomic.h>
#include "../src/runtime_content.c"
const char *runtime_file_user_dir(void) { return "/nonexistent"; }
int runtime_file_mount(const char *guest,const char *host) { (void)guest; (void)host; return 0; }
void runtime_file_unmount(const char *guest) { (void)guest; }
static _Atomic int inside,overlaps;
static void *mount_one(void *p) {
    char point[16];
    assert(!addon_mount(0,addons[(size_t)p].label,point));
    if (atomic_fetch_add(&inside,1)) ++overlaps;
    struct timespec nap={0,2000000}; nanosleep(&nap,NULL); /* the game's table */
    atomic_fetch_sub(&inside,1);
    runtime_content_thread_end();
    return NULL;
}
static int run(void) {
    pthread_t t[8]; overlaps=0;
    for (size_t i=0;i<8;++i) assert(!pthread_create(&t[i],NULL,mount_one,(void *)i));
    for (int i=0;i<8;++i) pthread_join(t[i],NULL);
    return overlaps;
}
int main(void) {
    refs=1; initialized=1; configured=1; addon_count=8;
    for (int i=0;i<8;++i) snprintf(addons[i].label,LABEL_SIZE,"ADDON%011d",i);
    assert(run()==0);
    setenv("BB_ADDCONT_TURN_MS","0",1); assert(run()>0);
    setenv("BB_ADDCONT_TURN_MS","30",1); /* a thread that lives on: two mounts in a row pass at once, the others after 30 ms */
    char point[16]; assert(!addon_mount(0,addons[0].label,point) && !addon_mount(0,addons[1].label,point));
    assert(run()==0);
    puts("addon turns: ok"); return 0;
}

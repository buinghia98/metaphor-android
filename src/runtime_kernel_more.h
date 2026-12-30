/* libkernel/libScePosix additions for Metaphor (included by runtime.h). */
#include <pthread.h>
const char *runtime_canonical_nid(const char *name);
uintptr_t runtime_kernel_more_resolve(const char *name);
uintptr_t runtime_event_flag_resolve(const char *nid);
uintptr_t runtime_socket_resolve(const char *nid);
uintptr_t runtime_localtime_resolve(const char *nid);
uintptr_t runtime_module_info_resolve(const char *nid);
uintptr_t runtime_posix_extra_resolve(const char *nid);
uintptr_t runtime_posix_extra_data(const char *nid);
int runtime_socket_close(int fd);
void runtime_module_add(uint64_t base, uint64_t size, uint64_t eh_frame_hdr);
void runtime_module_segment(uint64_t address, uint64_t size, uint64_t flags);
void runtime_module_load(uint64_t image, const char *aot);
uint64_t runtime_eh_frame_size(const unsigned char *at, uint64_t limit);
int runtime_thread_current_priority(void);
int runtime_thread_sched(void *thread, int32_t *policy, int32_t *priority, int set);
int runtime_thread_name(void *thread, char out[32]);
int runtime_thread_cancel(void *thread);
void runtime_thread_testcancel(void);
void runtime_thread_cancel_cond(pthread_cond_t *cond);
void runtime_thread_dtors(void);

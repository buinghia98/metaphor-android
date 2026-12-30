/* One place for runtime.c to ask the newer libkernel/libScePosix tables. */
#include "runtime.h"
uintptr_t runtime_kernel_more_resolve(const char *name) {
    static uintptr_t (*const tables[])(const char *)={runtime_event_flag_resolve,runtime_socket_resolve,
        runtime_localtime_resolve,runtime_module_info_resolve,runtime_posix_extra_resolve};
    for (size_t i=0;i<sizeof(tables)/sizeof(*tables);++i) {
        const uintptr_t found=tables[i](name);
        if (found) return found;
    }
    return 0;
}

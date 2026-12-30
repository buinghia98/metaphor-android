// The Mac has no futex: for host tests only (tests/run_scene_mac.sh) a wait polls.
#pragma once
#include <cerrno>
#include <sys/syscall.h>
#include <unistd.h>

#define SYS_futex 0
#define FUTEX_WAIT_PRIVATE 0
#define FUTEX_WAKE_PRIVATE 1

inline long bb_mac_futex(const void*, int op, unsigned, const void*, const void*, int) {
    if (op == FUTEX_WAIT_PRIVATE) {
        usleep(50);
        errno = EAGAIN;
        return -1;
    }
    return 0;
}
#define syscall(number, ...) bb_mac_futex(__VA_ARGS__)

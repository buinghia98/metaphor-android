// What the renderer's threads use of Linux and macOS lacks: host tests only (tests/run_scene_mac.sh),
// where threads are neither pinned nor lowered.
#pragma once
#include <cstdint>
#include <ctime>
#include <pthread.h>
#include <sched.h>
#include <sys/resource.h>
#include <sys/types.h>
#include <unistd.h>

struct cpu_set_t {
    std::uint64_t bits;
};
#define CPU_SETSIZE 64
#define CPU_ZERO(s) ((s)->bits = 0)
#define CPU_SET(c, s) ((s)->bits |= 1ull << (c))
#define CPU_COUNT(s) __builtin_popcountll((s)->bits)
#define CPU_EQUAL(a, b) ((a)->bits == (b)->bits)
#define SCHED_IDLE SCHED_OTHER
#define CLOCK_MONOTONIC_COARSE CLOCK_MONOTONIC
inline int sched_getaffinity(pid_t, std::size_t, cpu_set_t*) { return -1; }
inline int sched_setaffinity(pid_t, std::size_t, const cpu_set_t*) { return -1; }
inline int sched_setscheduler(pid_t, int, const sched_param*) { return -1; }
inline pid_t gettid() {
    std::uint64_t id = 0;
    pthread_threadid_np(nullptr, &id);
    return static_cast<pid_t>(id);
}

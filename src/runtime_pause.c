// SPDX-License-Identifier: GPL-2.0-or-later
/* Maps the app's page of pauses (runtime_pause.h) before anything reads a clock, and hands it to the other libraries. */
#define _GNU_SOURCE
#include "runtime.h"
#include "runtime_pause.h"
#include "guest_cpu.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#ifndef _WIN32
#include <sys/mman.h>
#include <unistd.h>

__attribute__((constructor(101))) static void map_page(void) {
    const char *path = getenv("BB_PAUSE_FILE");
    if (!path || !*path) return;
    const int fd = open(path, O_RDWR | O_CLOEXEC);
    void *page = MAP_FAILED;
    if (fd >= 0) {
        page = mmap(NULL, RUNTIME_PAUSE_BYTES, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        close(fd);
    }
    if (page == MAP_FAILED || ((RuntimePausePage *)page)->magic != RUNTIME_PAUSE_MAGIC) {
        fprintf(stderr, "Runtime: no page of pauses: the game's clock runs on while it is paused\n");
        if (page != MAP_FAILED) munmap(page, RUNTIME_PAUSE_BYTES);
        return;
    }
    runtime_pause_page = page;
    runtime_pause_page->saving = 0; /* a game that started itself again */
    guest_cpu_set_paused_ticks(&runtime_pause_page->ticks);
}
#endif
/* For the GPU library, which has its own copy of the header's weak names. */
uint64_t runtime_pause_ns(void) { return runtime_paused_ns(); }
uint64_t runtime_pause_ticks(void) { return runtime_pause_page->ticks; }

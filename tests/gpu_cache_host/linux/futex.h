// Host stand-in (tests/test_texture_reuse.cpp): the headers of the GPU side name futexes; the test waits on none.
#pragma once
#ifndef SYS_futex
#define SYS_futex 0
#endif
#define FUTEX_WAIT_PRIVATE 0
#define FUTEX_WAKE_PRIVATE 1

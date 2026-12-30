/* runtime_sema_fast.c: kernel semaphores on futexes (BB_FAST_SEMA=1), and the futex calls themselves. */
#pragma once
#include <stdatomic.h>
#include <stdint.h>

/* Sleeps while *word == expect, to the monotonic deadline in ns (0: no end). Returns ETIMEDOUT or 0 (spurious too). */
int runtime_futex_wait(atomic_uint *word,uint32_t expect,uint64_t deadline);
void runtime_futex_wake(atomic_uint *word,int all);
uint64_t runtime_sema_clock(void);

int32_t fast_sema_create(uint32_t *out,uint32_t attr,int32_t initial,int32_t maximum);
int32_t fast_sema_wait(uint32_t id,int32_t need,uint32_t *timeout,int block);
int32_t fast_sema_signal(uint32_t id,int32_t count);
int32_t fast_sema_cancel(uint32_t id,int32_t count,int32_t *waiters);
int32_t fast_sema_delete(uint32_t id);
int fast_sema_peek(uint32_t id,int32_t *count,int32_t *maximum,unsigned *waiters);
void fast_sema_report(void);

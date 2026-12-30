# libkernel / libScePosix for Metaphor (branch `kernel`)

## Done
- **NIDs were not found at all**: the hand-written tables spell them with Bloodborne's library letters (`#p#J`, `#I#J`); Metaphor's are
  `#z#V`, `#d#V`, ... (2 of 538 unresolved names matched). `runtime_canonical_nid` (runtime.c) turns a name into the tables' spelling;
  libc's own `#q#q` entries are left out, so nothing the game's libc exports is taken over (checked: 0 of 512 bound imports).
  This also switches on the other modules' tables (services, audio, pad, save data, ...).
- Event flags; offline sockets and select (descriptors 960..1023); UTC/local time; thread names, scheduling parameters,
  deferred `pthread_cancel`; POSIX rwlocks; mutexattr protocol; getdents, chmod, utimes; mlock; sanitizer and heap-trace queries;
  `__progname`; thread_local destructors at thread end.
- Module information for unwinding: `probe.c` reports modules and segments, `.eh_frame_hdr` comes from the translated program's
  `bbr_eh_frame_hdr`.
- Semaphore options and rwlock attributes no longer stop the run.
- All 185 libkernel/libScePosix/sysmodule/LibcInternalExt NIDs of eboot, libc, Fios2 and NpCppWebApi have a handler (checked by script).

## Tested
- `tests/test_kernel_more.c` on the Mac (command in its head): event flags, sockets, time conversion, module info. Passes.
- Everything else only compiled (NDK clang, -Werror; `runtime_ajm.c` not: LibAtrac9 is not in the worktree). Not linked, not run.

## Closed since (branch `cpu2-open`)
- Join and detach as on the PS4 (not Bloodborne; `BB_THREAD_JOIN_RULES=0` off): a joined thread answers ESRCH (the program
  detaches threads it has just joined, +0x104cb6a/+0x104cb77: the host's `pthread_detach` of a joined thread was undefined,
  bionic ends the process for one); `scePthreadDetach` no longer waits for the thread's start (that undid the creator-first
  order); `pthread_join` is a cancellation point. Test: `tests/test_thread_start.c`.
- Cancellation: the program imports POSIX `pthread_cancel` only (one call, +0x131d94d); of the POSIX calls it imports that
  block, condition waits, `nanosleep`, `select` and now `pthread_join` act on it.
- Loopback connections: no code refers to the program's `socket`, `bind`, `listen` or `accept` imports (read from the code,
  and the three modules call none), so there are no sockets of its own to connect. Nothing to do.
- Event-flag priority order: the program creates its event flags at one place (+0x104c903), attribute 0x11 (FIFO, one
  waiter); the modules create none. The order is never used.
- `sceKernelInternalMemoryGetModuleSegmentInfo`: libc (+0x2c30e, +0x2c73f) stops unless the answer is 0, and takes a first
  word of 0 as "no region" (read from its code). Our answer takes that path.
- Bloodborne's address in `runtime_kernel.c` (the assertion bypass) applies to Bloodborne only; the call-site diagnostics
  take the running title's code range.

## Open
- Priorities are recorded only: the PS4's fixed priorities need a real-time class that an app does not get.
- `sceKernelWaitSema`, `sceKernelWaitEventFlag` and file reads do not act on a cancellation: whether the PS4 does is not
  known. Check on the device (below).
- Segment protection bits in module info: the kernel's CPU bits, a guess; only our own `__elf_phdr_match_addr` reads them.

## To try on the device
- The line "unwind tables known for N of 4 modules" must not appear (it means `bbr_eh_frame_hdr` was not found through `BB_AOT`).
- A C++ exception thrown and caught (libc's unwinder, translated landing pads).
- libc's and Fios2's initializers, then any "STOP:" line.
- `grep "guest thread .*cancel"` in the log: every "cancel asked" should be followed by "cancelled" for the same thread, or
  the thread had already finished its work. An "asked" with a hang after it: the thread waits in a kernel semaphore or event
  flag, which then needs the cancellation point too.

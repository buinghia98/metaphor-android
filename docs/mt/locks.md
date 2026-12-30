# The game's own locks on ARM

The game is translated without x86's order of stores (docs/mt/recomp.md, "Memory order"). Most of its threads meet in library mutexes,
which are right. A lock of the game's own is right only if it is given back with an exchange or a locked instruction, not with a plain store.

## The freeze of 2026-12-30 (app 0.9.2, after about 8 minutes, music went on)
- Seen on the device: the main thread waits without a limit in PhysX's `Sync::wait` (`+0x131d670`), its "done" never set. Both PhysX workers
  sleep. GPU, renderer and job threads idle. No pause had happened (page of pauses all zero). A setting changed in the menu at that moment
  had not been read yet.
- One worker's job list held entries without a job, its list of free entries went round in a circle: two threads had changed a list at once.
- Cause: PhysX's list (`+0x131d500` put, `+0x131d540` take, `+0x131d580` take all; head at 0, lock at 8) takes its lock with `xchg` and gives
  it back with `mov dword [rdi+8], 0`. Translated: `str x9,[x10]`, `str wzr,[x10,#8]`. On ARM the second may be seen before the first.
- Fix: `src/runtime_physx_lists.c` wraps the three functions (`guest_cpu_wrap`) with a lock given back with release order. The log says
  `Physics lists: 3 of 3 functions keep their order`. `BB_PHYSX_LISTS=0` turns it off. No new translation is needed.
- Test: `tests/test_physx_lists.cpp`, the game's translated functions on 6 threads (Mac): without the fix an entry comes twice after
  1,300 to 1,800 calls (three runs); with it none in 36 million calls. A long session on the device has not been seen yet.

## The game's other locks (read from the program, not tested)
Every `xchg`, `lock` and `mfence` of the program was looked at: about 25 places. The other small helpers (`+0x115a990..0x115a9d0`,
`+0x10756c0..0x1075a00`, `+0x1096e00..0x1096e20`, `+0x131d1b0..0x131d1f0`) store with an exchange or a locked instruction, so they are right.
Flags that are set with a plain store and no lock at all cannot be found this way. If a freeze or odd data comes again: translate with `--tso`.
The other modules (libc and the like) were not looked at.

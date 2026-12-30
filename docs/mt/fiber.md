# libSceFiber on the translated runtime

Files: `src/runtime_fiber.c` (the six imports), `src/runtime_fiber_switch.S` (host stack switch), `guest_cpu_context_*` in `cpu/guest_cpu_aot.cpp`.
Checks, error codes, object layout and states follow shadPS4 `fiber.cpp`.

## Design
- Translated code keeps locals and return addresses on the host stack and holds a `GuestState*`. So a started fiber has an *execution*: its own host
  stack and its own engine context (GuestState, depth). A switch changes the current context and the host stack; no guest register is copied.
- Guest stack = the context memory the game gave (entry starts at its end). A fiber without context runs below the thread's guest rsp at
  `sceFiberRun`, and starts anew at its entry after each switch away.
- Host stacks: 2 MiB (`BB_FIBER_HOST_STACK_KB`) plus a 64 KiB guard, low memory, pooled, never unmapped. Taken at first entry; given back by
  `sceFiberFinalize`, or when `_sceFiberInitializeImpl` reuses the object or its context memory.
- A fiber left behind becomes Idle only after the switch, by whoever runs next, so no other thread can enter a stack still in use.

## Invariants
- **Thread-locals across a switch**: the compiler may keep a thread-local's address (from the thread pointer) in a register or stack slot; after a
  switch that is another thread's. Code on a fiber stack that can span a switch reads them through noinline functions (`get_run`, `NoteGuestRsp`,
  `GuestRspAtHostCall`). Any new host function that calls guest code and then uses a thread-local (also `errno`) must do the same.
- **Guest TCB (GS base)** belongs to the thread: `guest_cpu_context_enter` copies `gs_cached`/`fs_cached` into the context entered.
- **x18** is not saved (per thread: Android's shadow call stack). **FPCR** is per fiber (rounding mode set by the game); new fibers of SDK >= 3.50
  start with MXCSR 0x9fc0 / FCW 0x37f and flush-to-zero.
- **Stack canaries**: the guard value is per process, so a frame may be checked on another thread.
- **Signals**: the alternate stack is per thread and unaffected. A fiber host-stack overflow hits the guard and is reported by probe.c as a
  thread stack overflow. The guest context signature (shadPS4's) is checked at each switch out.
- **Unwinding**: nothing unwinds across a fiber's first frame (units are nounwind; CFI marks the end). Guest longjmp and exceptions stay inside one
  fiber, as on the PS4. An entry that returns stops the game.
- A host function that calls back into the guest while holding a host lock must not be switched away from: the lock would change threads.
- `pthread_exit` inside a fiber: `guest_cpu_abandon` restores the thread's own context; that fiber stays in Run and is lost.

## Tested (ARM64 Mac, `tests/run_fiber_test.sh`)
- `test_fiber.c`, stand-in guest CPU: argument errors, run/switch/return values, self, no nested run, contextless fibers, FPCR, overflow and
  entry-return stops; 400 fibers on 8 threads with switches from nested host frames, three passes over the same memory.
- `test_fiber_aot.cpp`, the real engine and host-call path with hand-written units (macOS shim for Linux calls): 200 fibers on 6 threads,
  8-argument import, guest stack, callee-saved register, TCB follows the thread.
- Android (NDK 29): `libbbcpu.so`, `runtime_fiber.c`, the switch and the stand-in test compile. Not run. `build.sh`/`build_bionic.sh` not run.

## Open: needs the device
- Build: `<ndk29 clang for android30> -std=c11 -O2 -pthread -Isrc tests/test_fiber.c src/runtime_fiber.c src/runtime_fiber_switch.S -o out/ndk/fiber-test`
  (built and compiled clean on the Mac).
- `adb push out/ndk/fiber-test /data/local/tmp/ && adb shell /data/local/tmp/fiber-test`: expect it to end without a
  failed assertion (the same checks as on the Mac).
- In the game's log: no `STOP: fiber` and no stack overflow report. A host stack overflow in a fiber (deep recursion in
  translated code) is reported as one: raise `BB_FIBER_HOST_STACK_KB` (2048).

## Open: cannot be closed
- Not imported, so not done: attach-context variants, `sceFiberGetInfo`, rename, context size check.
- Guesses: an entry that returns and a damaged context signature end the game (shadPS4 does; the PS4's behaviour was not checked).

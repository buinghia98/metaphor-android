# Translator on Metaphor 1.09 (branch `recomp`)

## Done
- Full translation: 0 units with a trap (was 21), 0 lift failures, 0 unresolved table jumps (was 2); the library links.
- AVX masked moves (LLVM masked load/store: one branch a lane, masked-out memory is not touched) and PCMPESTRx/PCMPISTRx
  (`helpers/bbr_pcmpstr.c`, linked in with the x87 helpers) are lowered.
- Jump tables: a byte index bounds a table to 256; vector instructions may stand between `cmp` and `ja`; a table scanned
  without a bound no longer yields a case inside an instruction. Before, 9 such tables did, and one real case of a libc.prx
  switch was not an entry at all.

## Tested (Mac only, nothing on a device)
- `tests/run_recomp_x86_ops.sh <build dir> 400`: the lifter and the AArch64 lowering against Intel's definition, about 3.4 million
  checks: every imm8, SSE and VEX, ECX, XMM0, flags; masked moves across a PROT_NONE page. A deliberate bug is caught.
- The kept cases of all 1668 tables lie on instruction boundaries of a linear disassembly.

## The inherited assumptions, scanned over the 6.5 million instructions
- No FMA, AVX2 or BMI2 (BMI1, MOVBE, F16C and AVX are used and lowered). No `vzeroupper`.
- Callee-saved registers trusted across calls: holds. The exceptions are the two longjmps and the unwinder's context restore
  in libc.prx, which leave through the return-address check.
- Flags dead across calls and returns: no function reads flags at entry, no call site reads them after the call.
- Red zone: 241 functions use it; the runtime already calls guest code 128 bytes below.

## Open
- x87 runs in double precision (FEX's reduced mode, hard-wired). The eboot has 4 functions with u64 to float timer code; libc.prx
  has 156 with x87, mostly printf/scanf on `long double`: last digits of long conversions may differ from the PS4.
  Full 80-bit precision needs the F80 arithmetic ops lowered.
- MXCSR: the game sets 0x9FC0 (flush-to-zero and denormals-are-zero, round to nearest); FPCR.FZ does both. DAZ alone would be
  ignored on AArch64; no such use was seen.
- Memory order: translated without x86 TSO, as for Bloodborne. The eboot has only about 22 locked or exchanging instructions, so
  it mostly syncs through library mutexes, but any plain-store release or flag of its own has no barrier on ARM. One such lock froze the game: docs/mt/locks.md.
- 47 tables (33 functions) are still scanned without a bound; those functions get granular entries.

## For the main session on the device
- Rebuild the library with the usual command. A thread-order bug (hang or bad data that moves about) should first be tried with
  `--tso`. A `aot-misses.log` entry should be reported with its offset.

## Untranslated code (checked 2026-12-29, on the Mac)

What happens on a jump to an address with no unit (`cpu/guest_cpu_aot.cpp`): first a granular entry (33 functions, any instruction),
then, new, a resume entry (every call-return address; the library was built with them and the runtime did not use them;
`BB_AOT_RESUME=0` turns it off; the first 32 uses are logged as "continued at this call-return address"). Anything else stops the
game with exit 22: a `STOP:` line with the address, kind, thread and callers, and a line in `aot-misses.log` that
`--extra-entries` reads. There is no interpreter. So a miss at an ordinary instruction in the middle of a function is still fatal.

Misses seen in the device logs so far: none.

Static check of the entry set against the whole linked image (all four modules):
- Relocations into executable segments: 148,535. 115,134 are unit entries; the other 33,401 point at data kept there (strings, tables).
- `lea reg,[rip+x]` into code: 8,031 are entries; 1 is a label inside its own function (no call); 1 was missing.
- Missing: `+0x14aafb0`, the eboot's destructor runner. It has no FDE and lies past the last FDE function; the entry point
  hands it to `atexit`, so an `exit()` would have stopped with a miss. The translator now takes a pointer outside the FDE range
  when a frame-pointer prologue stands there. The one new unit is the only change of the unit table (160,025 to 160,026).
- Exports of the three system modules (44,888 functions): all entries. Module init functions: entries.
  `DT_FINI` of the modules is not (only an unload would run it).
- Code bytes in no function, otherwise: padding and strings.
- `jmp reg`: 2,847, of which 1,668 are resolved tables; no table-like one has an epilogue's `pop rbp` before it.
- Landing pads (47,509) and setjmp returns are units already. The add-on folders and the update hold no code module; the
  game's three `.prx` are all linked into the image.

Not covered by any static check: an address the program computes itself, and a table bound read wrongly (none known).

### Translating again (Mac, about 100 s with 4 jobs, 4 GB of memory)

From a folder with `data/` (the worktree of `recomp`), with a `bb-recomp` built from this tree:

    bb-recomp --elf data/out/eboot.elf --boot data/out/boot-linked.bin --prx-dir data/game/sce_module --target aarch64 \
        --resume-entries --jobs 4 --ndk <main folder>/.local-deps/ndk29 --so <out>/libmtaot.so

The runtime part (resume fallback, clearer STOP line) works with the library already on the device.


### The standard library, and the build on the phone

- The library with the added entry is made by the command above (99 s with 4 jobs on the Mac). Its stamp:
  `python3 tools/mt/aot_stamp.py <out>/libmtaot.so <out>/libmtaot.json <data/out/boot-linked.bin>`.
- The app's Rebuild Tool is this repository's `tools/recomp`, so it gets the same entry once it is built again:
  `BB_JOBS=4 tools/mt/build-recomp-android.sh`, then `tools/mt/build-apk.sh`. The app now passes `--resume-entries`, as
  the computer's build does, so a library made on the phone has the fallback too. Such a build on a phone has not been
  run; a library already built there stays as it is until it is built again.

# libSceZlib and libSceJson2

## Done
- `src/runtime_zlib.c`: the five sceZlib calls, after shadPS4's zlib.cpp: one worker thread, request numbers from 1, output at most 64 KB
  in multiples of 2 KB, zlib-format input. Linked with `-lz` (added to `build.sh` and `tools/android/build_bionic.sh`).
- `src/runtime_json.c`: all 44 libSceJson2 imports (7 of the program, 37 of libSceNpCppWebApi), with a working String, Value, Array, Object,
  parser and serializer. Layouts are in the file's head comment.
- `src/import_names_mt_json.inc` (one include line in `import_names.inc`), two resolve calls in `runtime.c`.

## What the program does with zlib (eboot 1.09)
- One wrapper (0xf72760, called from 0xf65340): copies the input into a 128 KB work buffer, inflates into its second half with room 64 KB,
  waits without a timeout, takes the result and compares only the LENGTH with the expected one; the status is not looked at.
- No call of sceZlibInitialize or sceZlibFinalize was found in the program (imported, but no direct reference to their stubs).

## Guesses
- WaitForDone's timeout is in milliseconds (shadPS4); the program passes none.
- After a failed inflate the length is what zlib produced (shadPS4 leaves the room's size, which the program would take for good data
  when 64 KB were expected).
- Json: a getter of another type gives zero or empty; object members are kept and written sorted by name; the parse error number.

## Tested (on the Mac)
- `tests/test_zlib.c`: argument and state errors, timeouts, cut, spoiled and random input, 1800 requests from 6 threads with random,
  repetitive and zero data against the host's zlib, Finalize with a waiter; also with AddressSanitizer and ThreadSanitizer.
- `tests/test_json.c`: the exports as the web module uses them, round trip, bad and cut input, with AddressSanitizer and UBSan.
- Compiled only: with the NDK for aarch64 Android (not run). Not run against the game or the web module itself.

## To try on the device
- Whether the log shows "zlib: inflate thread started" before data is loaded. If loading fails instead and no such line appears, the
  program inflates without Initialize: then look at what sceZlibInflate returns there.
- "Json initialized" at start, and no stop on any libSceJson2 or libSceZlib import.

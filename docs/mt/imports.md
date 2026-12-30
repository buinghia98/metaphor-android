# System functions: what the game imports and what answers (audit, 2026-12-29)

Metaphor 1.09. Read from the code and the sources; nothing here was run on a device.

## Coverage
- The linked image has 1050 imports: 512 are served by the game's own modules, 538 by our runtime and GPU library.
  **All 538 have a handler** (checked by matching names and NIDs against `src/runtime*.c` and the built GPU sources), so the
  `STOP: first unsupported PS4 import` trap is not expected from any of them.
- What can still hurt is a handler that answers too little. Call sites were read for save data, the dialogs, NP, trophies,
  system events and parameters. Imports made only by the modules (libc, Fios2, NpCppWebApi) were not followed to their call sites.
- libSceGnmDriver: 113 imports, 21 with a call site in the program; the one stub (`sceGnmFlushGarlic`) has none.

## Fixed in this audit
- Save data: a file that could not be written in full (full storage) is thrown away and the old one stays. The program tests
  `sceKernelWrite` only for a negative answer (0x7e955c), so a short write was committed over the good save. `BB_SAVE_STRICT=0`.
- Mounts: 16 places were shared by 5 fixed mounts, the add-ons (mounted at start and kept) and the save slots. With about a
  dozen add-ons no save could be mounted, and `sceSaveDataMount2` still answered success. Now 96 places, and it fails openly.

## What remains, by weight
1. Saves lie in the app's private storage (tools/mt/app, `allowBackup="false"`): removing the app removes them. No export.
2. Thread stacks and records are never freed (`runtime_thread.c`, `runtime_low_map`). Each save, load and movie makes
   threads (53 in one run of under 2 minutes, most at start). Slow growth of memory in a long session; not measured.
3. SaveDataDialog, ErrorDialog, commerce and sign-in dialogs: shown by the app's window (`services.md`), answered unseen
   without it. A full storage is now reported at the save mount. Not seen on a device.
4. NP, NpWebApi2, Http2, NpEntitlementAccess, commerce and sign-in dialogs: offline and signed out. The program's calls
   ignore the errors or take them as "no" (0x7e1c86, 0x7e1ed1, 0x7e212e, 0x7c9e5c, 0x7c9f8b). Online features are lost;
   the async availability check is already accepted as the program needs (`BB_NP_ASYNC`).
5. NpTrophy: unlocks go to the log only, nothing is stored.
6. sceIme: the program's text filter is not run.
7. `sceSystemServiceReceiveEvent` never has an event; `sceSystemServiceGetStatus` always says "in the foreground". The
   program is not told that the app was left.
8. Screenshot, video recording, live streaming: accepted, nothing happens. Mouse, hardware keyboard: none connected.
9. A transferred (demo) save is not really read-only.
10. Thread priorities are recorded only; signal handlers are never called; `sceKernelPrintBacktraceWithModuleInfo` prints
    nothing; `sceKernelMlock` does nothing.
11. Stops by design, not reached by the program's own calls as read: `sceSystemServiceParamGetInt` of another number than
    the ones it asks (1 and 1000), another `sysctl` number (libc), a raised debug exception.

Not audited here: sceFont's gaps (`font.md`), the network functions without a call site in the program.

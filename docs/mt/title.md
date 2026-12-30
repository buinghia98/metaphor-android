# Title profiles: Bloodborne's code stays off Metaphor

`src/runtime_title.{h,c}`: chosen in probe.c (:877) from TITLE_ID in param.sfo, before anything else. CUSA47038 metaphor, the nine Bloodborne serials, else generic (installs
nothing). Profile: window title, settings file (mtport.ini), shared folder (/storage/emulated/0/Metaphor), user folder (user-metaphor; saves in savedata/<uid>/CUSA47038), library name (libmtaot.so).
Without Bloodborne's code it also forces BB_UPSCALER=off and drops BB_RENDER_RES, BB_FRAME_GEN, BB_VBLANK_HZ, BB_ONLINE, cheats and atlas files.

## Places bound to Bloodborne 1.09, and what stops each
| Place | Gate |
|---|---|
| patch files: probe.c:751 apply_patches, patches/Bloodborne.xml; patches.py:277, :367 | probe.c:887 ignores them; patches.py writes an empty set |
| bbgpu.cpp:370 -> gnm_hooks:517, game_menu:554 (:28), frame_rate:757, display:598/:668, guest_guards:541 (:155), engine_fixes:179 (:43), cheats:25 | bbgpu.cpp:366 |
| cheat flag bytes probe.c:696; runtime_atlas.c:86-90 | probe.c:1095 |
| heap sites heap_sites.cpp:24-27 from gnmdriver.cpp:166 and videoout/driver.cpp: reads 0x856e0000, unmapped for Metaphor (would have crashed) | gnmdriver.cpp:162, driver.cpp:1037 |
| frames overlapping the one before (gnmdriver.cpp:153, tuned on Bloodborne) | default 0 for other titles |
| free check free_check.cpp:656 (pool, breakpoints) | :493 |
| guest_hooks.cpp:30, gpu/games/bloodborne.cpp:18-38 (writers, hooks, copy shader) | GPU profile by serial (already so) |
| aspect-ratio edge stretch in shaders (vk_pipeline_cache.cpp) | profile |
| blur assertion runtime_kernel.c:166; code range for call sites :355-524 (was fixed) | profile; other titles use the loaded image |
| save sound flag runtime_savedata.c:84 | profile |
| online: bbnet_glue.cpp:645 (BBSC), thd_session.cpp:885, runtime_net.c:26 | BB_ONLINE dropped, module never loaded |
| tools/android/run-bionic.sh (patch parts, bb-prepare, texpack, cheats, frame rate) | early branch to run-title.sh (`bb-probe --title <dir>`) |
| overlay title; Lossless.dll folder (bb_lsfg_state.cpp) | profile |

Left as they are (inert for another title): UI shader hashes (ui_composition.h:29), upscaler trigger (vk_temporal_upscaler.h:225; upscaler off), panic mark "[Dantelion2 Panic]"
(runtime_file.c:507), mouse dead zone (runtime_pad.c:472), prepare/game_check.cpp:13 (bb-prepare, not run for other titles), tools/recomp/variants/*.txt (library built without them),
the overlay's effect switches (they pick patches, which are ignored).

## Metaphor's start against the loader (checked on the files on the Mac)
- boot-linked.bin: BBPROBE5, 3 modules, image 0x36cda60, 12 segments, 177079 relocations, 1050 imports: within every limit; relocations, bindings (kinds too), procparam, entry pass a Python copy of probe.c's checks.
- Module order libc, Fios2, NpCppWebApi (TLS modules 2, 3, 4; the last is empty); eboot has no TLS (align 1 gives TCB offset 0). Nothing assumed two modules.
- procparam: SDK 0x11008001; main thread stack size 0 (the port's 8 MiB stands); no flexible memory size (448 MiB default stands); libc heap size unlimited, extended alloc on, malloc and new replaced by the game.
- AOT: the whole-image unit check is generic. --resume-entries only prints a note; no variants: a patched function would stop the game, and nothing patches.

## Tested
NDK -Werror compile of probe.c and runtime*.c (not runtime_ajm.c: submodule not checked out); -fsyntax-only of the changed GPU files; tests/test_title.c on the Mac; test_patches.py, test_run_settings.py;
patches.py with Metaphor's param.sfo. Nothing linked, nothing run on a device; run-title.sh only `sh -n`.

## To try on the device
- Put boot-linked.bin in data-metaphor/, libmtaot.so in aot/, run-title.sh beside run-bionic.sh. content.bin is optional (scripts/content_profile.py).
- Log must show "Title: metaphor profile", "GPU: no image patches or hooks", no "Patches:"/"Heap sites" lines.
- Do the three module starts return 0; is 448 MiB flexible / 5056 MiB direct memory enough; does the main thread's 8 MiB hold; BB_SUBMIT_AHEAD 0 against 2 for speed.
- The Android app (package name, menus, game folder, AOT build screen) is still Bloodborne's: not touched.

# Building the game process for Metaphor (Android arm64, on an Apple Silicon Mac)

## Setup (once per worktree)
Links `data` and `.local-deps` to the main folder's, `out` to a folder on the external drive (TASKS.md).
Needs Homebrew's cmake, ninja, glslang, pkg-config, boost, robin-map. Nothing under `.local-deps` is written.

## Commands
| what | command |
|---|---|
| everything, and `out/device/` | `tools/mt/build.sh` |
| the guest CPU (`cpu/`) only | `tools/mt/build.sh cpu` |
| the GPU library (`gpu/`) only | `tools/mt/build.sh gpu` |
| the PS4 libraries (`src/`), compiled, not linked | `tools/mt/build.sh runtime` |
| `bb-probe` linked (builds both libraries) | `tools/mt/build.sh probe` |

- `MT_JOBS` (3) compile jobs. `BB_ANDROID_LTO=0` turns ThinLTO off (much faster link).
- `MT_PREFIX=<another worktree>/out/bionic-prefix` reuses its copy of the third-party libraries (else each
  worktree copies about 400 MB into its own `out`).
- New `src/runtime*.{c,cpp,S}`, `cpu/*.{c,cpp,S}`, `gpu/{shim,layer,games,cp}` and shadPS4 `video_core` sources
  are picked up by themselves. Full log: `out/mt-build.log`; unstripped binaries: `out/build`.

## What is left out
Online play (`BB_NET=OFF`), DLSS, FSR 4, the MAKO model, texture packs, the PKG installer, bb-prepare.
FSR 3.1, GSR 2 and TAA are in `libbbgpu.so`. `libbloodframe.so` is built by `tools/android/build_bloodframe.sh`
once that takes a local source folder, or given as `BB_BLOODFRAME_SO=<file>`; without it there is no frame
generation. `Lossless.dll` is never part of the build.

## The app
`tools/mt/build-apk.sh`; `MT_UPDATE_REPO` is where it looks for its updates (`update.md`).

A test build beside the installed app: `MT_APP_ID=local.metaphor.test MT_APP_LABEL="Metaphor Test" MT_APP_VERSION=1.0.0-test MT_APP_VERSION_CODE=48
MT_KEYSTORE=<kept outside the repository> tools/mt/build-apk.sh`. It has its own id, name, icon (`tools/mt/app/res-test`), data and
(the version code has to be higher than that of the test build it replaces) saves, no updates, and writes its save backups to `Metaphor Test saves` beside `Metaphor saves`, which it only reads. The classes and
the JNI names stay in `com.ducvd89.metaphor`. The app's own icon picture (`icon_art`) is not in the repository.

## The external drive loses mapped writes
On the ExFAT drive, what `ld.lld` or `llvm-strip` writes through a mapping can be lost: a file of the right size,
all zeros. Link with `-Wl,--no-mmap-output-file`; strip on the internal disk and copy. The build checks its
outputs. `data/out/libmtaot.so` as of 2026-12-29 is such a file: the translator's link command
(`tools/recomp/src/compile.cpp`, the `ld.lld -shared` line) needs the same flag. `MT_AOT=<file>` takes another one.

## On the device (main session)
`MT_GAME_DIR=<game folder on the device> tools/mt/run-on-device.sh <seconds>` copies `out/device` to
`/data/local/tmp/mtaot`, runs `bb-probe` with `lib/libmtaot.so` and `data/boot-linked.bin`, stops it after that
time (the watchdog writes the threads' stacks first) and fetches the log to `out/device-logs/<time>/`.
Without `MT_GAME_DIR` only the executable, modules and `param.sfo` are there. `MT_ENV="BB_FILE_TRACE=1"` adds
variables. No window: `BB_PRESENT_SOCKET` is not set, so frames are not shown.

## State
Compiled and linked on the Mac, undefined symbols checked. Nothing was run; `run-on-device.sh` only syntax-checked.

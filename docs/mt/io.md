# Files, sound output, controller (branch `io`)

## Done
- `/app0`, `/hostapp`: `BB_UPDATE_DIR` is laid over the game folder (`--app0`). The update's file wins (case ignored), listings show both, nothing is copied. `param.sfo` is read through the overlay.
- Files past 4 GB, reads at offsets, 1024 open files, `/download0`, `/temp0`, `/data` were already right (tested now). No `sceKernelAio*` is imported.
- `src/runtime_io.c`: `sceKernelGetdents`, `Chmod`, `Utimes` (libc.prx), `sceSysmoduleLoadModuleInternalWithArg` (Fios2 loads DiscMap).
- Add-ons: `sceAppContentAddcontMount`/`Unmount` mount `<user>/addcont/<title id>/<label>` at `/addcont<n>`. The label is the last 16 characters of the add-on's CONTENT_ID. Bloodborne's built-in add-on is now off unless `BB_DLC=1`.
- DiscMap: `IsRequestOnHDD` says yes (a guess for an installed game). `fJgP+wqifno` fails with NO_BITMAP; Fios2 then skips its disc positions (read from its code). The `.plt` files need nothing from the runtime: Fios2 has no code that opens them.
- AudioOut as the program uses it: 48000 Hz, grain 256, float formats 3/4/5 (mono, stereo, 8 channels), ports by type (the pad speaker port must be mono), user 255, `Outputs` with up to 8192-byte buffers. All handled by the existing code.
  Fixed: a NULL buffer now waits instead of returning at once, and `Outputs` keeps time on the first port that has data.
- Android sound: an AAudio stream (libaaudio loaded at run time) when `BB_AUDIO_FIFO` is not set, or with `BB_AUDIO=aaudio`.
- Pad: the program imports 6 calls, all there. No light bar or motion calls; touch comes with the pad state. Mouse: a port with nothing connected. Rtc: added RFC 3339 format and parse (libSceNpCppWebApi).
- `src/import_names_io.inc`: this program's names for the calls above.

## Tested on the Mac
- `tests/test_io_files.c` (on a case-sensitive APFS image): overlay, case, merged listing, a 5 GB file, 600 open files, writable mounts, a save that does not fit.
- `tests/test_io_audio.c`: the Android mixer into a FIFO, every format to s16 stereo, pacing. `tests/test_io_rtc.c`. `tests/test_content.c`: add-on list and mount.
- On macOS `test_io_files.c` needs `-Dst_atim=st_atimespec -Dst_mtim=st_mtimespec -Dst_ctim=st_ctimespec`.
- Only compiled (NDK 29, `-Werror`): the AAudio sink, `runtime_io.c`, `probe.c`, `runtime.c`. Not linked or run as a whole.

## Closed since (branch `cpu2-open`)
- The app passes `BB_UPDATE_DIR` and `BB_ADDCONT` itself (`MtActivity.java`); `tools/mt/app/run-metaphor.sh` honours them.
- Pad speaker: mixed into the normal output (the device has no speaker in the pad); `BB_PAD_SPEAKER=0` leaves it out, the
  port keeps its pace. Test: `tests/test_io_audio.c`.

## Open
- Import names carry per-module suffixes: a name missing from an `.inc` file does not resolve (the import audit's subject).

## To try on the device
- Put each add-on's files under `<user>/addcont/CUSA47038/<label>/`, or set `BB_ADDCONT`.
- Listen: AAudio from the plain executable, and through the app's FIFO. Check for clicks. A sound heard twice or out of
  place: try `BB_PAD_SPEAKER=0`.
- Watch the log for Fios2 errors at start (DiscMap module, disc map calls).

## Short presses (BB_PAD_LATCH)
- The program reads the pad from one place (`scePadReadState` at +0x104d7d9, in +0x104d790; no `scePadRead`): its update at +0xfef920 reads pad 0 once and makes "pressed" from the difference to the read before. How often that update runs in a frame is not measured: `BB_PAD_LATCH_LOG=1` prints reads and reading threads every 5 s.
- The app writes a file when something changes, and the runtime looks at it when the game reads. So `PadBridge` also writes `presses.<button>=<n>`, and the runtime reports each counted press down and then up (`runtime_pad.c`). On for every title but Bloodborne; `BB_PAD_LATCH=0` off, `BB_PAD_LATCH_HOLD_MS` (12).
- A writer without the counts (a script writing the file itself) gets no help. With the switch on the file is compared by content, not by time. Test: `tests/test_pad_latch.c`, `tests/mt/pad/run.sh`.

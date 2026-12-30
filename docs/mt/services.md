# System services for Metaphor (branch `services`)

The console answered for: offline, signed out of PSN, one local user, no hardware keyboard, everything installed.
Every service import of the game and its three modules now has a function (names: `src/import_names_mt_services.inc`).

## Done

- `runtime_ime.c`: libSceIme. `sceImeOpen` (name entry) takes its text where ImeDialog does (`BB_IME_FILE`, the window,
  `BB_IME_TEXT`; with no way to type: `BB_USER_NAME`, the current text or "Player") and sends Open, UpdateText,
  PressEnter or PressClose. Hardware keyboard: opens, one "open" event with no keyboard.
- `runtime_dialogs.c`: common, message, save data, sign-in, error, PlayGo and PSN dialogs with the PS4's states. The
  runtime draws nothing (the app shows the messages, below); without that: running at the first poll, finished at the next, answered with the focused button (never a delete); PSN
  dialogs are cancelled; progress bars and "wait" messages run until closed.
- `runtime_offline.c`: all of PlayGo (chunk sizes from `playgo-chunk.dat`), the NP, WebApi2, Http2 and URI functions
  missing for an offline console, screenshot, video, broadcast and entitlement calls.
- `runtime_content.c`: add-on list, mount and unmount. `BB_ADDCONT` = folders separated by `:`, each an add-on or a
  parent up to two levels above (the dump's folder works); labels come from each `param.sfo`. `<user>/addcont/<title>/<label>`
  still works. The Old Hunters is reported for Bloodborne only. `AppParamGetInt` no longer stops before `Initialize`.
- `runtime_savedata.c`: `GetMountInfo`, `TransferringMount`.

## Which dialogs the program opens, and what the player sees (read from the 1.09 program)

| Dialog | When | With the app | Without |
|---|---|---|---|
| SaveDataDialog, system message 4 or 8 (no space; `0x7e95f0` from `0x7e9343`) | a save mount answers 0x809F000A | window with the MB missing | answered unseen |
| SaveDataDialog, system message 6 (damaged; `0x7e9850` from `0x7e7a38`, `0x7e8987`) | a mount answers 0x809F000F (we never do) | window | answered unseen |
| ErrorDialog, error code (`0x7e5a60` from `0x7e29c0`) | an error the NP handler did not take; the game goes on at once | window with the code | code in the log |
| Commerce dialog (`0x7de890`) | the store | window: not available | cancelled unseen |
| Sign-in dialog (`0x7e0489`) | signing in to PSN | window: not possible, goes on offline | cancelled unseen |

- Never opened: `MsgDialog` (no `Open` or `Initialize` import), PlayGo dialog (imported, no call site), profile dialog (not
  imported). The program calls no `sceSaveDataDialogGetResult`: these are messages, there is nothing to choose.
- Window: `MtAsk` and `MtNotice` (tools/mt/app). A, B, Start or OK; keys in the first 0.6 s are ignored; the game gets no
  input meanwhile. Protocol: `BB_DIALOG_FILE` (serial, kind, number), `<file>.shown` while the window is up,
  `<file>.result`. The dialog stays running until then; 5 s of the game's time without a window: answered unseen (old or
  dead app; a stopped game does not count). `BB_SYSTEM_DIALOGS=0` (in `bionic-local.sh`): off.
- No space: a writable mount with less than 1 MiB free, or a new save that does not fit, now answers 0x809F000A with the
  blocks missing, so the program shows its message instead of failing later at the write. `BB_SAVE_SPACE=0`: off. A write
  that fails for lack of space after the mount still shows nothing (the old save stays, `BB_SAVE_STRICT`).
- Tests: `tests/test_mt_services.c`, `tests/mt/dialog/run.sh`. Not seen on a device.

## Network features question, answered yes (black screen, fixed)

Read from the code, not yet seen on the device. Yes sets flag 14 of 0x2b45194 and runs the state machine at
0xe313d0: a job goes to the NP manager (0x7af570, 0x7e2aa0), which makes an async request (0x7e58a6 area),
calls `sceNpCheckNpAvailabilityA` (0x7e18cb) and only when that is not negative starts the task that polls it
(0x7e2160) and then runs the job. We returned signed out at once, so the job never ran and the machine stayed
in state 0xe with nothing drawn. Now the call on an async request returns 0 and `sceNpPollAsync` gives signed
out, as in shadPS4; the game then shows its own messages (offering sign-in or going on without).
`BB_NP_ASYNC=0` gives the old answer. Log line: "NP availability check accepted".

## Tested

- `tests/test_mt_services.c` on the Mac (build line in its head), looked up by the game's NIDs: passes; with the real
  files it reads 3 PlayGo chunks and lists and mounts 10 add-ons. `tests/test_content.c` passes.
- `runtime*.c` of this work: syntax check with the NDK's Android compiler, `-Wall -Wextra -Werror`. Not linked, not run
  on a device. `tests/test_runtime.c` was not run (needs the Linux build).
- Call sites in `eboot-1.09.elf` were read by disassembly; nothing was run against the game.

## Closed since (branch `cpu2-open`)
- `sceSysmoduleGetModuleInfoForUnwind` is answered by `runtime_module_info.c` (it came first in the lookup all along); the
  unused stub that only logged is gone. Test: `tests/test_kernel_more.c`.
- A save mounted read-only, transferred ones included, refuses writes (EROFS). Not Bloodborne; `BB_SAVE_READONLY=0` off.
  Tests: `tests/test_io_files.c`, `tests/test_mt_services.c`.
- IME text filter: the program sets none (its `sceImeOpen` parameter gets a 0 there, +0xef5055). Still logged if one comes.
- Question dialogs: `MsgDialog` is not imported, and the two `sceSaveDataDialogOpen` calls (+0x7e97f0, +0x7e9a35) open
  system messages (types 4 or 8, and 6), not confirmations. Which button we answer does not decide anything; the
  player now sees them (table above).

## Open
- The answers to NP and WebApi2 calls when signed out follow shadPS4 where it has them, else are guesses; only a PS4 could
  settle them. On the device: watch for a screen that waits for ever after a network question, and for "STOP:".

## For the main session on the device

- Start with `--content-profile` (from `scripts/content_profile.py`): without it the run stops at the AppContent module.
- Set `BB_ADDCONT` to the folder holding `dlc-01` .. `dlc-10` (read-only is enough).
- Set `BB_IME_FILE` as for Bloodborne so the name can be typed; watch the log for "IME keyboard", "add-on", "PlayGo",
  "Dialog opened", "not done".

# The Metaphor app (agent `app`)
`tools/mt/build-recomp-android.sh` (once), then `MT_DEVICE_DIR=<out/device> tools/mt/build-apk.sh` ->
`out/mt-app/Metaphor-Android-debug.apk` (`com.ducvd89.metaphor`, debuggable, test key in `out/mt-app/`).
From the runtime's folder only bb-probe, libbbcpu, libbbgpu, libbloodframe, libc++_shared and licences go in: never
`libmtaot.so`, `data/` or `game/` (`tests/mt/check_apk.py` fails on them, by name and by content). Built on the
internal disk and read back past the cache (the ExFAT drive loses mapped writes).

## What it does
- Title setting (`Title.java`): the port's shared classes; own activity in `tools/mt/app/`.
- Dump: an extracted folder (game, update, add-ons; only read: `BB_UPDATE_DIR`, `BB_ADDCONT`, nothing copied) or PKGs
  (into `<chosen>/Metaphor unpacked/{game,update}`, add-ons into `files/metaphor/user/addcont/CUSA47038/`).
- Native code: built on the device (rebuild tool from this repo), or a PC-made library with its stamp.
- Launch: `tools/mt/app/run-metaphor.sh`. Upscaler off by default, frame limit 30 (`BB_FPS_LIMIT`), `screen_hz` in
  `lsfg.state`. Driver: bundled Turnip V41 patched, chosen by itself (`gpu_driver=auto`). Lossless.dll: the player
  chooses it, or `/sdcard/Metaphor/Lossless.dll`. No Steam sign-in (it handles the player's account).
- PKG tool: opens only packages whose image key opens with the "fake PKG" key set (made from a dump); the key sets
  are the ones already in ps4-pkg-tools. Retail PKGs are refused. No key or method added.

## Saves, the save folder and backups
The game's saves are in the app's storage (`files/metaphor/user/savedata`) and are deleted with the app. Menu "Saves"
(`SavesPage` rows and texts, `SaveScreen` what they do) has four choices: **Save folder** (its name, or "In the app"),
**Back up now** (time of the last one), **Restore a backup...**, **More...** (back up after each save, export, import from
a file or a folder). Failures are in red at the top of the page and in the menu's line.

**One folder for the player.** Without a save folder, backups go where they always went: the folder chosen for them in
an earlier version (preference `saveFolder`, never read as a save folder), else `Metaphor saves` beside the game's files.
With a save folder (`ownFolder`, `ownFolderName`) both go there: the saves as plain files in `savedata/`, the backups as
zips beside it. Folders left behind are remembered (`backupFoldersBefore`), so Restore lists their backups too.

**A test build beside the other app** (`MT_APP_ID`, `UpdateSource.BESIDE`) reads that app's backups and never writes in a folder that
holds its backups or saves: `SaveGuard` refuses such a folder when it is chosen (also one inside it), and again before every backup and
every copy into a save folder. Its own files have other names: `Metaphor Test saves`, `Metaphor-Test-saves-*.zip`, `savedata-test/`,
`Metaphor Test unpacked`. A restored backup of the other app does not hand over its line. (tests/mt/saves/BesideTest)

### The save folder (`SaveFolder` rules, `SaveTree` paths, `SaveSafTree` the chooser's grant; from the owner's P3R port)
- The game always saves in the app. 4 still seconds after a save the changed files are put into `<folder>/savedata/`, each
  under `.metaphor-new` first, then renamed; last `savedata/files.txt` (time, size, SHA-256, path). A set that does not
  match its list is unfinished and is never taken.
- What was equal on both sides last is in `save-folder.state`. Equality goes by content, never by time alone.
- Looked at before every start of the game (`MtActivity.startGame`), and while playing only to put saves there.
- The saves of the side that is replaced are kept: a marked backup, and in the app `savedata.before-restore-*` (the
  app's) or `savedata.from-folder-*` (the folder's), the last 2 of each.

| at the start of the game | what happens |
|---|---|
| both the same | nothing |
| only the app's changed (or a copy was cut short by us) | they are put into the folder |
| only the folder's changed, complete, and newer | taken, a short message says so |
| only the folder's changed, but not newer (clock back, an older set) | asked, with both dates |
| both changed, or never compared before | asked, with both dates; "Not now" stays on the start page |
| saves without a list (copied by hand) | asked |
| not complete (a sync app still copying) | "Try again" or play with the app's saves; nothing taken or written |
| the folder's saves are gone, the folder is there | put there again |
| the app has no save, the folder has a complete set | taken |
| the folder is not there (card out, access lost) | said, the game starts, nothing is deleted or made; tried again every 60 s |

Choosing a folder with saves asks which count. "Stop using this folder" leaves everything in it. Using the folder's saves
while the game runs closes the game, after a question.

### Backups (`SaveKeeper`)
- After each save: looked at every 2 s; when it changed, no `.bbtmp` is being written and it has been still for 4 s, it is
  zipped to `<name>.part`, read back, checked and renamed. A failure is said in a toast and in the menu and retried
  after 60 s. A kill leaves at most a `.part`; the next start backs up and removes it.
- Kept: the last 10 of each line of play. A new install has its own line, so it never removes older backups; restoring
  a backup continues its line. Before a restore the present saves go to the folder (last 3, marked) and stay in the
  app (`savedata.before-restore-*`, last 2).
- Restore / import always ask, and say so when the phone's saves are newer. The files are unpacked and checked first,
  then swapped in by renaming; a kill between the renames is finished at the next start.
- A new install with no save slot offers the newest backup once.
- More > "Back up after each save" turns the automatic backups off; the save folder still gets every save.

A zip holds `savedata/<user>/CUSA47038[.memory]/...` and, last, `files.txt` (time, size, CRC-32, path).

Not run on a device yet. To try there:
1. Save, wait 10 s: `ls "/sdcard/Metaphor/PS4/Metaphor saves"`; Menu > Saves shows the time. Older backups are still listed.
2. Save folder > choose an empty folder, then one on the memory card: `savedata/` and a zip appear after the next save.
3. Copy the folder's `savedata` away, save again, put the old one back, start: asked with both dates.
4. A newer set from the other device in that folder: taken at the next start. One file missing: "not ready".
5. Take the card out, start: the game runs, the menu says so in red; card back in: the next save is there within a minute.
6. Stop using the folder; export; import from a file and from a folder; all of it with the buttons only.

## Test start without touching the screen (main session)
Game files on the device, e.g. `/sdcard/Metaphor/PS4/{game,update,dlc-01..10}/CUSA47038`.

    adb install -r out/mt-app/Metaphor-Android-debug.apk
    for p in READ WRITE; do adb shell pm grant com.ducvd89.metaphor android.permission.${p}_EXTERNAL_STORAGE; done
    python3 -I tools/mt/aot_stamp.py <out/device>/lib/libmtaot.so <tmp>/libmtaot.json <out/device>/data/boot-linked.bin
    adb push <out/device>/lib/libmtaot.so <tmp>/libmtaot.json /data/local/tmp/
    adb shell "run-as com.ducvd89.metaphor sh -c 'mkdir -p files/metaphor/aot && cp /data/local/tmp/libmtaot.* files/metaphor/aot/'"
    adb shell am force-stop com.ducvd89.metaphor
    adb shell am start -n com.ducvd89.metaphor/com.ducvd89.metaphor.MtActivity --es dump /sdcard/Metaphor/PS4 --ez start true

Instead of `--es dump`: `--es game <dir> [--es update <dir>] [--es addcont <dir:dir>]`. Honoured only in a
debuggable build. The choice is kept, so later `--ez start true` alone starts it. No need to push boot-linked.bin:
`bb-prepare` makes it at the start. The stamp: `files/metaphor/aot/libmtaot.json` beside the library (ABI 2, size,
SHA-256, image hash, unit count).
Logs: `run-as ... cat files/metaphor/logs/android-game.log`. Settings: `files/metaphor/metaphor.ini`. Extra variables:
`files/metaphor/bionic-local.sh` (`export NAME=value`, read by the launch script).

## Pause
"Pause game" in the menu, "Pause" in the notification, or leaving the app: the game's process is stopped whole (SIGSTOP),
so it needs no processor and no graphics time. After leaving it comes back paused and waits; with "Pause in background"
off it goes on by itself on the return. No leaving: a system window or the second screen (the app is still seen), our own
file chooser, and a name entry or message of the game that is open (it waits there itself).

| file | what |
|---|---|
| `PauseState` | who holds the game, and what a key does meanwhile (no Android classes) |
| `GamePauser`, `jni/bbpresent/bbpause.c` | stops and continues the process on a thread of its own; keeps its clock still |
| `GamePause` | the above with sound, rumble, the screen and the notification, for `MtActivity` |
| `PauseLook` | the pause screen: drawn once over the still picture |
| `MtHoldService`, `HoldState` | the notification |
| `src/runtime_pause.h` | the page of pauses shared by app and game |

- A tap, A or Start (named as "Button legend" has them) goes on. That press, its repeats and its end are nobody's; a
  trigger or d-pad held meanwhile counts only after it was let go. Back, Mode and a swipe from the left edge still open the
  menu. While the player has paused, the screen may go off.
- **The game's clock stands still.** The program takes its frame time from the process time once a loop and does not
  limit it (`fps.md`), so a pause of minutes would be one step of minutes. The app takes the time once every thread has
  stopped and adds it to a page in shared memory (`BB_PAUSE_FILE`) before the process goes on. The runtime takes the page
  off the monotonic clocks, the process time and RDTSC alike; the wall clock stays real. Deadlines are kept on the
  game's clock: a timed wait that ran out during a pause waits for the rest (semaphores, event flags, condition
  variables, timed locks, sleeps, select, zlib, event queues). Sound pacing, pad times and the guide's look follow the
  same clock. Without the page nothing changes. A read costs nothing measurable (17 ns with and without, on the Mac).
- Not moved: the chip's own time stamps (`vk_timestamps.h`). One frame's GPU time is wrong if the pause falls into it.
- **Saves.** The stop waits, 3 s at most, while a save is mounted for writing (`runtime_savedata.c` counts them in the
  page): Android may end the app while the game stands still, and a save is several files. Sound stops at once.
- The last picture is kept when its surface goes and shown on the next one (`bbpresent.c`): a paused game sends no other.
- Quit, Restart or a crash while paused end it as always. If Android ended the game, the start page says so.

**The notification** ("Metaphor", Playing or Paused, with Pause or Continue; no Quit, since a slip there would lose
progress) is a foreground service while a game runs. Its importance is low, the least one of these may have: below it
Android adds a louder one of its own. No sound, no wake lock. A tap brings the app back (`singleTop`: no second screen).
Swiping the app away ends the game as Quit does.
- Read in Android 13's source, not seen on the device: the service lifts the app to `oom_score_adj` 200 (else 700, later
  900 and more). The game is a child process that Android does not manage: its own value stays what it had when it was
  started, and Android's memory killer knows only the app. So the child goes when the app goes, and what protects the
  app protects it. The limit of 32 such children counts for the whole device and takes those of the least important apps
  first, so ours last but not never. The rule against children that use much processor time does not meet a stopped one.
- `targetSdk` 28: no service type and no `POST_NOTIFICATIONS` entry are needed. Android 13 asks by itself when the
  app's first channel is made. If the player refuses, the service still runs, the notification only shows among the
  active apps.

**Giving memory back while paused** (as P3R's `asleep.rs`, which offers its private memory to the compressed swap): not
built. A stopped process cannot do it for itself, so it would have to come before the stop or from the app
(`process_madvise`, which an app may not be allowed). And it would gain less here: most of the game's memory is shared
with the graphics chip or a shared mapping, which cannot be moved out; only the translated program's private memory and
the heaps could. Worth measuring first: `Private_Dirty` against the shared part in `/proc/<pid>/smaps_rollup`.

**To check on the device** (nothing of this has run there):

    app=$(adb shell pidof com.ducvd89.metaphor); game=$(adb shell run-as com.ducvd89.metaphor pidof metaphor-game)
    adb shell "for p in $app $game; do echo \$p \$(cat /proc/\$p/oom_score_adj) \$(grep State /proc/\$p/status); done"
    adb shell dumpsys activity services com.ducvd89.metaphor | grep -i -E "isForeground|MtHoldService"
    adb shell dumpsys activity processes | grep -i -A3 phantom; adb shell dumpsys activity exit-info com.ducvd89.metaphor | head -20

1. Pause in the field from the menu: still picture, screen as drawn, state `T`. After a minute A: the figure does not jump
   or act on A, no burst or gap in the sound. The same with Start, a tap, and a trigger held while going on.
2. The same in a battle, a movie, while an area loads, and 20 times quickly.
3. Home, wait 5 minutes with the screen off, back: paused, the last picture there. Then with the switch off.
4. Save and press Home at once: the save loads afterwards; no `.bbtmp` left in the save folder.
5. Paused: open several big apps, screen off for a while, back. Note both values before, while away and after.
6. The notification: words follow, Continue and Pause work, a tap opens no second screen; swiped away, the game's process
   is gone. A file chooser of the app opened and closed: the game is not paused afterwards.
7. Restart, then Quit, each while paused.

## Name entry and controls
`MtKeyboard` answers the runtime's request (`metaphor/ime.request[.result]`, `MtIme`): own keys plus "Phone keyboard".
Controller: A press, X delete, Y space, L1 shift, Start OK, B cancel. The frame limit offers 30/40/60/90/120
(`BB_FPS_LIMIT`); it is a cap: the game sets its own flip rate and `BB_VBLANK_HZ` is off for this title, so a higher
limit does not by itself raise 30 fps scenes (that would need runtime work).

## The system's messages
`MtAsk` and `MtNotice` show what the game would show as a system dialog (save space, error code; `services.md`).

## Tested on the Mac
`tools/mt/test-prepare.sh` (image byte-identical), `tests/mt/pkg/run.sh`, `tests/mt/app/run.sh` (with the real dump),
`tests/mt/test_run_script.sh`, `tests/mt/pause/run.sh` (rules, notification, stopping a real process; with a folder, pictures), `run_all.sh pause_clock`, `tests/mt/saves/run.sh` (full storage, killed in the middle, folder refused), `tests/mt/ime/run.sh`
(the runtime's own request/poll against `MtIme`), `tests/mt/check_controls.py`, `tests/android-native-cpu`, `check_apk.py` with planted files.

## Open: not run on a device
The APK, its launch script, the Turnip driver with this game, the PKG tool and the rebuild tool on Android (build
memory and time; jobs capped at 3). No problem report, save-folder choice, driver download or PKG damage check.

## Graphics page: speed switches

| on the page | metaphor.ini | as shipped | changed, it sets |
|---|---|---|---|
| Effects: full / reduced / low (perf.md) | `effects` | full | `BB_EFFECTS=reduced` or `low` |
| Smoke and haze at half size | `soft_half` | 1 | `BB_SOFT_HALF=0` |
| Graphics chip busy within each frame | `submit_within_frame` | 1 | `BB_SUBMIT_EVERY=0` |
| Distant models: exact / simpler | `distant_models` | exact | `BB_MESH_LOD=all BB_MESH_LOD_NOMINAL=1` |

Already on the page: upscaler off / FSR 3.1 / GSR 2 / TAAU / GSR 1 (`sgsr1`) with five presets; frame limit 30, 40, 60, 90, 120.
Frame generation is the Bloodframe page (the FSR 3.1 switch stays hidden: the runtime has none for this title).

memory and time; jobs capped at 3). No problem report, driver download or PKG damage check.

## The look of the menu and pages
The side menu, every dialog, the start page and the system's messages are drawn in the game's manner, with the second
screen guide's forms (`GuideArt`), by one theme.

| file | what |
|---|---|
| `MtPage` | a page as data: rows (entry, switch, choice, slider, heading, text, bar, radio) and buttons |
| `MtLook` | draws a page and works it: pad, fingers, scroll, the brush that jumps, the help line (no Android classes) |
| `MtSheetView` | the page as a view |
| `MtDress` | a dialog in the look: its widgets stay alive but unseen, the page over its window reads and clicks them |
| `Dress` (shared) | the one hook in the shared dialogs; unset in Bloodborne's app, whose dialogs are Android's as before |

- A new menu line is one `item(label, second line, action)` in `MtActivity.fillDrawer`, as before: `On`/`Off` become a
  switch, a short second line the value on a white strip, a long one the help line at the bottom.
- A new widget in a shared dialog shows by itself if it is a TextView, Switch, CheckBox, RadioButton or RadioGroup,
  SeekBar, ProgressBar, Button or clickable row. A note meant for the help line has `setAlpha` below 1, a heading is
  bold. Other widgets (an EditText, a Spinner) would not be seen: teach `MtDress.walk` first.
- Pad: up and down choose, left and right change a value or slider, A selects (a choice opens all its values), B goes
  back. The help line names the buttons as "Button legend" does. The menu lies at the left side; Back, Mode or
  a swipe in from the left edge opens it. Nothing of it is on the screen while it is closed.
- Not in this look: the name entry keyboard, Android's file choosers, permission windows and toasts.
- `tests/mt/menu/run.sh [folder]`: the rows and their handling; with a folder, pictures at 1920x1080 (pages written by
  hand after the app's own, the app's drawing code, the computer's fonts).

On the device, not run yet: every menu line's page by pad and by touch (Graphics: change, Apply; Bloodframe; Remap
buttons; Saves with a restore; GPU driver; About; Dump and native code; Build again with its progress), the message
windows while the game runs, and the slide-in's smoothness.

## Graphics page: live or after a restart

A change is saved to `metaphor.ini` as it is made and, with a game running, written to `metaphor/graphics.state`
(`key=value`, last line `end=1`, written aside and renamed), which the game's presenting thread reads twice a second
(`gpu/shim/bbport_live.h`; a text counts when read twice in a row). `GraphicsRule` holds which keys are which. The
page's button is "Done"; while something read at the start differs from the running game, its heading says "after a
restart" and the buttons are "Later" and "Apply & restart". Without a game nothing needs a restart.

| setting | when | why |
|---|---|---|
| Show FPS | live | a flag read each frame |
| Upscaling, render resolution | live | the upscaler reads them at each frame's start and makes its targets anew (a few frames without it) |
| Sharpening, sharpness | live | read each frame |
| Smoke and haze at half size | live | read at each run of soft draws |
| Graphics chip busy within each frame | live | read where work may be submitted |
| Output resolution | live | the window takes the new size (after a buffer of it was had); the presenter remakes swapchain, frames and frame generation; the app keeps showing the old picture until the first new one. Below 1080p the game is drawn at it too (`docs/mt/upscale.md` "Output resolution"); above, only the final picture is larger |
| FPS limit | live | taken by the present thread between two frames; slots, vblank rate, ADPF target, client pacing follow, the app sets the screen's rate; the game's clock is the system's and is not touched |
| VSync | live | the app is told the mode with the next frame |
| CPU cores (side menu > Debug) | live | every thread's affinity is set; new threads inherit it |
| GPU driver (its own page) | restart | the Vulkan device is made at the start |
| Texture quality | live | the textures on the chip that change are freed, 32 MiB a frame, and made again from the game's memory before the draw that next uses them |
| Distant models | live | each draw asks; the memory watching is there for the cluster culling anyway. Experimental: the chip hung far more often with it |

The FPS counter's own file `fps.state` is gone (it is a key of `graphics.state`).

## Every setting: live or restart

"Live" is read from the code, not tried on the device. A restart here means a restart of the game, not of the app.
In the side menu, "Graphics" and "GPU driver" show "After a restart" while a saved change waits for one
(`GraphicsRule.menuMark`); the pages mark their rows as above.

Graphics page (keys of `metaphor.ini`):

| setting | | the reason (files) |
|---|---|---|
| `upscaler`, `preset`, `sharpen`, `sharpness`, `show_fps`, `effects`, `soft_half`, `submit_within_frame`, `fps_limit`, `vsync` | live | `graphics.state`, taken by `bbport_live.cpp` (table above) |
| `output_res` | live | the size of the final picture only (`window_android.cpp`, the presenter remakes its swapchain); `graphics.state` key `screen` |
| `aspect_ratio` | hidden, 16:9 | other ratios need hooks in the game's code that this title does not have (`SettingsDialog.java`, `Title.PATCHES`) |
| `texture_quality` | live | textures that change are made again (`texture_cache.cpp`) |
| `distant_models` | live | asked at each draw (`vk_mesh_lod.cpp`); experimental |
| `frame_generation` (FSR 3.1) | hidden, no effect | `runtime_title.c` unsets `BB_FRAME_GEN` for this title; a hand-set 1 only changes the screen rate the app asks for and, with `upscaler=fsr3`, locks the Bloodframe page |

Bloodframe page: `lsfg_multiplier`, `lsfg_model`, `lsfg_flow_scale`, `lsfg_performance`, `lsfg_fp16` and the choice of
`Lossless.dll` are live: the page writes `lsfg.state` and the presenting thread makes frame generation anew between
two frames (`vk_presenter.cpp` `PollLsfgState`, `ApplyLsfgState`); `FindDll` looks for the file again each time
(`bb_lsfg_state.cpp`). `BB_LSFG_*` tuning variables are read from the environment at the start.

Native FG (`lsfg_model=native`, `framegen.md`): live when the game was started with it; chosen in a game started without it, it
waits for the next start, the page offers the restart and the menu's Bloodframe row says "After a restart"
(`GraphicsRule.nativeWaits`). Lines of `graphics.state` that no page knows (written by hand for a test) stay when a page writes it.

Side menu (the app's own preferences unless a key is named):

| entry | | how |
|---|---|---|
| Pause in background | live | asked when the app is left (`GamePause`) |
| Pause game, Restart game, Dump and native code, About, Quit | actions | not settings |
| Show FPS | live | `graphics.state` |
| Button legend (`button_legend`) | live | `legend.state`, followed by libbbgpu (`run-metaphor.sh`) |
| Cheats (`cheat_exp`, `cheat_archetype_exp`, `cheat_money`, `cheat_mag`) | live | `game-cheats.state`, followed by the runtime (`docs/mt/cheats.md`) |
| Debug: CPU cores the game may use (`thor_cpus`) | live | `graphics.state` (`DebugPage.java`, `CpuCores.java`) |
| GPU driver (`gpu_driver`) | restart, marked | the Vulkan device is made at the start (`vk_driver_loader.cpp`, `BB_VULKAN_DRIVER`) |
| On-screen controller and its layout, Vibration, Remap buttons | live | applied in the app (`TouchControllerOverlay`, `RumbleBridge`, `PadBridge.remap`) |
| Second screen guide, On-screen guide with place, size and opacity | live | the app's loop reads them every 250 ms (`MtActivity.pollIme`) |
| Save folder; Back up after each save (Saves) | live | the app's own (`SaveFolder`, `SaveKeeper`) |
| Check automatically (App update) | the app's next start | the app's own (`Updates`, `docs/mt/update.md`) |

Keys of `metaphor.ini` with no page in this app (changed by hand; none of them is marked, as no row shows them):

| key | | the reason (files) |
|---|---|---|
| `language` | restart | handed over as `BB_LANGUAGE`; `runtime_services.c` answers the game's question with it. That the game asks and loads its texts only at its start is supposed. The guide's enemies are made at the start in that language (`run-metaphor.sh`) |
| `hang_guard` | restart | `TU_DEBUG` is read by Turnip when the device is made; `BB_SPARSE_BDA_TABLE`, `BB_NONSPARSE_ARENAS` when the buffer cache is made (`buffer_cache.cpp`) |
| `unified_memory` | restart | the way all game memory is shared with the GPU is chosen at the start (`bbport_guest_memory.cpp`) |
| `guide` | restart | without `BB_GUIDE_STATE_FILE` the runtime's guide thread is never started (`runtime_guide.c`); the side menu's two guide entries are live and separate |
| `debug_fault_prepare`, `debug_fault_smart_drain`, `debug_fault_sleep_lock` | restart | read once (`bbport_fault.h`) |
| `debug_vram_copy_queue`, `debug_vram_copy_cap_mb`, `debug_shader_v2`, `debug_frame_stats`, `debug_gpu_profile` | restart | read once, into caches and counters made at the start (`buffer_cache.cpp`, `vk_shader_v2_shadow.cpp`, `bbport_perf.cpp`) |
| `log_max_mb` | restart | the app reads it when it starts the game (`MtActivity.startGame`) |
| `screen_rate` | at the next change | read when the app picks the screen's mode: a start, a new frame limit, Bloodframe's Apply (`MtActivity.pickRefreshRate`) |
| `display_size` | not a setting | the app writes it at each start |
| `pad.*` | not used on Android | the app hands over the pads (`BB_PAD_FILE`); Remap buttons is what applies |

Bloodborne's keys (game effects, `model_lod`, `speed_floor`, its patches and cheats) are hidden or unread for this title.
**Texture quality while the game runs** (`TextureCache::FollowTextureQuality`, between submissions). Only block-compressed
textures the chip has never written are touched; targets and storage images stay. Those whose levels would differ are
freed, the last drawn first, `BB_TEXTURE_SWAP_MB` (32) of upload a frame; freeing is what the cache's own eviction does
(the old image is destroyed after the frames in flight, views and bindings are dropped with it). Each is made and
uploaded at its next use, before that draw, so no frame goes without it. While going up to full both sizes exist for a
few frames at most; the cache's budget evicts as usual. A change before the last is done starts the list anew. Log:
`Texture quality: N pictures on the chip to make again`, then `done, .. MiB to upload again`. Not measured: the frame
time while it happens. Not with `BB_TEX_HOME`.

**Distant models while the game runs.** "Simpler" then makes the lists in the background as a start with it does;
"Exact" draws the game's own lists from the next draw and keeps what was made. Nothing is set up anew and it costs
nothing while off.

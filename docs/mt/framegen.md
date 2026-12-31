# Frame generation (Bloodframe) for Metaphor

Bloodframe 2eff8c8 as the port already loads it (docs/ANDROID_LSFG.md). Nothing was run on a device.

## Build (on the Mac, from a local source folder; the folder is only read)
    BB_BLOODFRAME_SRC=<bloodframe> BB_BLOODFRAME_OUT=$PWD/out/bloodframe BB_JOBS=3 tools/android/build_bloodframe.sh
Gives lib/libbloodframe.so and licenses/. tools/mt/build.sh has to run this and copy both to out/device (glslang from Homebrew).

## What happens with the game's frames (gpu/shim/bb_framegen_pace.h)
- Rate: the game's flip rate (sceVideoOutSetFlipRate) capped by BB_FPS_LIMIT/BB_FPS, against the screen's refresh rate
  (`screen_hz=` in lsfg.state or BB_SCREEN_HZ, default 120). Frames per real one = the multiplier, reduced to what the
  screen holds: 30 -> 60 at 60 Hz; 40 -> 120 at 120 Hz (x3 or x4); 60 at 60 Hz passes through (framegen not called).
  A rate a little over the screen (30 x4 at 90 Hz) is not reached: the count drops.
- Spacing: median real interval / frames shown; the first hand-over comes one spacing after the last one. Even only when
  real rate x frames divides the refresh rate (40 x2 on 120 Hz does not; x3 does).
- A gap (over 100 ms and 2.5 periods: loading, standstill, stutter) is not interpolated; 3 regular frames follow before
  generation. After over 1 s, a movie, a size change or pass-through the history fills again (4 frames).
- Movies: CRI movie data in the game's file reads ("@SFV" chunks, runtime_file.c -> bb_framegen_scene.cpp) stops
  generation until 2 s after the last block. sceAvPlayer still counts too.
- Display buffer formats do not matter (the presenter's finished RGBA8 picture is blitted in). Output is SDR; no HDR.
  Resolution changes make a new framegen context. The HUD is part of the picture: LSFG 3.1 has no HUD mask.

## Settings (the app's Bloodframe page: metaphor.ini -> lsfg.state, live)
multiplier, flow, performance, fp16, model (lsfg = LSFG 3.1, lsfg4, mako), plus screen_hz and guard.
Lossless.dll: the app's picker (metaphor/Lossless.dll), else BB_SHARED_DIR (branch title) / Metaphor (run-metaphor.sh).
A dll of Lossless Scaling 3.3 or newer has no SPIR-V sets: LSFG 3.1 then runs translated in FP32 and the half precision
switch does nothing. LSFG 4.0 is always FP32.

## Added delay (worked out, not measured)
Real frame N is shown after the frames between N-1 and N: T * n/(n+1) later, plus the framegen's time F (copy about
1.5 ms plus its GPU time) before the first of them is ready, plus up to one refresh of the FIFO.
30 x2: 17 ms + F (about 22 ms with LSFG 3.1 light, 28 ms with LSFG 4.0). 30 x3: 22 ms + F. 30 x4: 25 ms + F. 60 x2: 8 ms + F.

## Room for 30 real frames a second on the Thor
A real frame has 33 ms of GPU time for game and framegen together. Bloodframe's README, x2 at 1080p, 680 MHz:
LSFG 3.1 light 3.8 ms (flow 0.65); LSFG 4.0 10 / 8 / 6.4 ms (0.65 / 0.5 / 0.35); MAKO-FG about 4 ms. Full LSFG 3.1
11.6 ms. The translated LSFG 3.1 of a 3.3+ dll and x3/x4 are not measured.
Start with: x2, LSFG 3.1, performance=1, flow 0.5, FPS limit 30 (game needs under about 29 ms). Then LSFG 4.0 at 0.5
(game under 25 ms). The app's default flow is 0.75; 0.5 is the better start for Metaphor.
Guard (guard=1, BB_LSFG_GUARD): while generating, real frames under 93% of the goal for 5 s lower the flow scale a step
(0.75 0.65 0.5 0.4 0.35 0.3 0.25), 10 s rest, logged "LSFG: guard: ...". It cannot tell whether generation or the game
is at fault. It never goes back up; Apply in the app starts over. A step restarts the framegen. LSFG 4.0 compiles its
shaders at each start, 3.0 s without a picture on the Thor: the guard leaves it alone since 0.9.21 (seen in play: four steps, four
freezes, no gain, the game alone made 26 fps). For the other models a step that brings under 4 % is the last one.

## Tested
tests/mt_framegen/run.sh on the Mac: counts, spacing, gaps, movie state, guard, movie probe (all pass); with a source
copy and a dll, the library's reader (the owner's dll is accepted, both models). The "@SFV" chunk layout was checked
against the PS4 archives. libbloodframe.so built for arm64; the changed C/C++ files pass -fsyntax-only for Android.
Not linked into libbbgpu/bb-probe, not run.

## Open
- Scene cuts without a gap give one blended picture: there is no cut detection.
- A looping movie used as a menu background would keep generation off there (not known whether the game has one).
- lsfg.state from tools/mt/app/run-metaphor.sh and the app should carry screen_hz (the mode the app set); without it
  120 is assumed. src/run-title.sh sets no BB_LSFG_STATE_FILE (only BB_LSFG_MULTIPLIER etc. work there).
- RGBA8 shared images (BB_LSFG_FORMAT=rgba8) may be cheaper than the default RGBA16F: try on the device.

## To try on the device
Log: "Bloodframe: ... x2", "LSFG: paused while a movie plays" at a movie and "resumed" after, BB_LSFG_STATS=1 for rates
(30 + 30), BB_LSFG_LATENCY=1 for the delay, a loading screen, a menu at 60, the guard with flow 1.0 in a heavy place.

## Native FG on the page (PORT-PAD3)
A model beside Bloodframe's: `lsfg_model=native` with `lsfg_multiplier` 2 (3 and 4 count as 2). The engine is libbbgpu's own
(`upscale/vk_native_fg.h`); `Lossless.dll`, flow scale, performance and FP16 have no part in it. The app and the launch script write
`multiplier=0` into `lsfg.state` and `native_fg=1` into `graphics.state`, so only one engine runs. The screen's rate is limit x 2.

At a start with it `run-metaphor.sh` also sets, unless something else says so:

| variable | value | |
|---|---|---|
| `BB_NATIVE_FG_LAYER` | 1 | the interface in a layer of its own |
| `BB_NATIVE_FG_WORLD` | 2 | speech bubbles and floating words in theirs; 2: four samples a pixel, in every mode, after the upscale too (about 1 ms more there), 1: one, 0: in the scene |
| `BB_NATIVE_FG_WORLD_MOVE` | (1) | that layer in the generated frame: each word drawn once more half-way between its last place and this one; 0: where the real frame has it (it then steps at half the shown rate). Live by hand `native_fg_world_move`; 2 also writes the places into the log |
| `BB_NATIVE_FG_WORDS` | 1 | with WORLD 0: words move by their own depth |
| `BB_NATIVE_FG_FIGURE` | 1 | figures that move by themselves kept apart from what is behind them; live by hand `native_fg_figure` |
| `BB_SCENE_OBJECT_MOTION`, `BB_OBJECT_MOTION_MATCH` | 1, 3 | the figures' own motion |
| `BB_NATIVE_FG_LOG` | 1 | what is drawn after the scene, three times in the log |
| `BB_CACHE_TAG` | -nfg2 | shaders and pipelines apart from the cache used without it |

Another value: a line `BB_NATIVE_FG_WORLD=1` in `Metaphor/native-fg.txt` of shared storage (first line a comment; these names, also
`BB_NATIVE_FG`, `_RULES`, `_UI`, `_FRAMES`, `_WORLD_MOVE`, `_DRAIN` and `BB_ARENA_READ`; numbers only), read at each start with Native FG chosen
(`BB_INPUT_TIMING`, "Low latency" below: at every start); or an `export` in
`bionic-local.sh`, which wins. The log says each value taken ("Native FG: NAME=value"). Live, by hand: `native_fg_layer`,
`native_fg_world` in `graphics.state`: they stay while Native FG is on; `native_fg_world` and `object_motion` go when it is turned off in
the app. **A new switch of the engine:** one more `NAME:value` in the script's list, its line here and in
`tests/mt/test_run_script.sh`.

**Without an upscaler** (and without TAA) the frame is watched (`BbOutput::Plan::watch`): the scene's end is found, its depth and the
motion are taken after the game's SMAA, and nothing of the picture is changed. The words' layer then has the size the frame is drawn at.
At every 16:9 output. On a OnePlus Pad 3 (Grand Trad, limit 30, 60 s each) native 900p showed 60.0 pictures a second standing and 58.4
turning, native 1080p 60.0 and 51.5, GSR 1 preset 2 60.0 and 60.0. The log says once "Scene: no
upscaler, depth and motion for Native FG at 1920x1080, taken after SMAA"; every 5 s "Native FG: ... generated" and "World layer".

What does not apply with other settings is said on the page (`GraphicsRule.nativeLimits`): the layer for bubbles and words needs a 16:9
picture, and with GSR 1 a preset below native at 1080p or more. With FSR 3.1, GSR 2, TAAU and TAA the words are drawn after the upscale
and go into the layer there ("after the upscale" in the log); tried on a device: FSR 3.1 at 1080p and 900p; GSR 2, TAAU and TAA at 1080p. When Native FG is turned off in a running game, `graphics.state` also turns off the words' layer and the figures' motion;
their work at the game's start stays until the next one.

## Low latency (PORT-PAD3; `input_timing` in graphics.state, BB_INPUT_TIMING; 1 is the default, 0 is as before)
Metaphor reads the pad right after it has handed a frame over; the frame made of it then stood in line in the game, for the
chip, for the frame limit and before the screen. Three changes, the pictures' own rate stays:
- **The read waits** (gpu/shim/bb_input_timing.h, called from src/runtime_pad.c): its place between two slots of the frame limit
  moves later while everything in the line still waits for more than 5 ms, and back at once when it does not. Off in films (their
  planes are written on their own beat, bb_film_order.h) and after a frame of 60 ms or more. 2 to 99: another reserve in ms;
  100 + n: a fixed n ms after the slot, to measure.
- **No pile before the screen** (`BbFramegen::Drain`, `native_fg_drain`, 2 with it on): after a late frame every picture stood one
  refresh longer for good; one generated picture is left out then. When that does not help the tries become rare.
- **The app's lead** (tools/android/present/bb_pace.h `bb_pace_done`, needs the APK): pictures that last two refreshes or longer and
  are finished when they come (menus, Native FG off) are shown one refresh sooner.

No setting in the app. Off: a line `BB_INPUT_TIMING=0` in `Metaphor/native-fg.txt` (above), with or without Native FG, or live by hand
`input_timing=0` in `graphics.state`. The app's lead has no switch.

The price: a late frame of the game itself, hidden by the line before, is seen as one late picture. Measured numbers and how:
the frame-by-frame log BB_LAT_LOG=<file> (with BB_LSFG_LATENCY=1), `order_test=16` for the pictures. Tests:
tests/mt_framegen/run.sh, tests/test_pace.c.

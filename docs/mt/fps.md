# Frame rate lock: 30, 40, 60, 90, 120 (agent `fps`)

## What sets the game's pace (read from eboot.elf)
- Videoout imports: SetFlipRate (one call, 0x109d65a, rate 0 = every vblank), buffers, flip submit. No WaitVblank, no
  vblank or flip events, no vblank status. The game never sees a vblank.
- Main loop 0x105408b: waits for its frame's end-of-pipe event and the flip label (0x109da00: the flip was taken), updates, draws. No sleep
  or timer of its own. So the flip is the only pace; the game has no 30 fps lock, it asks for 60.
- Frame time: sceKernelGetProcessTime once per loop, seconds, stored at 0x2db78b8 (getter 0xfadd30), not clamped there.
  Of its 137 callers none was seen to clamp it (12 compare or scale by a constant; checked only the next instructions).
- Fixed 1/30 s steps exist with a time accumulator (0x3f930b, 0x4324e8) or as "stored frames a second" (0x305c8b): the
  speed is right at any rate. What they move updates 30 times a second (at 40 unevenly: supposed, not identified).
- The frame counter (0xfadd40, 47 callers) is mostly "already done this frame?"; not every caller was read.
- Movies (CRI) and sound run by their own clocks: supposed from the runtime's side, to be checked on the device.

## Before this change
BB_FPS_LIMIT already set the present thread's slots by the clock (also above the 60 Hz vblank), and BB_FPS does nothing here (Bloodborne's
hooks). Missing: a vblank rate that fits, and a screen mode that shows each picture equally long (the app asked for one
only with frame generation; 90 and 120 were left to the system).

## Now
- Runtime (`src/runtime_title.c`, Metaphor only): BB_VBLANK_HZ from BB_FPS_LIMIT; flip rate stays the game's 0. Log:
  "Frame lock: N fps, vblank M Hz", and a warning when BB_SCREEN_HZ is not a multiple. BB_FPS_LOCK=0: 60 Hz as before.
- App (`MtActivity.pickRefreshRate`): the smallest screen mode that is a whole multiple of the limit (times the frame
  generation multiplier), else the fastest. `screen_rate=system` in metaphor.ini: leave the screen (not with generation).
- Pacing (`bb_pace_screen_rate`): the surface asks the same rate (45 now asks 90, not 60).

| fps | screen mode needed (also even) | asked for | vblank | flip rate | the game sees |
|---|---|---|---|---|---|
| 30 | 60 (90, 120) | 60 | 60 | 0 | a flip taken every 33.3 ms, delta 1/30 s |
| 40 | 120 | 120 | 120 | 0 | every 25 ms, delta 1/40 s |
| 60 | 60 (120) | 60 | 60 | 0 | every 16.7 ms, delta 1/60 s |
| 90 | 90 (180) | 90 | 90 | 0 | every 11.1 ms, delta 1/90 s |
| 120 | 120 | 120 | 120 | 0 | every 8.3 ms, delta 1/120 s |

No limit (0): unchanged, 60 (the vblank's). A device too slow for the limit keeps the game's speed (measured delta).
A screen without a 90 Hz mode shows 90 fps at 120 Hz as 1, 1, 2 refreshes: not even, nothing in software fixes that.
The field scene is GPU-bound at about 31 fps at 1080p (measured before): 40 and up need a cheaper picture there.

## Tested
On the Mac: tests/test_title.c (rates, switch), tests/test_pace.c (made-up display: all five even), tests/mt/test_run_script.sh;
javac of the app, NDK -Werror of bbpresent.c. Nothing ran on a device.

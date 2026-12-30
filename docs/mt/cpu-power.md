# The processor's work and heat

Owner (2026-12-30): the game runs hot; place the threads as carefully as the owner's P3R port does (an idea taken, no code).
Nothing here needs root or changes a setting of the system; the app cannot set a clock or uclamp.

## Placement (`gpu/shim/bbport_place.h`), on by default but for Bloodborne

| threads | cores (Snapdragon 8 Gen 2) |
|---|---|
| bb:DrawRec | the fast one (7), which no other thread of the game has, or a middle one (3-7) |
| the game's thread, shadPS4:GpuComm, bb:VkRecorder*, job_update*, job_render*, bb:DrawPrep* | the middle ones (3-6) |
| all others | small and middle (0-6) |

The groups come from each core's top clock (`cpuinfo_max_freq`): highest, from three quarters of it, the rest. Clocks that
cannot be read, or a chip without all three: nothing is placed. Always within the cores of `thor_cpus`.

`cpu_place` in graphics.state (live) or metaphor.ini (at the start; `BB_CPU_PLACE`):
`on`; `off` all cores, as before; `jobs_wide` the job workers also on the small cores; `helpers_small` draw preparation, sound,
files and showing the picture only on the small cores; `no_fast` DrawRec on the middle cores, nothing on the fast one;
`fast_only` DrawRec on the fast one alone.

`two_tier` (PORT-PAD3; not measured): for a chip without small cores (Snapdragon 8 Elite: six and two), where the others do nothing:
bb:DrawRec and the game's thread on any core, everything else off the two fast ones. Must be asked for.

**Measured by hand on the Thor** (town, no upscaler, 9 s each, all / placed / all / placed): 42.1 / 44.2 / 42.7 / 43.9 fps; processor
time of all threads 363 / 328 / 345 / 320 % of a core. Heat and power are not shown by it: the device cooled meanwhile.
bb:DrawRec was back on all cores after two minutes, 60 others were not. So the threads with a loop of ours look at their own
cores once a millisecond at most, and bb:Place looks at all of them every 4 s; the log tells once a minute how often a thread
was put back. 

**Measured on the Thor with 0.9.16** (2026-12-30, street at night, 720p, 30 fps limit, 16 s each, two perf.log windows): held to core 7
alone (then `on`, now `fast_only`) the slowest hundredth of the frames took 74 84 70 74 ms, `off` 41 42 44 40, again `off` 42 41,
`jobs_wide` (DrawRec also on 7 alone) 74 69, `no_fast` 40 39 39 40. Middle cores on average 2.29 GHz, `off` 2.57, `no_fast` 2.73. So the one
core is what stutters: something else runs there at times and the thread cannot leave. By hand it had been free again soon,
which hid this. `on` now lets it go to the middle cores as well. With
0.9.17, same street, on / off / on / off: slowest hundredth 43 44 / 43 43 / 44 44 / 42 43 ms, 29.5 / 29.3 / 29.5 / 29.1 fps, middle cores 2.67 / 2.61 /
2.61 / 2.50 GHz. **No stutter any more, and no gain that shows**: the lower clocks were the price of the stutter.
At 1080p there (chip 99 % busy, 38.6 ms a frame, 25 fps), one run each, percent of a core and slowest hundredth:
as it is 268 / 76, `cpu_hint=off` 273 / 85, `submit_reuse=1` 266 / 77, `wake_batch_us=200` 277 / 88, `cpu_place=off` 264 / 51. None of
the three saves anything that shows; job_render_0's 23,000 faults a second were the same with `submit_reuse=1`, so they do not
come from there. The chip is what limits this view.

## Work that need not be done (`gpu/shim/bbport_power.h`), each off until it is measured, live in graphics.state

What the Thor showed (town, about 44 fps, 8 s of /proc): bb:DrawRec waits 42 times a frame, bb:VkRecorder 21, each job_update
9; job_render_0 had 37,000 page faults a second (840 a frame, 3.3 MB of new pages) and no other thread more than 143, and
7.6 of its 9.3 % of a core were spent in the kernel.

| key | what it does | what it could save |
|---|---|---|
| `submit_reuse=1` | A submission's commands were copied twice and each draw got a record, in new memory each time, cleared by the kernel and by us. Now one copy, which the preparation reads too, and blocks that are used again (32 MB at most, back after 5 s). | most of job_render_0's kernel share, up to about 7 % of a core. **Measured: the faults stay, so they come from elsewhere.** |
| `wake_batch_us=200` (0 to 1000) | bb:DrawRec and bb:VkRecorder out of work rest for so long before they ask to be woken; what comes meanwhile is taken in one go. Whoever waits for them ends the rest. | system calls on both sides, 63 pairs a frame at most; a few % of a core. Work for the chip can begin that much later. |
| `job_barrier_sleep=1` | BB_JOB_BARRIER_SLEEP (perf.md) while the game runs. | probably little: 9 waits a frame and worker do not look like threads that go round. BB_SEMA_STATS=1 at the start counts it. |
| `draw_prep=0` | The speculative preparation of draws gets nothing to do. To see whether its 26 % of a core pay: without it the command thread does that work itself. | unknown, may cost frames. |

Without a key: the thread `bb:window` looked for a new output size every 2 ms (430 wakes a second), now every 50.
Tested on the Mac: test_draw_prep (the real preparation, both switches turned over and over while submissions run; every
draw taken equals the command thread's registers; thread sanitizer), test_power (blocks; the rest: nothing left lying, nobody
waits for its end). The recorder's rest is under the queue's lock, like its sleep, and has no test of its own.
BB_FAST_SEMA stays a start switch: its semaphores have other numbers.

## The performance hint session (`gpu/shim/bbport_adpf.cpp`), `cpu_hint` live in graphics.state

- `now` (default): the target is the limit's period, 16.7 ms at 60, also where the chip needs 23. A frame's work is that of
  the game's thread or the command thread, running and waiting for a core. bb:DrawRec, which has the most, is not counted.
- `honest`: the target is the longer one of the period and the chip's working time (less a twentieth), and bb:DrawRec is
  counted. With the chip as the limit no frame is late any more; with the processor as the limit the chip's time is short
  and the frames still are. The log tells it at most twice a minute: "ADPF: target now ...".
- `off`: no session.

Whether the system raises clocks for it is not known: Android 13 leaves that to the maker's power service, and the task's
uclamp stayed 0. So the default stays until `now` and `honest` or `off` are measured against each other.

The chip's working time is new (`GpuProfiler::Collect`, one frame in eight). **`gpu=` in perf.log's W lines is not it:** the
marks go from one frame's start to the next, so it is the frame's length (645 windows: 1.01 times it in the middle, at a
limit of 30 too). Working time = `gpu=` less the S line "(between submissions: GPU idle)".

## Measuring: `tools/mt/cpu_power.py`

`tools/mt/cpu_power.py now reuse:submit_reuse=1 now reuse` (about a minute, standing still) prints for each run fps, the chip's
working time, the average clock and ceiling of each cluster, heat and cooling, and processor time, waits and page faults of
each thread. It writes only live keys, goes on only when the game's log names each change, and puts them back at the end, on
an error and when interrupted; what the player changed in the menu meanwhile stays. A run with a ceiling below a cluster's
top clock is marked and left out. `--battery` gives watts, with the charger unplugged only (adb over the network): plugged
in, no meter on the Thor is honest. Tested against a stand-in device (tests/test_cpu_power.py), not on one.

## The frame rate limit

Read in the code: the limit is held by the picture's thread alone, which sleeps (a condition with a deadline, then
`sleep_until`, `nanosleep`); the game's thread waits for its flip in the kernel. Nothing spins for the length of a frame. In
older logs shadPS4:Present takes 0.1 to 0.2 ms a frame, held at 30 or not. At 30 a frame is not cheaper, there are only fewer
of them; compare "cpu ms/frame" of `now` and `l30:fps_limit=30` for the proof.

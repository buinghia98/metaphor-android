# What grows in a long session

Goal: sessions of 10 hours. Numbers marked "measured" come from the run logs on the device (the longest was 20 minutes, so
every rate per hour is an extrapolation). The rest is read from the code.

## The minute's lines (switch: `BB_GROWTH_LOG=0`; period: `BB_GROWTH_LOG_SEC`, 60)

- `Growth:` (src/runtime_growth.c): RSS and its peak, swap, virtual size, threads, mappings, open files; guest threads and their
  stacks; size of the run's log and of the user folder.
- `Growth GPU:` (`Rasterizer::PrintGrowth`): device memory (driver and VMA), pipelines, programs, images, views, samplers,
  surface metas, the mesh lists' tables and arena, and the buffer arenas: MiB held, used, waiting for the GPU, given back.
- `Growth arenas:` (`BufferCache::PrintArenas`): each arena that holds memory: guest address, size, MiB of it the GPU has used.

In a healthy long run "stacks mapped" stops at a few dozen while "created" goes on; "with stacks still held" stays small; RSS,
mappings and device memory level off after the areas have been seen once.

## Grew without bound, fixed

| What | Rate | Fix |
|---|---|---|
| Guest thread stacks and TLS blocks (`runtime_thread.c`) | about 60 threads an hour in the longest logs after the start (measured); a load makes about 8, so some hundreds an hour. Each left 384 KiB of address space (64 KiB stack), its touched pages (not measured), 2 mappings, and 2 of the 2048 entries of `runtime_low_map`'s table (full after about 1000 threads) | Stacks of threads that are gone are used again, emptied; the TLS block is freed. Records stay, so a handle never names another thread. `BB_THREAD_RECLAIM=0` |
| Mesh LOD lists (`vk_mesh_lod.cpp`): a 48 MiB arena only appended to, and tables of every mesh ever seen | with the areas visited (not measured). Once full, every new mesh was drawn whole: slower, not larger | When full (or over 16384 meshes) everything is forgotten and made again from what is drawn, at most once in 1800 frames. `BB_MESH_LOD_RESET=0` |
| `user/meshlod/*.lod` files | one for each mesh shape ever seen (not measured) | At the start the oldest go once over `BB_MESH_LOD_DISK_MB` (256; 0: no limit) |
| Arenas merged into a larger one (`MigrateBackedArenas`) kept their memory for good | 5 to 17 arenas and 1.4 to 4.2 GiB within 4 minutes, at least 2 GiB of it dead (derived from the run of 2026-12-30: 33 pages of 128 MiB held, at most 17 can be live after 7 merges) | Freed two submissions after the merge is done on the GPU. `BB_ARENA_FREE=0` |
| The app's `logs/android-game.log` | about 250 KiB an hour in a quiet run (measured); a repeating warning could write far more | Past `log_max_mb` in `metaphor.ini` (32; 0: no limit) it becomes `.prev.log` and a new one starts |

## Fixed tables made smaller (2026-12-30)

Sizes measured in the smaps of that run; what they are is read from the code; the saving on the device is not measured yet.

- 256 MiB: queue of VRAM copies (`copy_fifo_seq`), never used without sparse arenas: not made then.
- 257 MiB: the page manager's byte for each 4 KiB of the 40-bit space, written in full at the start: now made page by page.
- 512 MiB of GPU memory: address table for shaders that follow pointers: 64 MiB (addresses below 2^37), grows when a block
  lies above. `BB_BDA_TABLE_BITS=40`: the full one.

The texture budget (`BB_GC_BUDGET_MB`) counts all GPU memory, so what the arenas give back goes to the textures.

## Idle textures (`BB_TEX_IDLE_MB`, 3584; 0 off; `BB_TEX_IDLE_SECONDS`, 30; titles other than Bloodborne)

**What the collector's numbers count** (read from the code, `GarbageCollectImages`): all the device memory the driver
reports for the process (images, buffers, arenas, VMA blocks, pipelines), less the memory shared with the game's own
data (unified memory). So `BB_GC_BUDGET_MB` is not a limit for images. With 6144 MB its first mark (70 %) is 4300 MiB,
idle time 20 s; the measured session peaked at 4067 MiB, so it never ran.

**Measured** (one session, 38 minutes): images 619 after a minute, 2415 after 38, never fewer; device memory 3099 to
3941 MiB, of which the arenas held 1.6 GiB and VMA's blocks 1.5 to 2.2 GiB.

**What this rule compares** with its mark: the memory really in use, that is the driver's number less the free room
inside the allocator's blocks (VMA's blocks minus allocated), less the images removed and not yet destroyed. The
driver's number alone does not fall when images are freed (their room stays in the blocks), so a clean-up measured on
it would have no end. Asking VMA is a few counters per run of the collector.

**Now:** while more than 3584 MiB are in use, textures unused for 30 s go, the longest unused first, at most 4 images and
about 32 MiB in a frame, until the mark is reached; the other idle textures stay. New textures first fill the room
left in the blocks.

**Why 3584** (measured session, in use minute by minute): 2094 at the start, 3000 to 3100 in the first five minutes,
3408 at 10, 3479 at 15, 3610 at 20, 3661 at 25, 3716 at 30, 3951 at most. The blocks' free room was 23 to 180 MiB, so
the two numbers differed little then; they part once textures are freed. 4096 would never have been reached. 3584 is
passed after about a quarter of an hour, when some 1.2 GiB of textures are on the chip (the rest, about 2.3 GiB:
arenas, buffers, targets), and takes about 370 MiB off the session's peak.

- Never removed: what only the GPU holds (nothing is written into the game's memory), homed images, and what is in use:
  a scene that needs more than the limit keeps all of it and loads nothing again.
- What is used again after a while and comes back within a minute doubles the idle time (30, 60, 120, 240 s); ten
  minutes with next to nothing coming back halve it.
- `Growth GPU:` ends with "idle textures removed N (M MiB), K came back within a minute, idle time S s". K near N: the
  limit is too low.
- The `Growth GPU:` line ends with the number the decision uses ("N MiB in use against a mark of 3584"). The driver's
  number at its start may stay higher: that room is used again by later textures (supposed; not seen on the device).
- Not measured: the cost of making a removed texture again, and whether 4 a frame is ever felt.

Test: `tests/mt/run_all.sh idle_textures`.

## Bounded already

- Guest thread CPU state is freed at the thread's end; fiber host stacks and contexts are pooled.
- `perf.log` rotates at 8 MiB (`perf.log.1` kept).
- Driver pipeline cache: at most 512 MB (`BB_DRIVER_PIPELINE_CACHE_MAX_MB`), 6 to 9 MB measured; the recent list 4096 entries.
- Pipelines, shader modules, programs: one for each distinct state, so they stop with the game's content (451 pipelines
  in the longest run, measured). Watch them in the `Growth GPU:` line.
- Images and buffers: collected by budget (texture cache) and by the VRAM copies' cap. Descriptor pools are used again once
  their work is done. The hidden-cull cache drops entries not seen for 16 frames; motion history drops unused entries.
- Semaphores, event flags, mutexes, condition variables, rwlock holders: freed when the game destroys or unlocks them.
  Files, mounts, sockets and save slots are fixed tables.
- A joinable guest thread that nobody joins keeps its stacks, as on the PS4 ("with stacks still held").

## To check on the device

Play or leave running for an hour or more with several loads, then `grep '^.*Growth' logs/android-game.log`. With
`BB_GROWTH_LOG_SEC=10` for a short check: after two or three loads "used again" rises and "mapped" does not.

## Phones with 12 GB (Pocket DMG, 2026-12-30)

- Android closed the game four times in ten minutes (reason LOW_MEMORY) with 2.5 to 2.7 GB free: that was the zone
  `Movable` (4 of 11 GiB), of which the GPU's driver gets nothing. All else shares the zone `Normal` (7.2 GiB).
  `BbGcBudget` looked at `MemAvailable` alone; it now takes off what is free in `Movable` (`/proc/zoneinfo`, readable
  by an app there).
- The arenas held 1664 MiB for 459 MiB used: 128 MiB each, whole from the first touch. Now 32 MiB
  (`BB_NONSPARSE_ARENA_MB=128`: as before), and a request over more than two pages merges all of them.
- `Movable` is not always there: Qualcomm's `mem-offline` driver switches its blocks off while nothing needs them (1 GiB
  managed with the game closed, 4 GiB after a run). `dumpsys meminfo` calls what is off "Lost RAM" (3.5 GB): no leak, and
  `MemAvailable` at the start says little (5.9 or 8.7 GB for the same device).
- Not proven: what set it off. All four had FSR 3.1 on, the good runs before GSR 2.

## What the GPU wrote, read back when the game writes beside it (`BB_ARENA_READ`, `arena_read`; PORT-PAD3)

**Who:** the game's heap allocator (`+0xfe84a0` takes a block, `+0xfe87b0` gives one back) writes block heads and links
into 4 KiB pages that also hold what a compute shader wrote (skinned vertices). Such a page is write-protected, and its
newest bytes are in the arena: the write faults and waits for them (`BufferCache::ReadMemory`).

**Why so long** (read from the code; the times are of the OnePlus Pad 3, Grand Trad, 60 fps limit): the "guest writes that
waited" of the `Growth GPU:` line count the first wait only, for the submission that writes the page. After it came a
copy: with a readback queue it waits for that submission alone, but Turnip has one queue, so the copy went behind all
recorded work and the command thread stood in `Scheduler::Finish` for it. In frames with such a write that thread waited
22 ms for the GPU against 9 in the others, and the frame took 39.5 ms against 24.

`arena_read` (live; `BB_ARENA_READ` at the start; 0, the default, as before):
- `1`: once the submission that wrote the bytes is done they are read from the arena's own memory, mapped for the
  processor (device memory is host-visible there). The command thread waits for that submission if it has to.
- `2`: the same, but the game's thread waits first, as before, and the command thread works on meanwhile. When the page is
  written again in that time, there is a second wait.

Only for arenas with memory of their own that is host-visible and coherent, only for writes whose tick is known. A write is noted
when its buffer is bound and again when its draw or dispatch is recorded, as submissions may go out in between
(`OpenWrites`); by 4 KiB pages, so that a neighbour written every frame does not lengthen the wait. The submissions
concerned end with a barrier towards the host. A write that is not submitted yet still costs what `Finish` did. Not cached for the
processor: the 512 KiB around the page come along only while they are 64 KiB of data or less. Not run on a device yet.
`Growth readbacks:` tells once a minute how many went which way and how long they took, with the switch off too.
Test: `tests/mt/run_all.sh arena_read` (which submission is waited for; not the memory itself).

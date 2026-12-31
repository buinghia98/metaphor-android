# Speed on the Thor: tools, changes, levers (agent `perf`)

## Done
- **Measuring mode** (`gpu/shim/bbport_perf.h`, on for every title but Bloodborne; `BB_PERF=0|1`): GPU time per render pass, dispatch run and image transfer with draws, pipeline changes, barriers, loads, stores, copies,
  uploads; frame times; CPU time by thread. One frame in 8 is stamped. Every 5 s into `user/perf.log`; make `user/perf.dump` for one frame in order plus the draw thread's parts. `tools/perf_report.py perf.log [--dump]`.
- **Tiled GPUs:** read-only depth/stencil is not stored (`BB_TILE_STORE_NONE`); render passes are no longer cut in the middle to record them in parallel (`BB_TILE_WHOLE_PASSES`). Both off for Bloodborne.
- **Hitches:** a draw now waits for its pipeline (`BB_PIPELINE_NOT_READY=wait|skip`; Bloodborne keeps skip). The driver cache file is one per chip and driver. Already there: store on disk, warm-up, `BB_GPL`, `BB_SHADER_PRECOMPILE`.
- **Shader list plug-in:** folder `<cache folder>-seed` (or `BB_SHADER_SEED`) with the store's blobs and its `profile.bin`; missing ones are copied in before warm-up. An install step must write that format
  (`vk_pipeline_serialization.cpp`): a module depends on the draw's state, so a bare list of GCN programs cannot be turned into what draws will ask for. No such writer exists yet.
- **Pacing** (`tools/android/present/bb_pace.h`): the app presents each frame at a refresh, one period after the last, with a period and a refresh of head start, and asks for the screen's rate. Rate: `BB_PACE_FPS`,
  else `BB_FPS_LIMIT` (times the Lossless multiplier); none set: off. `BB_PACE=0|1`. Frame-limit slots no longer drift. The app must come from this build (an older one ignores the field).

## Pipelines ahead (branch `warm2`)
- A new pipeline costs, at its first draw: GCN to SPIR-V on the GPU thread (`CompileModule`), then the driver (on the GPU thread, or a `bb:PsoCompile` worker when the draw is left out). Kept: modules, their state and pipeline keys in `user/cache/<title>-arm64`, the driver's own cache and the recent list beside it.
- Metaphor now leaves a draw of an every-frame pass out until its pipeline is built (`BB_PIPELINE_NOT_READY=wait` for before). Full-screen, indirect and compute still wait; translation stays on the GPU thread.
- The stored pipelines are built behind the menus in the order of their first draw (`BB_WARMUP=before` for before; `BB_WARMUP_BG_THREADS`, 1). At Turnip's one-compile gate the GPU thread goes first, then left out draws, then the warm-up.
- **A refused stored pipeline no longer hands its shaders to the next** (PORT-PAD3). With object motion (Native FG) about half the store is refused at each start: motion vertex shaders hold addresses of their session. Their fragment shader had been read already and stayed selected; the next stored pipeline without one (depth only: shadow maps, the figures' pre-pass) took it. Buildings threw no shadow, figures and wagons showed what is behind them, all session long, which of them depending on the order of the files. The store itself was never damaged, no new cache is needed. Log: `GPU: warm-up: N stored pipelines kept clear of a refused one's shaders`.
- Log, at most every 5 s: `GPU: pipelines: ahead N of M (.. drawn with); in play .. waited for, .. in the background, .. before their warm-up, .. draws left out; longest wait .. ms; .. shaders translated in .. ms`.
- Not done: modules translated ahead from the game's archives for a fresh installation. A module depends on the draw's state (`Shader::StageSpecialization`), which the archives do not hold: the host tool's made-up descriptors would not be the ones asked for. The seed folder takes a store recorded by play only.
- Test: `ninja -C out/gpu pipeline-ahead-test` (also with plain clang++, see its head). Not run on a device.

## Tested
`tests/test_bbperf.cpp`, `tests/test_pace.c` (made-up display), `test_gpl_precompile` on the Mac; `libbbgpu.so` and `bbpresent.c` build for arm64 with NDK 29. **Nothing ran on a GPU or a device:** no timing, no gain is measured.

## Try on the device, in this order
1. `BB_FPS_LIMIT=30`; check the "Measuring: on" and "read-only depth ... passes kept whole" lines, then validation (`BB_VK_VALIDATION` if wired) once: store-op none is the newest code path.
2. A minute in the heaviest place, then `perf.dump`. Compare `BB_PERF=0` (fps must match), `BB_TILE_WHOLE_PASSES=0`, `BB_TILE_STORE_NONE=0`. Pacing: log line "pacing: 30.0", `BB_PACE=0` for the difference.

## Levers for later (expected gain, risk; what in the first log decides)
| # | lever | gain | risk | decided by |
|---|---|---|---|---|
| 1 | Scene render scale with TAAU/FSR/GSR2 (needs Metaphor's scene targets in a title profile) | high | high | share of `gpu=` in passes at 1920x1080; does ms follow the size |
| 2 | Keep UBWC: images are all made mutable-format, many with storage use (`texture_cache/image.cpp`) | high? (guess) | medium | `load_b`+`store_b` high and ms/MB poor; Turnip `TU_DEBUG=noubwc` changes little |
| 3 | No loads of fully overwritten targets; drop depth stores never read | medium | medium (not provable ahead: by history) | `load_b`, `deadz_b` |
| 4 | Passes cut by barriers or feedback loops | medium | medium | `brk_barrier`, `brk_copy`, `repeats`, `feedback` |
| 5 | Smaller shadow maps | medium | medium | ms of depth-only passes and their size |
| 6 | `RelaxedPrecision` (half) in translated fragment shaders | medium | medium (banding, wrong results) | long fragment passes with few draws |
| 7 | Variable rate shading for effect and post passes (if the driver reports it) | medium | low-medium | ms of full-screen passes |
| 8 | Heavy compute post passes at half size or every other frame | medium | medium | `dispatch cs` lines |
| 9 | Vertex and binning work (shadow culling, simpler position shaders) | unknown | high | passes whose ms stays when the scale drops |
| 10 | CPU: recording threads, texture binding | low unless CPU-bound | low | `T` lines near 33 ms while GPU is below 30; `X` parts |
| 11 | Async compute on its own queue | low (Turnip offers one queue: not checked) | high | dispatch ms |
| 12 | Pipelines ahead (seed, `BB_GPL=1`) | hitches only | low | `compiles`, `max=` |

## Hooks and notes for others
- `upscale`: to see your passes in the log, call `GpuProfiler::Get()->Mark(key, name)` (when not null) before them on the draw scheduler.
- `framegen`: pacing follows the Lossless multiplier by itself; another generator sets `BB_PACE_FPS` to what reaches the screen, or calls `BbPresent::Client::SetPace`.

## CPU time of the renderer's threads (branch `cpu2`)
- **Sampling** (`gpu/shim/bbport_sample.h`; watcher on by default, `BB_CPU_SAMPLE=0` off): `touch <user>/sample.go` while playing; 10 s
  later `<user>/sample.txt` has each thread's stacks and CPUs. Name them on the Mac with the unstripped libraries of the
  same build: `tools/mt/sample_report.py sample.txt --build out/build`. `BB_CPU_SAMPLE_SECONDS`, `_HZ` (499),
  `_THREADS` (name prefixes: `bb:DrawRec,shadPS4:GpuComm,bb:VkRecorder,bb:DrawPrep`).
- **Per part, coarser:** `touch <user>/perf.dump` gives `X` lines (ms per frame of the draw thread's parts).
- **Placement:** `BB_DRAWREC_CPUS=<list>` (new), `BB_GPUCOMM_CPUS=<list>`; off by default.
- **Build:** ThinLTO is on unless `BB_ANDROID_LTO=0` (that one is for quick links only: ship and measure with LTO).
  `MT_PGO=generate tools/mt/build.sh`, run with `LLVM_PROFILE_FILE=<dir>/bb.profraw` through the slow places for some
  minutes, pull it, `llvm-profdata merge -o out/pgo/default.profdata bb.profraw` (NDK's llvm-profdata), then
  `MT_PGO=use`. A changed function is compiled without its profile.
- **Not title bound, but different from Bloodborne** (read from code, not measured): frames do not run ahead
  (`BB_SUBMIT_AHEAD` 0 here, 2 there; unsafe to assume for this game), measuring mode is on (`BB_PERF=0` off).

## Clears and loads on a tiled GPU (agent `gpu2`; built for arm64, nothing run on a GPU)
On for every title but Bloodborne; each switch takes 0 to turn it off.
- `BB_DEFER_CLEAR`: a clear of a whole single-level color image is recorded only at its next use; a render pass that begins on it takes it as `loadOp CLEAR` (with reduced scene targets on the proxy, and the proxy is neither written back before nor filled after).
- `BB_CLEAR_PASS_JOIN`: the draws after the one that began a pass with a clear stay in that pass (before: it ended and began again with loads).
- `BB_PASS_DISCARD`: no load of a color target that the pass's first draw overwrites whole (proof in `Rasterizer::OverwrittenTargets`, `vk_pass_load.h`; test `tests/test_pass_load.cpp`). `BB_PASS_LOG=1` names each full-screen draw and why it still loads. The shader cache is rebuilt once (`ShaderMetaVersion` 8).
- Reduced scene passes: `BB_PASS_DISCARD` judges them in the guest's coordinates.
- `BB_NULL_TARGET_TRIM`: color slots after a pass's last image are left out of pipeline and pass; a shadow pass with a pixel shader and no color target no longer splits.
- The upscaler's work has labels of its own (`upscaler camera motion`, `TAAU`/`FSR 3.1`/`GSR 2`, `sharpen`, `write back`, `inputs and reactive mask`, `opaque snapshot`).
- `tests/run_scene_mac.sh`: the scene targets' test on the Mac (MoltenVK, offscreen; after an Android build).

### Hot spots fixed from the first sample (field, 32 fps; shares are of that thread's samples; gains not measured)
- Command thread, ~30 %: the dirty register blocks were walked and merged bit by bit (libc++'s `std::bitset`): `PostDraw`,
  `RegsState::Update` / `Accumulate`. Now `video_core/amdgpu/block_set.h`, word by word, same order.
- Recording thread, ~20 %: a futex wake at every packet while the command thread sat in a drain. Now only the publish that
  reaches what it waits for (`vk_progress_event.h`; `BB_DRAW_PIPE_WAKE=every` as before).
- Command thread, ~1.5 % each: a clock read at every draw for the pipeline statistics line; the 32-word block compare (NEON).
- Test: `tests/test_cpu_paths.cpp` (and `cp-fastpath-test` for the dirty blocks).
- Seen in the sample, not changed: `DrawRec` and `GpuComm` had about three quarters of their samples on the little cores
  (0-2). Try `BB_DRAWREC_CPUS=3-7 BB_GPUCOMM_CPUS=3-7`.

## Vertex cost (round three; nothing measured on a device yet)
- `perf.log` counts `indices` per segment (indices or vertices times instances; indirect draws are not counted).
- `BB_UBO=2`: constants as uniform buffers bound at their data, so the shader has no offset from the push data and Adreno's compiler can keep them in constant registers. `BB_UBO=1` (offset in the shader) measured slower on Bloodborne.
- `TU_DEBUG=sysmem` is set by Metaphor's start scripts only. Mesa's Turnip picks tiles or not for each pass by itself (`TU_AUTOTUNE_ALGO`: `bandwidth` by default, which does not count vertex work; `profiled` times both). Whether the bundled V41 has these is not checked.
- Scene proxy resolves are labelled by who asks. `BB_SCENE_DEBUG=<file>` now covers one whole frame.
- `BB_GEOM_STATS=1` (slow while on): once a second `GeomStats shadow` (draws and indices outside the light's view, unchanged since the frame before, skinned on the GPU, instanced, index sizes, cull settings), `GeomStats skinning` (dispatches, outputs written twice or read by no draw) and, once for each pair of programs, `GeomStats state` (depth test, stencil, discard, cull). The off-view proof is `vk_geom_bounds.h` (`tests/test_geom_bounds.cpp`).

## Simpler index lists (`BB_MESH_LOD`, `BB_VIEW_CULL`; off by default)
- Static meshes of the shadow program `25ce1b58` (16-bit triangle lists, position only) get up to four index lists of the same vertices (`vk_mesh_simplify.*`, ported from mt-engine without the thinning), made once on an idle-priority thread and kept in `<user>/meshlod` by content hash. Drawn where the measured error shows as at most `BB_MESH_LOD_ERROR` (0.5) texels of the shadow map.
- Unchanged data is what the write tracking says: the meshes' pages are write-protected (`MeshLod::Written` from `Rasterizer::InvalidateMemory` and the other write notes), GPU-written ranges are never used, a mesh written three times is left alone. A write through a second mapping of the same memory would not be seen (the texture cache has the same limit).
- `perf.log`: `indices` is what was drawn, `lod_saved` what was left out. Tests: `tests/test_mesh_lod.cpp`.
- A mesh is the vertices its indices name (a draw often indexes a large shared pool; taking the pool made the first lists 40 to 280 units coarse and nothing was saved on the first run). Lists are made at a quarter, half, one and two times the error the draw's half texel allows; a write near a mesh only makes the next use compare its bytes.
- `BB_MESH_LOD_LOG=1` (or `BB_GEOM_STATS=1`): every 5 s, draws and indices per outcome, units a texel, and the ten heaviest meshes with their lists.
- `BB_MESH_LOD=gbuffer` (`all`: shadows too): the camera's draws. The position matrix comes from the program's own words (`vk_vs_position.*`): over the game's preset shader file 6,211 of 6,922 vertex programs are proven, among them every G-buffer program seen in the logs; the three inverted-hull outline programs (`0d9fb064`, `ac447fff`, `7d7a4c2c`) are not and follow the mesh's list. One list for each mesh (by indices) a frame, from what all of last frame's draws of it allowed: `BB_MESH_LOD_PIXELS` (0.5) at the nearest corner of its box, whole at the near plane. Whole too: blended G-buffer draws, depth bias, discard, any other draw that cannot prove its position. Lists keep seams (all other attributes of the G-buffer draw), at errors of 0.5, 1.5, 5, 15 and 45 units. One frame behind the camera; two surfaces in one plane without bias or blending are not recognised.
- `BB_MESH_LOD_NOMINAL=1` (off; with `BB_MESH_LOD`): a level is judged by the limit it was pulled with, as our Rust engine judges (a mean distance; the worst point may be many times farther), within `BB_MESH_LOD_PIXELS` (then 1 by default). A level whose measured worst error would show as more than `BB_MESH_LOD_GUARD` (4) pixels is not used. No thinning of small pieces: the Rust engine makes what stays larger, which needs points that do not exist. Modelled on our engine's square: 50 % of the indices at 0.5 pixel, 58 % at 1, without the guard; not measured on the device.
- Since then one list for each copy of a mesh a frame, not for each mesh: copy = hash of the first 64 bytes of the transform constants at `s4` (`mtxLocalToWorld` by the program's own names), which also the unproven outline programs take, so hull and body agree. A copy with no frame before it (new or moving) takes what all copies of the mesh allow. A copy drawn without its G-buffer draw while the G-buffer drew the mesh (the constants did not match) keeps the whole mesh for 600 frames. Given up meshes are summed by reason in the log (`MeshLod given up:`), for the GPU's writes by the test that said so. Lists queued for the worker: those drawn lately first, the largest first.
- `BB_VIEW_CULL=1`: proven draws whose box is wholly outside one clip plane are not recorded (`culled` in `perf.log`).

## Cluster culling (`BB_CLUSTER_CULL=1`, off by default; not run on a device yet)
- A draw of 3000 indices or more with a proven position (16-bit triangle list, no restart) is cut into runs of `BB_CLUSTER_SIZE` (128) triangles of the game's own list; a run whose box is wholly outside one clip plane is not drawn (`vk_cluster_math.h`; depth planes only where the pipeline clips there). Order is kept, neighbours and one-run gaps are joined, ranges go out with `VK_EXT_multi_draw` or one draw each. Shadow and camera passes alike: nothing visible goes, so passes cannot disagree. Unproven programs, and pixel shaders that read the primitive's number, draw whole (`ShaderMetaVersion` 9).
- Boxes are made at the first draw of a mesh (no worker), the mesh's memory watched and compared as for `BB_MESH_LOD`; results are kept while the matrix is unchanged.
- `perf.log` per pass: `indices` (drawn), `cl_outside`, `cl_left_out`, `cl_ranges`. With `BB_MESH_LOD_LOG=1`: the share outside, shadow and camera.
- Tests: `tests/test_cluster_cull.cpp` (exactness over random views, merging, page watching; host costs for a 360,000 index mesh: boxes 0.5 ms once, test 3 us a draw), `tests/run_vs_position.sh` (the proof: under 1 us for a short program).

## Cluster culling on the Thor (2026-12-29, steppe, 1920x1080 native, `TU_DEBUG=sysmem`)

On by default (`BB_CLUSTER_CULL=0` switches it off). Runs of the game's own index list outside the view or the light are not drawn.

| Runs (triangles) / gaps drawn along | GPU ms | main pass ms / ranges | shadow ms / ranges |
|---|---|---|---|
| off | 37.3 | 10.0 / 203 draws | 5.4 / 245 draws |
| 128 / 128 | 39.6 | 11.9 / 2104 | 5.2 / 1909 |
| 768 / 768 | 35.7 | 9.0 / 74 | 4.5 / 78 |
| 4096 / 4096 | 36.0 | 9.1 / 34 | 4.7 / 34 |
| **128 / 1024 (now)** | 34.9 | 8.7 / 113 | 4.0 / 114 |
| 128 / 3000 | 34.5 | 8.7 / 77 | 4.1 / 86 |

One more range costs about 0.8 us, as much as about 900 triangles outside the view. About 52 % of the tested shadow
indices and 42 % of the camera's lie outside; about 30 % are left out now.
Mesh lists (`BB_MESH_LOD`) brought nothing here: the heavy meshes are landscape pieces whose triangles are already large.

### Lists sorted by place (`BB_CLUSTER_SORT=1`) and facing (`BB_CLUSTER_CONE=1`); not run on a device yet
- On the low-priority worker a mesh's triangles are split at the middle of their longest side down to runs (k-d), so a run is compact; in memory only, in the 48 MB arena. Within a run the list's order stays unless another reuses more vertices. Shadow draws take it at once. The camera's passes take it per mesh from frame to frame, only while no draw of the mesh showed the order the frame before (blending, depth bias, no plain depth test, primitive number read). What can then differ: which of two triangles of one mesh at exactly one depth wins.
- Host, 360,000 index terrain, random views, gaps of 1024: left out 43 % as listed, 74 % sorted; 20 ranges to under 5 (patches in random order). Vertices worked out per triangle, list of 16 / 32: rows 1.00 / 1.00 to 1.05 / 0.66, patches 1.02 / 0.63 to 0.86 / 0.73.
- `BB_CLUSTER_CONE` only counts ("turned away" in the `clusters` log line): the share of the drawn indices in runs that face away for the pipeline's culling. Nothing is left out by it.

## Pipeline changes (measured on the Thor, district: no gain)
- `BB_BIND_SKIP` 0 and 1: main pass 12.30 and 12.30 ms. Of 1,090 draws in the G-buffer passes 616 keep the pipeline, 471 change it, all with other code; 57 pipelines.
- `BB_MESH_LOD=all` with `BB_MESH_LOD_PIXELS=2 BB_MESH_LOD_ERROR=2` (four times the error): 17 % fewer indices, about 1 ms.
- The renderer bound a pipeline before every draw, also the one bound already. Mesa's `tu_CmdBindPipeline` (main branch; the bundled V41 not looked at) has no early return: each bind marks program, constants and descriptor state to be sent again. `BB_BIND_SKIP` (on, not for Bloodborne; 0 off) leaves the bind out while the handle and the pass are the same (`Scheduler::BindEpoch`).
- `BB_PIPE_STATS=1`: every 5 s, for the passes with three color targets or more and for the rest, averages a frame: draws with the pipeline of the draw before, changes, how many differ in state only or not at all in code, returns to a pipeline the frame had, and what differs.
- Already dynamic: viewport, scissor, depth and stencil state, cull, front face, color write masks, vertex input. Baked in: the programs, blending, color formats, topology, polygon mode, depth clamp and clip, samples.
- Opaque draws are not reordered by pipeline: it would need a proof that no two of them land at the same depth on a pixel (the later one wins with less-or-equal) and that none discards or writes depth; nothing in the draws gives the first.

## Who the GPU waits for (branch `cpu2`)
- **Frame's chain, read from code** (copy mode, `BB_GUEST_IN_PLACE=0` or unified memory: labels written as recorded): the game
  submits lists; after `sceGnmSubmitDone` its next submit waits until the command thread has decoded everything (not for the
  GPU); the flipping thread waits for the GPU to finish the frame before (`BB_FRAMES_AHEAD` 1); a command stream that writes
  a display buffer waits for its flip label, which the present thread resets when it takes the next flip. The GPU profile
  shows two submissions a frame, so the GPU starts a frame only when nearly all of it is recorded.
- **Timeline:** `touch <user>/timeline.go`; 5 s later `<user>/timeline.txt`; `tools/mt/timeline_report.py timeline.txt --lib
  out/build/gpu/libbbgpu.so` splits the GPU's idle time by what the threads did then (`tests/test_timeline_report.py`).
- Submissions within the frame: see "Submissions within the frame" below.
- Flips without a frame limit are now taken as they come (slots of one vblank, so nothing runs faster than 60), not at the
  next vblank tick; `BB_FLIP_AT_ONCE=0` as before. With a frame limit (the app's default 30) they already were.

Sorted runs (`BB_CLUSTER_SORT=1`, off): 53 % of the shadow and 42 % of the camera indices left out; shadows 3.7 ms, main pass unchanged.
Capital, district of the cathedral, the slow view (walk in from the street): 39.0 ms off, 38.1 with culling and sorting,
38.4 with `BB_MESH_LOD=all` on top. There the geometry is in the picture; with GSR 2 "performance" the main pass still takes
9.5 ms (725 draws, 426 pipeline changes) and the chip waits 4 ms a frame for the processor. Those two are the next levers.
Steppe with culling and GSR 2 "performance": 31 to 32 fps (28.8 before).

## Soft draws at half size (`BB_SOFT_HALF=1`, off; `4` a quarter of the width; not for Bloodborne)
Census in front of the fort (`BB_SOFT_CENSUS`, `tools/mt/soft_report.py`): the smoke pass is the 100 draws into the scene
colour that follow one another, all alpha-over, depth tested and not writing it. Six of them (runs of 4-5 M samples each)
hold 98 % of its samples: 18.5 screens native, 21 with GSR 2 performance. (The report's share of "all draws into the scene
colour" was too low: the opaque 32 % are full-screen passes elsewhere.) So 7.65 x 0.98 x 0.75 less about 1.1 ms: about 4.5 ms
native, 5 ms with GSR 2 performance. An estimate, not measured.
- `vk_soft_half.*`: eligible draws (blend state, depth use, shaders, position proven from the vertex program, triangles of
  `BB_SOFT_HALF_TRI` = 4000 pixels or more) are drawn with the game's own pipelines into a half-size RGBA16F target, depth
  tested against the nearest depth of each block (`soft_depth.frag`), and laid over the full picture by `soft_up.frag`
  (bilinear weights over relative depth difference; beside an outline it looks one ring further). Cleared to (0,0,0,1) and
  blended as the game blends, the target holds premultiplied colour and what the picture keeps.
- A run starts with a draw of `BB_SOFT_HALF_START` = 0.5 screens and is taken when its counterpart of the frame before
  covered `BB_SOFT_HALF_AREA` = 4 screens (so the first frame takes none).
- Run log, every 5 s: `SoftHalf, a frame: ...`.
- Test: `tests/run_soft_half_mac.sh` (math; the two shaders on MoltenVK against a full-size reference: at half size worst
  difference 0.004 of 1, at a quarter 0.04, a figure in front of smoke unchanged). The renderer's own path has not run on a GPU.

## Thor, 2026-12-29 evening (sysmem, 1080p)
- District, `BB_MESH_LOD=all BB_MESH_LOD_NOMINAL=1` (one pixel, a level per copy): main pass 15.0 to 8.35 M indices, 12.19 to 10.52 ms; shadows 4.20 to 3.50 ms. Strict (`NOMINAL` off): 13.9 M, 11.96 ms. No fault seen in a still picture; not looked at while moving. Off.
- So a million indices is about 0.25 ms; most of the main pass there is neither triangles nor pixels.
- District, timeline: GPU idle 0.37 ms a frame native, 0.63 ms with GSR 2 performance.
- In front of the fort: 25.7 fps native, 27.1 with GSR 2 performance. The smoke pass (100 draws, 7.6 to 8.6 ms) comes after the upscaler and stays at 1080p.

## Draw order in the G-buffer (BB_DRAW_SORT, off)

Thor, district, native: nominal lists took 6.7 M indices off the main pass and only 1.7 ms (about 0.25 ms a million), and a quarter of the pixels still takes 9.45 ms. The guess that the rest is pipeline changes is **refuted on the Thor**: `unsafe` sends 36 changes instead of 426 and the main pass takes 12.80 ms instead of 12.17 (`BB_PIPE_STATS` on in both), the GPU idles more. `1` finds nothing to move (353 -> 353): most draws have no proven box. Stays off.

- `BB_DRAW_SORT=unsafe`: **for measuring only, the picture may be wrong.** All opaque G-buffer draws of a stretch go out grouped by pipeline, without any proof of the order not showing.
- `BB_DRAW_SORT=1`: a draw moves forward to the last draw of its pipeline only past draws it cannot meet: apart on screen, or (same channels, depth and stencil rules) apart in depth, by the boxes of what their indices name under their own matrices, two pixels and 2e-6 of depth wider. A shared pixel at the same depth would be one point in both boxes. The depth margin is supposed to cover rounding, not measured. Nothing passes: draws without a proven position or a box (yet), instanced draws. A stretch ends at: blending (other than one/zero), logic op, depth bias, discard or depth from the shader, depth tests other than nearer-with-write or equal, stencil other than "always passes, the passing pixel writes", shader writes to buffers or images, a barrier, a new pass or other targets, any other command, a query.
- How: the commands of a held draw are recorded as always (descriptors, constants and dynamic state are taken then) into chunks of their own and relinked in the new order; the pipeline bind and the dynamic state go only where they differ. In-place buffers are read when the chip runs the draw, as before.
- With `BB_PIPE_STATS=1` a `DrawSort` line every 5 s: held draws, stretches, pipeline changes as given and as sent, time to order, what was not held and why.
- Needs deferred recording. Boxes are read from the same memory the cluster culling watches, so meshes the GPU wrote have none.

Given up meshes on the Thor: 459, 9.0 M indices, all "page tracker (newer in a VRAM copy)". A safe fix would be, not built: when such a range is asked for and the GPU has been done with its last write for some frames, download it once into guest memory through the buffer cache (on the GPU thread, after the writing submission's tick), clear the tracker's mark for exactly those pages, and watch them as any other mesh; a later GPU write marks them again, and every use still asks. To check first: who writes them (one copy at load, or skinning every frame, where this would be wrong and costly) and that the download does not undo the VRAM copy's use by other readers.

## Probe of the G-buffer pass (BB_PASS_PROBE, off)

Measuring only, the picture is wrong. `BB_PASS_PROBE=<mode>`, or `BB_PASS_PROBE_FILE=<file>` with the mode as its text (read about once a second). Set at start: a second pipeline without fragment shader is then built for every G-buffer pipeline. Modes: `stats` (nothing changed), `scissor` (one pixel), `discard` (rasterizer discard), `nofs` (no fragment shader: depth is written, colours not; shader discards are gone too), `onetarget` (write masks of targets 1.. zero; Turnip then turns LRZ writes off, so it mixes two effects), `tiny` (3 indices a draw). Indirect draws take the state modes only. Every mode prints two lines every 5 s: depth, stencil, discard and blend shares of the draws, vertex size, and triangles by the pixels their draw's box leaves each.

Read from the code, not measured:
- LRZ in Turnip (da3f9ea9b1) works in sysmem on the Adreno 740 (`has_lrz_feedback`). What turns it off: `VK_COMPARE_OP_EQUAL` (that draw), a change of direction with depth write (the rest of the pass), stencil that can fail (writes, rest of the pass), stencil written on a passing pixel unless every depth-writing draw does it as always/replace/keep with one mask (rest of the pass), blending or a target left unwritten with depth write (writes, rest of the pass), shader discard (writes, that draw), shader depth. A loaded depth keeps the LRZ of the earlier passes (direction tracking in the GPU). `TU_DEBUG=perf` prints the reason when it happens.
- Vertex and index data are copies in the buffer cache's arena (no guest memory in place on this device), in the first device-local memory type: coherent, not CPU-cached. The chip reads them through its own caches. The mesh lists' arena likewise.

### Measured with the probe (Thor, district, native; main pass, ms)

| mode | ms | what it says |
|---|---|---|
| stats | 12.17 (again 12.15) | |
| scissor | 8.26 | pixels cost 3.9 |
| discard | 8.28 | rasterizing without shading about 0.2 |
| nofs | 8.43 | pixel shading and colours about 3.7 |
| onetarget | 11.60 | targets 1.. written: 0.6 at most |
| tiny | 2.44 | draws and state 2.4 |

So: draws and state 2.4, vertex work about 5.8, pixels about 3.7. LRZ works (`TU_DEBUG=nolrz`: 12.90 against 12.13). 4.7 attributes and 41.8 bytes a vertex; all draws depth less with write, no stencil, no blend, 5 % discard. The triangle-size line said "no box" for 98 %.

## Vertex reuse of the lists (offline, on the capital square's meshes)

Vertex program runs a triangle with a FIFO of 16 (14 to 128, and LRU, give the same picture; the Adreno 740's real scheme is not known), 478 meshes of the PS4 files, weighted by copies:

| list | triangles, M | runs a triangle | floor (vertices named / triangles) |
|---|---|---|---|
| the game's own | 9.66 | 1.071 | 1.03 |
| the game's, reordered (Tipsify, 16) | 9.66 | 1.085 | |
| sorted by place, runs of 128 | 9.66 | 1.312 | |
| simpler 1.5 cm | 3.52 | 1.672 | 1.65 |
| simpler 5 cm | 2.88 | 1.851 | 1.83 |
| simpler 15 cm | 2.73 | 1.899 | 1.89 |
| simpler 45 cm | 2.67 | 1.909 | 1.90 |

The game's order is at most 4 % from the floor. Simpler lists need more runs a triangle because what is left has more vertices a triangle (small pieces and seams stay): their order is at the floor, reordering gains 1 %. So 64 % fewer triangles at 1.5 cm are only 43 % fewer runs, which fits the device (6.7 M indices gave 1.7 ms of 2.6). Sorted lists (`BB_CLUSTER_SORT`, off) cost 22 % more runs; reordering inside a run does not win it back. Nothing was changed.

## Hidden draws (BB_OCCLUSION_STATS=1, off)

Measuring only: an occlusion query and a vertex-run count around every G-buffer draw (not the indirect ones), read up to five frames later without waiting. Every 5 s: share of draws and of indices with no sample passed, by draw size, and vertex program runs a triangle for the game's lists and for the simpler ones. A draw seen when drawn but covered later counts as seen: the hidden share is a lower bound. Nothing is measured while the game has an occlusion query of its own open.

Leaving hidden models out without them coming in late (not built):
- Never decide by an earlier frame's query alone: that is what comes late when the camera turns.
- Safest: occluders of this frame. The large triangles of a few big near buildings are rasterized on the processor into a small depth picture (say 320x180, a cell only where wholly covered), and a model is left out when its box lies behind it everywhere. No lateness, costs processor time.
- Or on the chip: draw those buildings first, make a depth pyramid from this frame's depth, test the other boxes and draw them indirectly. No lateness either; it cuts the pass once and needs the draws' data indirect.
- Last frame's depth, reprojected, is cheaper but can be a frame late at what was just uncovered.
- In any form: all passes of one copy (body and outline) together, shadows never by the camera's view, and only static things as occluders.

## Hidden draws left out (`BB_HIDDEN_CULL=1`, off; not for Bloodborne; `vk_hidden_cull.*`, `vk_hidden_math.h`)
**The first form (a cover rasterized on the processor from large triangles of last frame's occluders) left out nothing on
the Thor** (district): 15 occluders, 319 triangles in 2.1 ms (the budget), 0 of 396 tested draws hidden, also with 4 ms
(635 triangles); 116 draws came before the cover was ready; the drawing thread spent 3.9 ms. No fault was found offline
(its test passed against exact visibility): most likely too little cover, with a block needing to be filled whole. It is gone.

Now the cover is the depth that exists anyway:
- After the G-buffer `hidden_reduce.comp` writes the nearest and farthest depth of each 8x8 block to memory the processor
  reads, kept with that frame's camera. A later frame takes the newest finished one without waiting (4 frames old at most),
  builds a pyramid and tests each box in the PICTURE's camera (the draw's matrix taken back through this frame's camera);
  a box costs at most 16 reads.
- **The margin.** Seen from an eye `d` away, a sight line to the box passes at view distance `Zx` within
  `f / cos(a) * d * (1/Zx - 1/Zp) * Zp/(Zp - d)` pixels of the box's place in the picture (`f` pixels per unit at distance
  1, `a` the angle off the axis). The first proposed form (`f d (1/Z_cover - 1/Z_box)`) lacks the last two factors, which
  matter for moves along the axis and at the picture's edges; `Zp` is the box's FARTHEST depth, `Zx` the nearest depth in
  the widened area. Things that move (people, carts: the cover or the box) add `2 m / Zx`, `m` = `BB_HIDDEN_CULL_MOVE`
  (15 units = 15 cm) a frame.
- **What is a proof and what is not.** Eye unmoved (standing, turning): every sight line is one of the picture's, so hidden
  stays hidden; the only gap is a slit narrower than a pixel between its samples. Eye moved: the picture cannot prove it.
  Asking that the FARTHEST depth of the widened area be nearer than the box does not help (refuted by the made case in the
  test: post, wall with a slit behind it, box behind the slit; post and wall are both nearer than the box, and a step shows
  it). What can show of a wrong one is at most a strip as wide as the parallax between the near and the far layer,
  `f d (1/Z_near - 1/Z_far)`: with 46 cm, 10 m and 20 m about 38 px.
- Drawn without a test: outside the picture, no picture or an old one, the eye moved more than `BB_HIDDEN_CULL_JUMP` (100) a
  frame (a jump), another focal length, another view.
- Camera of a frame: `position matrix . world^-1` of two different meshes that agree (world = the 16 numbers at s4).
- All passes of a mesh's copy alike, an outline hull with its body; the shadow pass is never touched.
- **On the Thor, first form** (district): standing 128 draws and 3.6 M indices left out, main pass 12.22 to 10.65 ms
  (`MOVE=0`: 176 draws, 4.0 M, 10.32 ms), but the frame stayed at 38 ms: the drawing thread paid 1.7 ms (boxes 0.47, pyramid
  0.40, 0.84 for the rest) and the chip waited more. Walking straight ahead (eye 46 units since a picture 2 frames old)
  0 of 445 were left out. That log had no reasons; the only rule that differs from standing besides the margin was the one
  layer asked for a moved eye, and a real street (ground, things in front) rarely has one layer in the widened area.
- **Now.** The layer rule is off (`BB_HIDDEN_CULL_LAYER=0.1` for it). The pyramid is built on the thread `bb:hidden`, which
  also does the waiting. A still mesh (indices, vertices, world matrix) keeps where it stands and its box: each frame only
  `camera x stands` is compared with the draw's matrix (10 ns on the Mac against 62 ns working it out), and the box is looked
  up again when the mesh cache's epoch rose or every 8 frames (`BB_HIDDEN_CULL_RECHECK`; what the chip writes raises no
  fault, so a mesh it starts to write can keep an old box for that long). Cluster runs are no longer tested (0.00 M gained,
  and the cluster lists were worked out again for every large draw; `BB_HIDDEN_CULL_RUNS=1`). Counters now say why a box was
  kept. Expected on the drawing thread: 1.7 ms to 0.2-0.6 ms (estimate).
- Random streets on the Mac, layer off: turned 0 wrong of 40 337 left out; moved up to 30: 6 of 78 743 (0.8 in 10 000;
  median 22 samples of 320x176, the largest a sliver of about 12 x 100 px at 1080p); straight ahead 46: 2 of 74 989 (about
  12 x 18 px); up to 150: none of 19 516; people and things moving 15: 3 of 40 008. A wrong one can stay for as long as the
  eye keeps moving past the same gap, not only one frame.
- **One frame old is not to be had without waiting:** the chip is a frame behind (it is the limit), so it reaches the depth
  of frame N-1 while frame N's draws are already being recorded. The drawing thread now takes a newer picture in the middle
  of the G-buffer when one is built (counted as "newer mid-frame").
- **Draws without proof or box** (169 of about 700 then, not told apart; now two counters). Unproven vertex programs of the
  district's kind are `ac447fff`, `7d7a4c2c`, `0d9fb064` (execution mask) and `6d18d3e3` (position not affine): the proof
  would have to follow masked writes. No box means the mesh cache gave the mesh up or has not copied it: in the district
  459 meshes with 9 M indices are given up for "newer in a VRAM copy"; the download fix noted above would reach those.
- Test: `tests/test_hidden_cull.cpp` (random streets against exact visibility, turned and moved eyes, moved things; 93 % of
  what was hidden in the picture is found standing). This second form has not run on a device.
- **Second form on the Thor** (district, standing): main pass 12.2 to 10.9 ms, still 1.43 to 1.51 ms on the drawing thread
  (constants 60, setup 170, test 1200 to 1280 of which boxes 227 to 299 and judging about 190), 354 boxes looked up a frame
  with the camera still, 187 boxes kept as past the picture, 169 without a box; 0.5 fps standing, nothing walking.
- **Third form** (not yet on a device). Causes read from the code, not measured: the boxes were looked up again whenever ANY
  watched mesh had been written near (one counter for all of them) and every frame for meshes without a box; a place a
  moving thing had been stayed in the table for 600 frames; six clock calls a draw. Now: each mesh has its own flag, raised
  by a write near it; unchanged boxes are looked up every 64 frames (`BB_HIDDEN_CULL_RECHECK`; only for what the chip
  writes, which raises no fault, so a mesh the chip starts to write can keep an old box that long), meshes without a box
  every 16; a flat table pruned every 32 frames; the cycle counter. A box that reaches past the picture: with the camera
  still, what is past it is not on the screen and does not count; with the camera moved, the box is cut to this frame's
  view first (gains about 1 % in the test; 0.2 us a box on the Mac).
- **Verdict:** I expect 0.5 to 0.8 ms on the drawing thread, not under 0.4: the per-draw setup (about 0.2 ms) and the test of
  550 boxes (about 0.2 ms of judging plus the table) are the price of the method. Where the processor limits (the district,
  with all levers on), 1.3 ms less on the chip buys nothing and 0.5 ms more on the recording thread costs. Keep it off
  there; it is worth it only where the chip limits.

## Smoke at half size on the Thor (BB_SOFT_HALF, on by default; 0 off, 4 a quarter of the width)
In front of the fort, off to on: native 25.1 to 28.8 fps, the smoke pass 9.2 to 3.2 ms (plus 0.5 for depth and blend-up); GSR 2 "performance" 27.5 to 30.8 fps, 7.4 to 2.4 ms. Full-size pictures while walking: no rims around figures, sword, railings; no blocks.

## Hidden in the district (BB_OCCLUSION_STATS)
Native, start view: 7.4 M of 15.0 M indices and 362 of 723 draws of the G-buffer have no visible sample. Vertex program runs a triangle 1.09.

## Open: a rare GPU hang 1 to 5 s after a save is loaded
Three sessions of about 40 on 2026-12-29 after 17:19 (17:24, 17:33: one fault each, recovered; 19:21: context lost, "GPU library assertion failed"). Stuck in the shadow pass. None from 16:13 to 17:19; `BB_CLUSTER_CULL` came in at 17:19. Not proven. Kernel log: `dmesg | grep kgsl | grep 'ctx '`.

## The rare GPU hang (about 5 % of loads, in the first seconds of a scene)

**Measured.** Every fault has `status 00800005`: only the command processor and its bus are busy (RBBM_STATUS), no vertex, shader, raster or backend block; no page fault, no opcode error. 40 loads with breadcrumbs: 2 sessions, 3 faults, all recovered. They stopped at (a) the beginning of a pass of 16384x16384 with no attachment, nothing of `ib2` left, so in the driver's own commands at the pass's start; (b) the shadow draw `25ce1b58`, 43,806 indices, one culled range sent as multi draw (the same draw as in the first crash); (c) a `386f951b` draw of 468 indices, the game's own list, no ranges. **Cluster culling and multi draw are cleared**: (a) and (c) have neither. All are in passes without colour. The vertex programs and the range bounds were cleared before.

**From Turnip's source (da3f9ea9b1), not measured.** With `TU_DEBUG=sysmem` the Adreno 740 still has two command processors in play (BR draws, BV for binning and LRZ). The waits between them around sysmem passes are mostly patched out (no pass here uses concurrent binning), but: every sysmem pass begins with a `CP_THREAD_CONTROL` that turns concurrent binning off; a transfer, blit or clear into a depth image runs `tu_disable_lrz`, whose wait of BR for BV (and of BV for a resource-list flag) is not patched out; LRZ of a loaded or cleared depth is set up with events and a fast clear (partly by a blit where the flag RAM does not cover the image, as at 16384x16384). An empty pass still does all of the pass's begin and end. Which of these can be left waiting cannot be told from the source. The markers are written by the back end when the work before is done, so with the chip idle the command processor is at or after the last one; where BV is concerned, the `ib2` in the kernel's line may not be the one that waits.

**The page table growing** (`BDA page table: N pages bound`) is a sparse bind of new memory to unused pages of one buffer while the chip works, and a copy into them; it is near two of the faults and not near the third (by clocks matched by eye). Not excluded.

**To take one suspect away** (each alone): `TU_DEBUG=sysmem,nocb` (no concurrent binning code at all), `sysmem,nolrz` (no LRZ), `sysmem,nolrzfc` (no LRZ fast clear), `BB_SKIP_EMPTY_PASS=1` (the empty pass is not begun), `BB_SPARSE_BDA_TABLE=0` (the page table bound whole at start), `BB_NONSPARSE_ARENAS=1` (the buffer arenas without sparse binding).

**To raise the rate**: `BB_HANG_STRESS=<modes>` repeats an operation every frame, `BB_HANG_STRESS_N` times (32): `passes` (empty 16384x16384 passes), `depth` (a depth image cleared and then loaded), `copy` (a copy into a depth image, then a pass), `new` (a new depth image every frame, then as `depth`), `bind` (pages of a sparse buffer of its own bound and unbound). Each operation has a breadcrumb (`pass stress ...`). A mode that hangs within a minute names the suspect; a minute without one says little about it unless the rate with the real game is known to be reached.

`cmdbufs` submits empty primary command buffers every frame, each starting with the driver's write of its static registers; without `BB_HANG_STRESS_N` as many as keep about 20 frames a second.

**The kernel's `CP: AHB bus error` lines** (all through every session, at the print limit of 10 in 5 s): `CP_RL_ERROR_DETAILS_0:0x10008e07` is a write (bit 28) to `0x8e07`, `RB_CCU_CNTL` (a6xx.xml). The kernel only prints it. Turnip writes that register and the `RB_*` magic registers in `tu6_init_static_regs`, at the start of every primary command buffer with both command processors running and in BV's bin preamble; the kernel's A740 register tables have them on the BR pipe only. Likely BV's write is what fails; whether this has anything to do with the hang is not shown (mesa da3f9ea9b1, 35b085c and main all write it so).

**Test drivers** (not shipped): `tools/android/turnip-rb-patches/` wraps those writes in "BR only". Built with `tools/android/build_turnip_android.sh main`, `MESA_COMMIT=<base>`, `BB_TURNIP_EXTRA_PATCHES=tools/android/turnip-rb-patches/0001-tu-write-RB-registers-from-BR-only.patch` (for `da3f9ea9b1` also `BB_TURNIP_SKIP_PATCHES="0001 0008 0009"`, which do not apply there). Proof of the source: the lines are gone with the patched driver and there with the unpatched one.

**Breadcrumbs**: each draw's index buffer, ranges and vertex buffers; `GPU fault recovered?` with the command where a submission stopped (not with `BB_DRAW_SORT`).

## Positions of the outline hulls and of the screen program (BB_VS_HULL, on)

- `ac447fff`/`0d9fb064` (same code up to the export) and `7d7a4c2c` move a vertex either to `LocalToWorldViewProj * p` or, under an execution mask, to `ViewProj * (World * p + n * d)`, n of length one, `d = width * x * (1 - smoothstep(clamp((x - start) / 300))) [* a vertex factor]`, x the distance to the eye times the field of view factor. d is never above the largest `x * (1 - S)`, so the position is `LocalToWorldViewProj * (p + q)` with q bounded by the world matrix's inverse: the box grows. Proven by hand for exactly these instructions (their signature), only where the vertex factor is a normalized format and both branches' matrices agree. Such a draw takes its box for culling; its lists and runs stay as an unproven draw's; with `BB_HIDDEN_CULL` it follows its body into being drawn but is left out only by its own box. `BB_VS_HULL=0` turns it off.
- `6d18d3e3` is no wind: positions in pixels divided by the screen's size. The proof now follows the reciprocal of a constant.
- Checked against the game's own programs: `BB_PRESET_GSC=<GFDPS4PRESET.GSC> bash tests/run_vs_position.sh` runs their words on 400 random constant sets; the push reaches 96-97 % of the bound and never passes it.

## Who writes the meshes given up as GPU-written (BB_GPU_WRITE_LOG=1, off)

Every write binding the buffer cache marks is noted (range, frames, writer). With the mesh report (`BB_GEOM_STATS=1`) each 5 s: by writer (kind and shader) the given-up ranges written in one frame, in 2-10, in more. Reading them back once is not built: it waits for this answer (every frame would mean skinning, where it is wrong).

## Thor, 2026-12-29 night
- **Heat:** 20 minutes in the slow district view (off-screen): 25.9 to 25.5 fps, chip 78 to 86 C (level after 12 minutes), processor 85 to 93 C, battery 27 to 29 C, 680 MHz throughout.
- **`BB_HIDDEN_CULL=1`** (old depth), district: main pass 12.2 to 10.9 ms standing, 1.4 ms on the drawing thread; 26.0 to 26.6 fps standing, nothing walking. Off.
- **All levers together** (`BB_MESH_LOD=all BB_MESH_LOD_NOMINAL=1 BB_HIDDEN_CULL=1`, GSR 2 performance), district: about 32.7 ms of work for the chip, but it waits 5 ms for the processor: 26.6 fps against 27.2 without them. From here on the processor is the limit there.
- **Hang:** 2 of 40 loads, stops at a pass begin, a shadow draw, and a plain 468 index draw. Stress modes copy, new, depth, passes, bind: clean, one minute each.
- **Constant kernel line "CP: AHB bus error 0x10008e07":** Turnip's write of `RB_CCU_CNTL` at the start of each command buffer; gone with `turnip-rb-patches/0001` (main and da3f9ea). Not the hang: V41 took three times 4.3 million command buffers without a fault.
- **Drivers, first street:** V41 patched 38.8 fps; main 35b085c 23.0; plain da3f9ea (V41's base) 23.5. V41 patched has something the public source has not.

## Submissions within the frame (`BB_SUBMIT_EVERY`, on for titles other than Bloodborne; `vk_submit_pace.h`)
- **Measured** (district, GSR 2 performance, `BB_MESH_LOD=all` nominal; dispatches only, counting draws and dispatches):
  off 26.7/27.0 fps with the chip idle 4.06 ms a frame; 300: 29.1/28.6 fps, 0.94 ms, 7 submissions; 800: 28.3/28.8;
  `BB_FRAMES_AHEAD=2` alone 27.2, with 300 29.3/29.7 (it costs latency: stays a choice).
- **Now** (not yet on a device): asked before a dispatch and where a draw's targets differ from the last draw's, so no pass is
  torn. Work is weighed (`DrawCost`: a small draw 1, plus indices / 8192; a full-screen pass 32; a dispatch 1): submits at
  `BB_SUBMIT_EVERY` (1200), or at `BB_SUBMIT_HUNGRY` (150) when the chip has finished everything it was given.
  `BB_SUBMIT_WORK=0`: the measured form's count (300), at both places. `BB_SUBMIT_EVERY=0`: two submissions, as before.
- **What an earlier submission changes** (read from code):
  - Labels and fences: written by the processor as work is recorded (no honest labels here), so unchanged. With honest
    labels they wait for their tick, which only comes sooner.
  - The game's wait (submission lock) and the flip: unchanged, they go by decoding and by the presenter's own ticks.
  - Stream buffers, descriptor sets, deferred destruction: by tick; smaller submissions free them sooner. A submission
    mid-frame is what `Finish`, readbacks and labels already do.
  - Render passes: ended only where one ends anyway. A half-size smoke run is laid over first (its pass end hook); deferred
    clears and copies hoisted before a pass stay with their pass.
  - The hidden cull's depth picture: recorded in the submission its tick names; a second record in a later submission is not
    taken. Breadcrumbs are per submission already. The game's occlusion queries are not translated here.
  - **Risks:** every submission is one more primary command buffer (Turnip's static registers each time, the kernel's bus
    error line more often) and the open GPU hang has been seen with two a frame only: its rate may change either way. The
    pass boundary test is by target ids; a pass the renderer begins anew for the same targets is simply not split.

## The drawing thread in the district (from `tl_C1.txt`, the thread times and the earlier sample)
- A frame of 35.4 ms: `bb:DrawRec` 24.2 ms of CPU, the game's thread 19.2, `bb:VkRecorder` 16.1, `GpuComm` 13.6. The command
  thread waits 18.6 ms for the recording thread in two drains (submission end, frame end), and the game's next list waits
  for that (submission lock 25 ms): recording is the long pole.
- Sample (desert, an older build, ~600 draws; no district sample exists): of the recording thread, binding resources 18 %,
  vertex buffers 9 %, dynamic state 4 %, the rest spread; the 20 % of wakes are gone since.
- The district adds what the sample has not: the position proof for every draw (with `BB_MESH_LOD`), mesh lists, cluster and
  hidden culling. A proof takes 0.25 to 0.8 us on the Mac (28 to 43 instructions; three to four times that is supposed on
  the Thor). Its registers are now cleared to 96, not 256 (about a fifth less; same result for all 6922 programs).
- `touch <user>/perf.dump` now gives `X` lines for `mesh passes`, `position proof` and `hidden test`.
- **Could move, not built:** the proof and the mesh tests to the draw preparation workers (they already read the draw's
  constants ahead; the largest candidate if `X` confirms it); the end-of-submission drain to a task on the recording thread
  as with honest labels (`BB_PIPE_SIGNALS`' path), so the command thread and the game do not wait for it: a change to when
  the game may reuse its memory, not safe without checking what it writes after the lock.


## From MetaphorCPU (a measured mod of the PC version; github.com/SukaMii, MIT): ideas, no code

Its offsets and shader hashes are the PC program's. What was taken, and what our own measurements say.

### Shadow casters beside the light (`BB_SHADOW_CULL=1`, off; `verify`; not run on a device)
The mod's largest gain: the PC program draws every caster into all three cascades. **The PS4 program seems not to**:
`GeomStats shadow` on the Thor (87 samples of two sessions, walking and standing) found 0 of 238 to 540 static shadow
draws outside their cascade's sides, at most 40 of 633 (0.3 of 9 M indices). So little is expected; measure before
keeping it. (GeomStats cannot judge casters whose vertices the chip writes, 49 to 123 draws, and neither can this.)
- A draw of `25ce1b58` / `61cb15a3` into a depth target alone whose box is wholly beside the light's volume (left, right,
  bottom, top; never depth) returns from `DrawRecord` before anything is bound (`vk_shadow_cull.h`, `ShadowCaster`). The
  position is `B * (A * p)` from the constants at s8 and s4, the box the mesh cache's (write-watched). No box (skinned on
  the chip, not copied yet), a clearing draw, or a pass not yet open on that target: drawn.
- What it saves of a left-out draw: all of the recording thread's work for it (target state, bindings, vertex buffers,
  dynamic state, record), not the command thread's pipeline selection. Cluster culling and `BB_VIEW_CULL` act after all of
  that and save only the draw command itself (read from the code, not measured).
- Skinned casters by the bone palette (the mod's second part) are not built: here they are skinned by compute before the
  shadow draws, so their box would have to come from that program's inputs.
- `BB_SHADOW_CULL=verify`: everything is drawn, each would-be-left-out draw inside an occlusion query; every 5 s
  `ShadowCull verify: N draws checked ..., 0 of them covered a sample (must be 0)`.
- `BB_SHADOW_LOG=1`: every 5 s a line for each depth target: draws, left-out share, the map's side in world units, and
  what the light matrix did from frame to frame (turned, only moved, by how many texels), and whether a draw cleared.

### Far cascade every second frame: not built
The mod keeps the far map and patches the program's light matrix to the one it was drawn with. Here the lighting pass
reads that matrix from constants we have not identified, and how the PS4 program clears the maps is not known: a clear
left in place on a skipped frame would make the far shadows flicker. `BB_SHADOW_LOG=1` answers the second and shows
whether the matrix stands still between frames (seen in GeomStats: 0 texels standing, 0.5 to 0.7 texels walking, so a
map reused only under an unchanged matrix would save nothing while walking).

### Shadow distance
Not looked for yet. The log's "side" of the widest map is the number to search for in the program's data.

### The game's job system (PS4 program, read from its code; counts not measured yet)
MetaphorCPU's three CPU findings, looked for in `eboot.bin` 1.09 (addresses are of that file):
- Four queues (`0x104c830` builds one, workers `0x104d1d0`, threads `job_..._n`), each with a "Count" and an "Empty"
  kernel semaphore, a mutex and an event flag. A push waits on Empty and signals Count by one. **The PC's wake-all
  semaphore that blocks the poster is not here**: one signal wakes one worker.
- **Blocked jobs that go round: present.** The flush pushes a barrier job (`0x104d2b0`); run while others are still
  queued or running (Empty's count is not full), it pushes itself back. A worker takes it again at once, so the queue's
  workers go round it through both semaphores until the rest is done.
- **Spin lock of 1500 rounds: not found.** The hand-written locks found (loops with an exchange, 40 bytes or less) are
  three free-list locks (`0x131d500`, `40`, `80`), without `pause`, held for a few instructions. Not a proof of absence.
- Our runtime (`runtime_sema.c`): one process-wide mutex for all semaphores, a condition variable made for every blocking
  wait, a signal wakes with that mutex held. Each barrier round is then a futex wake, a sleep and contention.
- In the district the five `job_update` threads take 9 to 11 ms of CPU a frame each (perf.log `T` lines of 2026-12-29;
  0.6 ms on the title screen). How much of that is the barrier is not known.
- `BB_SEMA_STATS=1`: every 5 s, per busy semaphore: signals, wakes, waits, blocked waits and waits by job workers, a
  second. A barrier round shows as a job worker's wait on a `gfdJobEmptySema` (so do pushes from inside jobs).

**`BB_FAST_SEMA=1`** (off; `runtime_sema_fast.c`): a lock of one word for each semaphore, a word on the waiter's stack to
sleep on, only the granted waiters woken, every wake after the lock is free. A semaphore's memory is reused but never
freed; an id is slot + 65536 x times used (the first are 1, 2, 3 as before); at most 65,535 at once. The answers are the
old code's (`tests/test_sema.c`, `tests/test_sema_stress.c`: 200,000 random calls, order of release, cancel, delete,
timeouts, limits, 12 threads, delete and make anew; thread sanitizer clean) but for one: a priority semaphore serves by
priority here, in order of arrival among equals; the old code always served in order of arrival. On the Mac, not the
device: there and back between two threads 2.9 us (old 4.5), 8 threads on 8 semaphores 370 ns a signal and poll (old
470), nobody waiting 10 ns (9).

**`BB_JOB_BARRIER_SLEEP=1`** (off): in place of the 50 us delay. Before a job worker takes a slot of its own queue's
Empty, when nothing of that queue waits to be taken up and other jobs of it still run, it sleeps until a semaphore of a
queue is signalled, 1 ms at most.
- What the code shows: the barrier's condition is the program's count of Empty, which only a signal of that Empty raises;
  in the job system only the workers' loop signals it, after a job; the queues' globals are used nowhere else.
- What it does not show: that no job, given its queue, signals it, and that no job pushes into its own queue and needs
  to go on at once. Neither can make a result wrong, as a later wait is all this does, and the 1 ms end; the second
  could cost up to 1 ms a push. `BB_SEMA_STATS` says how often it slept.
- `tests/test_job_barrier.c` (a model of the queue, Mac): 1,000 to 3,300 barrier rounds a flush to 2 or 3 with 3 and 5
  workers, the same time a flush; one worker: no rounds, no stall.

The run: `LAUNCH="zsh .../lodrun.sh" tools/mt/perf_runs.sh <outdir>` (N1 counts and sample, N2 the two switches above,
N3 the SMAA switch; it removes a left `perf.dump`, refuses fps that are not the district's and keeps the libraries).

### SMAA while an upscaler runs
It does run: in the district with GSR 2 (perf.log of the M runs) edges 0.46 ms, weights 1.07 ms, blend 1.17 ms of chip
time at 1920x1080, about 2.7 of 36 ms. `BB_SMAA_SKIP=1` (off; not seen on a screen): when the frame was upscaled from a smaller one (never at the native
size), the
edges draw is left out and the weights target is zeroed instead of drawn, so the blend pass copies the picture. Expected
gain 1.5 ms of chip time; the blend pass stays. The picture is not identical: SMAA also smooths what the upscaler left,
"outlines a little rough" at performance, so look there.

### Glare
Which passes it is has not been identified (the mod's hashes are the PC's, and no frame dump of the capital at night
with named passes is at hand). Nothing done.

### The drawing thread in the district: no breakdown yet
The M2 sample and the `X` lines of the M logs are not the district: M2 had a GPU fault and was at 60 fps when sampled,
and the `X` lines were written 8 s after start (`user/perf.dump` was left from the run before). Known from the `T` lines:
`bb:DrawRec` 23 to 27 ms of CPU a frame, the game's main thread 19, `bb:VkRecorder` 15 to 19, `GpuComm` 13 to 17, job
workers together about 48; mesh lists and clusters add 1 to 2 ms to `bb:DrawRec`, `BB_HIDDEN_CULL` 1.6.

## The full-screen passes, and the "Effects" setting (2026-12-30)

Times: a session on the Thor (0.9.7, GSR 2, 960x540 to 1920x1080, 47 fps, chip busy 20.2 ms a frame).
Names: read from each program's SPIR-V; what a pass is used for, where marked "?", is supposed.

| pixel program | ms | what it does |
|---|---|---|
| 45f5aeb7 | 0.43 | SMAA edges |
| 53e99bf6 | 0.93 | SMAA blend weights |
| acd4a402 | 1.13 | SMAA blend; with zero weights a plain copy |
| d4705726 | 0.47 | `pow(colour, c)`: the game's brightness, on the finished picture |
| 3a77ceec | 0.61 | tone mapping |
| c828354e | 0.56 | `a.rgb + a.a * scene + b.a * b.rgb`: lays two effect pictures over the scene (bloom, haze or depth of field?) |
| 7e9f9906 | 0.27 | four-tap halving to 480x270 (bloom chain?) |
| 47c835fb | 0.35 | 960x540, depth and G-buffer flags, three taps of another picture (ambient shade or light shafts?) |
| 23d097ed | 0.34 | reads the G-buffer by sample (lighting?) |
| cec778c2 | 0.21 | compares neighbours where the G-buffer flags say so (the figures' ink lines?) |
| 278297ff | 0.22 | hue change where a G-buffer flag is set (the figures' colour) |

No motion blur or depth of field pass is told apart with certainty.

`effects` (live; `BB_EFFECTS`): **reduced** leaves out SMAA edges and weights while the upscaler makes
the picture from a smaller one; **low** always. The edges draw is not made, the weights are cleared to
zero, the blend pass runs and copies. Expected (not measured): about 1.8 ms of 20 (edges 0.43 +
weights 0.93 + about half of the blend). Lost: the last smoothing of hard edges, most where the mask
step makes a figure's outline one-sided; with the upscaler off (low), all anti-aliasing.

Not left out, and why: c828354e's two inputs are not known (leaving the wrong one out spoils the
picture); the shadow map cannot be redrawn every other frame without shadows moving with the camera;
d4705726 is the player's brightness.

## The town at night (2026-12-30): 26.4 fps, GSR 2 at 960x540

Measured (perf.log, last 60 s, standing): 37.1 ms of GPU a frame; main pass 11.7 (496 draws, 4.8 M indices), shadow
map 3.0 (3.7 M), second scene pass 2.1, write back 1.8, GSR 2 1.7, proxy resolves and fills 2.2, depth pre-passes 1.3,
the rest post passes at 1920x1080 and dispatches. 5 ms too much. TU_DEBUG stays (the hang guard: `nolrz` costs
overdraw, not measured here).

**The distant models' tolerance is already in points of the raster drawn** (read from code): the draw's half width is
the viewport's times the pass's `target_scale`, 0.5 for a scene reduced to 960x540. One point there is two of the
screen's. So there is no free doubling to be had.

Levers, each a line in `graphics.state` (all as before until written; read within a second):

| key | what | expected | from where the number comes | where it could show |
|---|---|---|---|---|
| `scene_percent=42` (806x452), `38` | the scene between "performance" and "ultra" | 1 to 3 ms | supposed: passes at scene size are about 17 ms; on the district, quarter pixels took only a quarter off the main pass | softer picture, thin lines |
| `hidden_cull=1` | hidden draws left out | about 1 ms; 1.4 ms more on the drawing thread | measured on the district (12.2 to 10.9 ms standing), nothing walking | a thing appearing a frame late |
| `shadow_texels=1.5` | simpler shadow lists (0.5 now) | 0.3 to 0.5 ms | supposed: 1.7 of 5.4 M indices saved now, 0.8 ms a million in the shadow pass | shadow edges move up to 1.5 texels |
| `distant_points=2` | camera tolerance (1 now; the worst error stays 4) | 0.1 to 0.4 ms | 0.25 ms a million indices measured | outlines of far things |
| `depth_reads` (1 now; 0 = as before) | a reduced depth that is only read is no longer counted as written: no resolve for the next reader | 0 to 0.6 ms | the frame has 4 depth resolves of 0.2 ms; how many follow read-only passes is not known | nowhere (same picture) |
| `shadow_cull=1` | casters beside the light | under 0.2 ms | few were beside it when counted | nowhere (`verify` at start checks) |

Together perhaps 3 to 5 ms, the larger part of it from the scene's size: not certain to reach 30 fps. Nothing here was
run on the device. Not built: people in crowds (skinned by compute, their vertices are GPU-written, so they are in no
list: supposed from the code), shadow casters smaller than a texel (no count of them), merging dispatches (what
fac2ec98 and e3565920 do is not known), shadow maps kept over frames (the light's matrix follows the camera).

By hand, one at a time, e.g.:
`grep -vE '^(scene_percent|end)=' graphics.state > t; echo scene_percent=42 >> t; echo end=1 >> t; mv t graphics.state`.
To put a key back, write it with an empty value (`scene_percent=`): a removed line changes nothing.

## Copies of scene targets under a whole draw (2026-12-30)

- **Why `BB_PASS_DISCARD` proved almost nothing here:** this game leaves face culling on for its full-screen
  strips, and the proof asked for culling off. Now the corners' winding is checked instead
  (`BbPassLoad::FacingKept`; the driver's rule is tested in `tests/run_scene_mac.sh`). `BB_PASS_WINDING=0` or
  `pass_winding=0`: as before. **Inferred:** the pipeline keys show strips with no blend and all channels
  written; the cull state is not in them. `BB_PASS_LOG=1` names every draw still loaded and why.
- **A scene target the draw writes whole** is no longer copied first, neither between the render size and the
  game's picture nor as a fill (`Rasterizer::ReplacedTargets`; `BB_SCENE_OVERWRITE=0` or `scene_overwrite=0`).
- In the city (1080p output, GSR 2, 720p scene) the candidates are the fill before 521fbd52 and before
  4329a736 (about 0.2 ms each) and the write back of the composite's target before c828354e draws it at 1080p
  (0.34 ms). Expected about 0.7 ms, **not measured**. The load itself costs nothing with `TU_DEBUG=sysmem`.
- Left: depth and colour resolves for shaders that read texel by texel (1.2 ms; they would have to read the
  reduced picture with scaled coordinates, a change of the recompiler); the G-buffer's fills (geometry covers
  only part).

## The city (2026-12-30): 22.4 fps at 1280x720

Counted from the perf.log of a standing view (0.9.21, GSR 2, about 44 ms of GPU a frame). Main pass 16 to 17 ms
(674 draws, 550 pipeline changes, 6.46 M indices), shadow map 3.1, GSR 2 2.0, second scene pass 1.6 with its pre-pass
0.7, proxy resolves and fills about 2.8, write back 1.0.
- **Outside the view but drawn:** 0.45 M indices of the 1.08 M outside in the main pass, from gaps of up to 1024
  triangles drawn along. That is the tuned setting (a range costs what about 900 triangles do): not worth changing.
  Small draws outside the view (under 3000 indices) still go; `BB_VIEW_CULL` would leave out their draw commands only
  where it saves least. Not built.
- **Meshes without lists:** the log counts 1324 meshes, 715 given up, but not how many indices the camera draws of them
  or why. The measurement below says.
- **Shadow map every second frame:** not correct with a moving camera (see "Far cascade"). Not built.
- **Depth pre-pass:** the main pass has none; the one of 1.16 M indices belongs to the second scene pass. Left alone.
- **Proxy traffic** (4 fills and 3 resolves of R16F, 3 resolves of depth a frame): who asks is not in the log. The
  frame dump below names it; a copy that is not needed costs 0.2 ms each.

**One run that answers it (about a minute, no restart, standing in the city).** Keys are lines of `graphics.state`:
1. `diagnose=1`, then wait 30 s (mesh report every 5 s, one frame's passes and proxy copies about 100 frames later).
2. `touch <user>/perf.dump` (the frame's passes in order, `D` lines of perf.log).
3. `probe=tiny`, 10 s; `probe=scissor`, 10 s; `probe=off` (the picture is wrong meanwhile).
4. `diagnose=0`. Take `perf.log` and the game's log.

Read: `MeshLod camera outcomes` (the last one) and `MeshLod given up` / `GPU writes by`; main pass ms: state is `tiny`,
vertex work is `scissor` less `tiny`, pixels the full time less `scissor`.

### The city on the Thor (0.9.22, 2026-12-30, standing, night, 5 s windows)
| setting | fps |
|---|---|
| GSR 2 Quality, 1080p, as in 0.9.21 (before / after the others) | 23.16 / 23.15 |
| with `scene_overwrite`, `pass_winding` (on by default) | 23.68 |
| and `upscaled_smaa=0` (default from 0.9.23) | 24.21 |
| 720p, upscaler off, TAA | 26.38 |

No difference seen in the pictures. Main pass at 1280x720: 16.4 ms, with one pixel 12.5, with 3 indices a draw 3.4: state 3.4, vertex work 9.1,
pixels 4.0. Vertex work is the lever.

## Vertex work in the city (measured on the Thor, 2026-12-30)
Main pass 16.4 ms: state 3.4, vertex work about 9.1, pixels about 4.0. Of the indices of all camera passes: with a
simpler list 38 %, given up 17 %, nothing won 17 %, kept whole 13 %, too coarse 10 %.
- **Given up, "written by the GPU"** (644 meshes, 8.6 M indices): the test is by 4 KiB page. `mesh_exact=1`
  (`BB_MESH_EXACT`, off) asks about the bytes the GPU was given to write (`bb_gpu_bytes.h`, 256 bytes around them),
  also before every use. How many of them only share a page is not known: the report counts it. Expected at most
  about 0.5 ms in the main pass and 0.7 ms in the shadow map (their lists and cluster culling), if all did; meshes the
  GPU really wrote stay whole.
- **"Ready" with no level:** those lines were the cluster boxes' entries of meshes whose lists have levels, not meshes
  without lists. The report now names the kind.

**Run on the Thor:** standing in the city, `diagnose=1`, 30 s, `mesh_exact=1`, 40 s, `diagnose=0`. Compare main pass and
shadow ms before and after; in the game's log `MeshLod exact GPU writes`, `given up` and the outcomes. Then walk around
with `mesh_exact=1`: a wrong list would show as a torn or misshapen object.

### Vertex fetch: not the explanation (offline, 2026-12-30)
The capital square's 478 meshes (PS4 files, weighted by copies, 40 bytes a vertex in one stream), a FIFO of 16 for
reuse and an LRU cache of 64-byte lines in front of memory (32 to 4096 lines give the same picture):

| list | M indices | vertex runs a triangle | MB fetched (128 lines) | bytes a run | MB with the vertices copied in order of use |
|---|---|---|---|---|---|
| the game's | 28.99 | 1.07 | 434 | 42 | 410 |
| simpler 1.5 cm | 10.76 | 1.66 | 286 | 48 | 237 |
| simpler 5 cm | 8.84 | 1.84 | 256 | 47 | 216 |
| simpler 45 cm | 8.21 | 1.90 | 244 | 47 | 208 |

A simpler list fetches about 20 % more a vertex run than it must, the game's 6 %. Copies of the vertices for the lists
would take at most 17 % off the fetch of the listed draws only (under 0.4 ms in the city, probably far under): **not
built.**

What explains the district's numbers: an index taken away is worth less than the average one. The 63 % of indices gone
at 1.5 cm take 42 % of the vertex program runs and 34 % of the bytes with them (0.67 and 0.54 of an average index).
The district: vertex work 5.8 ms for 15.0 M indices, 0.39 ms a million; 6.65 M taken away at those shares is 1.4 to
1.7 ms, measured 1.67. **What is not explained** is the city's average: 9.1 ms for 6.5 M, 1.4 ms a million, 3.6 times
the district's. Indices do not say that (different programs, the chip's clock, or time of other work counted in this
pass are not told apart).

**Run on the Thor (about a minute, standing in the city):** `diagnose=1`, 20 s; `mesh_exact=1`, 20 s;
`probe=scissor`, 8 s; `probe=compact`, 8 s; `probe=discard`, 8 s; `probe=tiny`, 8 s; `probe=off`, `diagnose=0`.
Main pass ms: `scissor` less `compact` is what fetching the vertices from memory costs; `compact` less `tiny` the
vertex programs and the triangles of so many indices; `scissor` less `discard` what the triangles cost after the vertex
stage.

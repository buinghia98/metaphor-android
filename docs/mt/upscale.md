# TAAU, FSR 3.1, GSR 2 for other titles (Metaphor)

## Parts (gpu/shadps4/video_core/renderer_vulkan/upscale)
- `title_scene.h`: what a title tells: each draw, its constants, where the scene ends, what is jittered, camera, depth mapping.
- `metaphor_scene.h`: Metaphor. Scene = 1920x1080 depth drawn with 3+ color targets; camera from the 208-byte view-projection block or
  the 288-byte pixel system block (checked, either matrix layout); end = the program's tone mapping pixel shader (3a77ceec, 848f33bd).
- `scene_math.h`: camera search, reprojection for any pair of matrices, near/far/reversed from projection + viewport, jitter.
- `vk_upscale_core.*`: camera motion, TAAU (`taau.comp`), FSR 3.1, GSR 2, sharpening and debug views (`scene_output.comp`).
- `vk_title_upscaler.*`: rasterizer hooks, reduced scene targets, jitter, mip bias, reactive mask, write back into the scene color.
Bloodborne keeps its own path (vk_temporal_upscaler), now off for other titles; its behaviour is not changed.

## In the frame
The upscale runs just before tone mapping, on the HDR scene color, and is written back at 1920x1080. Tone mapping, the game's SMAA,
color correction and HUD then run at native size: from the write back to the next G-buffer no target is reduced
(`Scene::SceneSpan`; a "Scene: a target after the scene end is reduced" line would say otherwise). Nothing changes until scene, camera and end were all found for 8 frames; it stops
after 2 frames without them (the game's targets resolve to native size by themselves).
The game's motion blur has a velocity input, but no scene shader of the preset file takes the previous position it would need:
motion is from the camera only. Moving characters rely on history clipping.

## Settings (metaphor.ini or environment; live from the menu)
- `upscaler` / BB_UPSCALER: `none` (default for Metaphor until measured), `taau`, `fsr3`, `gsr2`.
- `preset` / BB_UPSCALE_PRESET: 0 native, 1 quality (x1.5), 2 balanced (x1.7), 3 performance (x2), 4 ultra performance (x3; 640x360 for 1080p).
- `sharpness` 0..2 / BB_FSR_SHARPNESS, `jitter`, `reactive` (off).

## Tested
- `tests/run_taau_mac.sh` (Mac, MoltenVK offscreen): scene math and detector; TAAU on a moving synthetic scene against a 36x
  supersampled frame, 320x180 output: half resolution still 29.0 dB (one frame bilinear 21.3), panning 24.9 (21.3), quality panning
  25.8 (22.9), native still 33.2 (24.4). With motion removed the pan cases fail, so the motion is checked. GSR 2's shaders fed by the
  same motion pass and depth: panning 24.8 dB (21.3), both depth directions.
- Android arm64 (NDK 29, no LTO, online module off): libbbgpu.so compiles and links. Never run on a device: FSR 3.1, the Vulkan
  glue (barriers, proxies, write back) and every guess about the game are untested.

## On the device, in this order
1. BB_SCENE_LOG=1 BB_UPSCALER=none (detection runs, the frame is not changed): expect "Scene: Metaphor recognised", and in the line
   every 120 frames: depth id stable, camera yes (else the printed constant blocks show the real layout), end 1,
   near/far and fov sensible, y sign. No line at all: nothing is drawn into a display buffer (the frame boundary), tell the agent.
2. BB_UPSCALER=taau BB_UPSCALE_PRESET=0, BB_SCENE_VIEW=1 (motion: still camera black, turning camera colored evenly), then 2 and 3.
3. A still view must not shake (else the jitter sign) and turning must not smear (else camera or y sign).
4. Presets 1-3: watch for passes that stay or become the wrong size (BB_SCENE_DEBUG=<file> prints why).
5. BB_SCENE_PROFILE=1 (GPU ms per pass) and BB_GPU_PROFILE=1 for each mode; then choose the Thor's default.

## Open
- Object motion (the shaders compute the previous position; a recompiler hook could write it).
- The game's SMAA still runs after the upscale; whether skipping its weights pass is safe has to be seen on the device.
- Effects drawn over the scene use unjittered matrices to read depth (sub-pixel).

## The write back (agent `gpu2`)
- `scene_write.comp` sharpens and keeps the game's alpha in one pass; with a reduced scene the alpha comes from the proxy, which is not resolved first.
- The write back is a storage write: it must make the reduced proxy stale (`SceneTargets::NativeAccess`), else tone mapping samples the half-size scene (2x2 blocks, no anti-aliasing, with every upscaler).
- `BB_SCENE_LOG=1` prints once a second: sizes, jitter and the draws it moved, history resets, and whether the result is read from the full-size image.

## Measured on the Thor (2026-12-29, first field, standing at the first autosave, tile-free rendering, chip time a frame)
| Mode | ms | Picture at full size |
|---|---|---|
| off, 1920x1080 | 28.0 | as the game draws it |
| GSR 2 quality | 28.6 | smooth edges, sharp interface |
| GSR 2 performance | 26.0 | outlines a little rough |
| TAAU performance | 26.5 | outlines a little rough |
| FSR 3.1 performance | 28.9 | outlines a little rough |

Little is gained because geometry does not get smaller: shadows (9 million indices a frame) and the G-buffer's vertices. Default: off; a locked 30 holds
at native size while running about. Look at pictures at full size: two faults (everything after the upscale drawn small; tone mapping reading
the old small picture) could not be seen in reduced ones.

## The white blocky outlines at figures (branch `edge`)
**Read from the code, not proven by a run on the device.** The tone mapping programs (`3a77ceec`, `848f33bd`) load, texel
by texel, a second full-size RGBA8 picture: bit 8 of alpha*255 picks another tone path, blue is an index or strength.
Drawn reduced, the load saw the nearest 2x2 resolve of the jittered reduced picture, which at a figure's edge does not
agree with the upscaled colour: ground got the figure's path and turned white.
- The mask step (at the scene end, TAAU, FSR 3.1 and GSR 2; in `scene_write.comp`, with `scene_sides.comp` before it
  marking the reduced texels whose 3x3 neighbourhood differs): each output pixel takes all
  four channels of the reduced texel (3x3 around the sampled position, jitter taken back) whose colour is closest to the
  upscaled colour, distance weighing a little; where the nine agree, no colour is read. The picture is found among the
  pass's images that are loaded at the guest's size (`needs_native`). The full-size picture is written; the reduced one
  then counts as out of date. `BB_SCENE_MASK=0` leaves it; `BB_SCENE_LOG=1` counts "mask pictures".
- Mac (`tests/run_taau_mac.sh`, a figure before bright ground, ideal upscaled colour, not the upscaler's own): pixels
  within 2 of the edge with the wrong mask 13.2 % to 2.5 % (960x540) and 13.9 % to 2.5 % (1280x720); ground marked as
  figure 5.6 % and 5.0 % to 0.
- Not at the native size (preset 0): the mask there is the jittered full-size picture, up to half a pixel off.
- Chip time: as a pass of its own at the output size it took 1.48 ms on the Thor (GSR 2, 960x540 to 1920x1080; the
  estimate of 0.4 to 0.6 was wrong). Since then the classification is made once per reduced texel and the choosing is
  done inside the write back, which has the upscaled colour already: one pass fewer over 2 million pixels, 2 small loads
  a pixel instead of 10 where nothing differs. Expected 0.3 to 0.6 ms in all, not measured.

**Sharpening** clamped each channel to its own neighbours; at edges of different hues the channels together could be
brighter than 1 in the squashed space, and `expand()` then made a white point (563 times the brightest neighbour in the
test). Now the brightness alone is sharpened and applied as one gain (1.000 times). `scene_write.comp`, `scene_output.comp`.

### The colour is made one-sided too (branch `ghost`)
The mask alone left points at edges on the device. **Read from the program, not proven by a run:** the two tone paths
give different brightness for one colour (the flagged path skips the exposure sample), and an upscaled edge pixel is a
mix of both sides, so either path turns it into a white or a black point. the mask step now takes the other side's
share out of the colour where the mask's sides differ around a pixel (the sides' colours from the reduced picture, the
share along the line between them); the history is not touched. Edges are then as hard as the game's at its native size;
the game's SMAA runs after. `BB_SCENE_UNMIX=0`: the colour as upscaled.
Mac, two made-up paths (the unflagged one with an exposure of 0.15): white or black points at the edge 3.6 % with the
mask alone, 0 % with the colour made one-sided; mean error against the supersampled truth 0.019 to 0.012.

## Trails behind what moves by itself (branch `ghost`)
The upscaler's motion is the camera's alone, so where a moving figure has just been the history still holds it. TAAU's
own test for a revealed surface asks for half a pixel of camera motion, so with a still camera it never fired.
`scene_moved.comp` (`UpscaleCore`, after the motion pass) marks render texels where all four of last frame's samples
around the point were nearer than what is there now: reactive 1 for FSR 3.1 and TAAU, "depth clip" 1 for GSR 2's
convert pass. Only depth is read, so a still picture is never marked. `BB_SCENE_MOVED=0`: off; `BB_SCENE_LOG=1` says
"moved guard 1".

Mac (`tests/run_taau_mac.sh`: a post moving 1 render pixel a frame before a still wall, 160x90 to 320x180), RMS error
where it was in the last four frames and is not now: TAAU 0.118 to 0.097 (with no history at all: 0.080), GSR 2 0.102
to 0.097; with the camera panning too, unchanged (TAAU 0.153, GSR 2 0.050). A still scene: the same numbers with and
without. **What this does not fix:** the figure's own surface is still looked up in the wrong place (inside error
unchanged); that needs real motion for moving things. FSR 3.1 itself does not run in the Mac test.
Tried and dropped: a colour test beside the depth test. Marking strongly enough to reach the floor made the still test
scene shimmer (flicker measure 52 dB to 34 dB); the forms that did not shimmer caught nothing more.
Cost, estimated: one render-size pass with 6 loads a texel, about 0.1 to 0.2 ms at 960x540.

### The figures' own motion (`BB_SCENE_OBJECT_MOTION=1`, off; branch `ghost`)
The recompiler already writes per-pixel motion from the G-buffer's own programs (Bloodborne's object motion). For a
title it was never chosen: it asks for 5 color targets (this G-buffer has 4) and a bone palette (the figures are
skinned by compute), and its history did not advance. With the switch: every G-buffer program gets the motion target;
a draw keeps a history when the chip wrote its vertices or its matrix at `s4` changed; `scene_motion.comp` takes a
pixel's vector over the camera's where its depth agrees. `BB_SCENE_LOG=1`: "object motion 1 (N of M draws move)";
with `BB_FRAME_STATS=1` the `Object motion:` line says how many draws found last frame's history ("unmatched" is the
number to watch).

Mac, with **ideal** vectors, so the most it can give: inside the moving post TAAU 0.20 to 0.07 (camera still) and 0.18
to 0.05 (panning), GSR 2 0.21 to 0.08 and 0.19 to 0.08, whole picture +1.7 to +2.4 dB. The trail strip with a still
camera gets a little worse (TAAU 0.097 to 0.128): the upscaler takes the nearer neighbor's vector there.
**Not proven at all:** that the game's draws are found and matched (compute skinning may alternate its vertex buffers,
then nothing matches and nothing changes), that the pipelines with the extra target draw correctly, and the cost: a
16-byte-a-pixel target at render size for the whole G-buffer (estimate 0.5 to 1 ms at 960x540) plus four atomics for
each vertex of the draws that move. First use also builds every G-buffer pipeline anew.

## A figure's surfaces going dark from frame to frame (2026-12-30)

Scene: a new job is learnt. Right at the native preset and with the upscaler off; a regular dot
pattern over the figure at 1.5x; the figure mostly black at 2x, blinking with the sub-pixel shift
and steady without it; TAAU the same.

**Cause, from a capture and a scene-debug frame:** the scene's depth-only pre-pass (vs 386f951b, 7
draws) was drawn at the native size, and the color passes of the same 7 draws, reduced, tested their
depth against it taken down to their size. The pre-pass was native because the scene "had ended" (the
upscale of the last frame) until a draw with 3 or more color targets, and this scene has none before
its pre-pass (in the field one comes first: the same program runs there at 960x540). It was also
shifted by the same jitter in native pixels, not render pixels: hence the blinking.

**Now** a draw that writes the scene's depth (last frame's) with geometry and no color target opens
the scene too (`SceneSpan::Prepass`), never after a frame's upscale. The passes between it and the
first color draw are then reduced as well; those that read the depth find it in the reduced copy.
`scene_prepass=0` in graphics.state or `BB_SCENE_PREPASS=0`: the old way. The log says "depth written
at the native size before the scene opened" should another order do the same.
`tests/test_scene_prepass.cpp`: the pass order through the recognition and the span, and the depth
test's arithmetic (native pre-pass: 75 % of a sloped face at 1.5x, all or nothing by its slope at 2x).
Not yet seen on the device.

**Seen on the device (0.9.12, GSR 2 at 960x540, object motion on):** points that jump from one frame to the next by more than 40 of
255: 0.20 % with the fix, 4.02 % with `scene_prepass=0`, 0.17 % with the fix again; the figure is whole and steady with it, black and
blinking without. The owner sees no fault with it. Not looked at yet: 1280x720, TAAU, the ambient shading of the field, a menu with a 3D figure.

Tried and not the cause: the mask step and its unmix; a draw that reads its own color target going to
the native size (a change for it was taken out again: nothing showed that any draw does); FragCoord
and stipple (none of the 7,350 pixel programs reads FragCoord).

## Soft faces and trails (2026-12-30)

- **Fixed: textures were sampled for the small picture.** The upscaler's mip bias (log2 of the scale)
  was applied to passes with 5 or more color targets, Bloodborne's G-buffer; Metaphor's has 4, so it
  was never set. Now 2 or more (G-buffer and the figures' second pass). Seen in code, not on a screen.
- **Trails:** the history is carried by the camera's vectors, which are wrong for a figure that moves.
  The figures' own vectors exist (`BB_SCENE_OBJECT_MOTION`, above): metaphor.ini `object_motion=1` and
  a restart makes them; `object_motion=0` / `1` in graphics.state then compares live.
- **Sharpening** is off by default; it is on the Graphics page, live.
- **The small picture itself:** at 960x540 a face a few dozen pixels high has a quarter of the pixels.
  A still face is filled in over some frames; a moving one cannot be. That part stays.

### Keys written into graphics.state by hand

Before `end=1`; a removed line puts the default back: `jitter`, `scene_mask`, `scene_unmix`,
`scene_prepass`, `scene_mip_bias`, `object_motion` (each 0 or 1). The app drops them when a setting
is changed. `BB_SCENE_DEBUG=<file>` (at start) prints one
frame's reduced and native passes, resolves and fills.

## Lit windows and lamps dancing at their edges (2026-12-30)

On the Thor (0.9.12, town at night, standing still, GSR 2 2x): the edges of lit windows and lamps
changed every frame in blocks of about 2x2 points; steady with the upscaler off.
**Reproduced on the Mac** (`tests/test_taau_mac.cpp`, "night lights": windows of luminance 4.7 behind
thin branches and lamps of 24 before a wall of 0.05, the two of different tone paths, still camera,
jitter): GSR 2 and TAAU alone are steady (change 0.28 and 0.15 of 255 a frame at 2x); with the mask
step as it was 2.60 and 2.51 (4.9 % of points jumping). Its unmix put this frame's side colour, and
its mask choice this frame's texel, in place of what the upscaler had gathered. A firefly weighting
would not have helped: both upscalers already gather in a squashed space.
**Now** (`scene_write.comp`): where the brightest of the nine reduced texels is over `scene_lights`
(linear luminance, 3), the colour stays as upscaled and the mask is always the exposure path's texel
where one of the nine has it (a mix with a light is bright on either path). Mac, both upscalers, all
three sizes, either side flagged: as steady as the upscaler alone, lit points as bright, figure edges
as before. No history, so no trails. Cost: a few comparisons for each edge pixel.
**Not known:** how bright the game's lamps are in its scene color, and that they are of another tone
path than what is around them. `scene_lights=1.5` (or 6, or 0 for the old way) in graphics.state,
`BB_SCENE_LIGHTS` at start.

### What is left after it (same day)

On the Thor, a box of windows, trees and lamps: points over 12 of 255 a frame 6.2 and 5.2 % as
shipped, 4.3 % with `scene_unmix=0`, 4.7 % with the mask off too; two recordings of one setting
differ by 1 point. The jumping points are inside the windows, at bars and frames, also without
leaves in front. (The upscaler-off recording of that run, 1.2 %, had a dialog box over the lower
windows: too low.)
Mac, leaves swaying before the windows, no motion vectors of their own (GSR 2, 2x): the game's own
motion 0.75 % of points; upscaler alone 0.85 %, with leaves half that size 1.38 %; the moved guard
and vectors for the leaves do not help. Where a window and the leaves are of different tone paths
the mask step still gives 6.6 % (it chooses by this frame's texels; a history of the choice would be
needed) -- whether the game's are, is not known. A bloom made from the reduced frame before the
scene's end pulses broadly (mean change up, no more points jumping).
**Lever:** GSR 2 keeps only a quarter of the history that leaves its colour box where nothing moves
(`gsr2_lerp`, live, or `BB_GSR2_MIN_LERP`): 1.0 gives 0.69 % against 1.38 % on the fine leaves and a
better PSNR, but something that moves without vectors is smeared longer (error inside it 0.21 to
0.24). Default unchanged until seen on the device.

## Output resolution (titles other than Bloodborne; `gpu/shim/bbport_output.h`)
The game's own targets are 1920x1080 whatever is chosen. No switch in the game for another size was looked for in its
code; the port already draws targets smaller as proxies (`vk_scene_resolution.h`: viewports, scissors and FragCoord
follow, filtered samples read the proxy, everything else gets the full image written back), so that is what is used.

| output | upscaler off | upscaler on |
|---|---|---|
| below 1080p | every pass of the frame at the output's size (16:9 inside it): scene, depth, post effects, interface, display buffer; the presenter shows the display buffer's proxy | scene at the preset's share of the output (720p + Performance: 640x360), upscaled into the full-size scene colour; after that everything at the output's size |
| 1080p and above | as before, no cost | as before |

- Not reduced: shadow maps (their own size), 480x270 and smaller targets, multisampled ones, and whatever a pass binds
  that cannot be a proxy; compute programs work on the full images (each read of a reduced target writes it back first).
- Live: the size is taken between two frames; the proxies are made anew (a short hitch).
- Soft smoke at half size (`BB_SOFT_HALF`) is off while the whole frame is reduced (it needs a full-size pass).
- With an upscaler the frame has two proxy sizes: the scene's until its end, the output's after it
  (`SceneTargets::SetPhase`). An image may have one of each; its newest content is in one of them or in the full image,
  and a read of the other size goes through the full image. The upscaler itself and its write back stay at 1920x1080
  (the mask picture the tone mapping loads texel by texel is that size): its cost does not fall with the output.
  Tested on the Mac's GPU: `tests/run_scene_mac.sh`, "two sizes in a frame".
- Not seen on a device. To check: `BB_SCENE_DEBUG=<file>` names one frame's passes, their size, and every write-back.

## Anti-aliasing without an upscaler (the Graphics page's row; `smaa` in graphics.state, `BB_AA=0`)
The game's own SMAA 1x (edges 45f5aeb7, weights 53e99bf6, blend acd4a402) at whatever size the frame is drawn. Read
from the six programs: no size of their own, no texel fetch, no FragCoord; the size comes from their constant buffers.
When the frame is drawn below 1080p those draws get a copy of the constants with 1/1920, 1/1080, 1920 and 1080
replaced by the drawn size's (`bbport_smaa_size.h`; the log says how many, "SMAA at the drawn size: ... written over":
0 would mean the game keeps them in another form). Search steps: 16 (its own). Not compared
with a reference SMAA picture; not seen on a device. A frame capture shows the game's screen constants as 1920, 1080,
1/1920, 1/1080; the SMAA draws' own buffers are not in it. A buffer with nothing to write over is printed
("SMAA constants: ..."; four zeros in 53e99bf6's 16 bytes are SMAA 1x's sub-sample indices, which are zero).
**The edges it read were not the drawn size's** (PORT-PAD3, seen with SGSR 1): the weights pass samples them with texel
offsets, `needs_native` sent that binding to a copy stretched to 1920x1080 ("scene proxy resolve for a shader read
R8G8B8A8Srgb"), and the searches went wrong: steps stayed, thin lines became dotted. `smaa_small` (live, `BB_SMAA_SMALL`):
2 (default) the edges as drawn before SGSR 1 only, 1 wherever SMAA is drawn small, 0 as before. The programs do have the
diagonal search (8 steps); the edge test is luma after a power of 1/2.2, threshold 0.1.

## TAA without an upscaler (the same row's third choice; `aa=taa` in graphics.state, `BB_AA=taa`)
Temporal anti-aliasing at the drawn size, no upscaling: the scene is drawn with the jitter at 1920x1080 (at an output
below that, at the output's size), and `taau.comp` resolves the **tone mapping's output** at the same size (the point of
`scene_after_tone`, below, which TAA always takes): values of one kind, so no mask step and no mask write. The result
goes into the same picture with its alpha kept; at 720p into its proxy, so that nothing runs at 1080p. The game's SMAA
is left out while TAA works; where it cannot (no scene recognised: menus, unknown tone mapping; or a tone mapping
target it cannot write) SMAA stays and the log says so once. With an upscaler chosen the row has no effect. No negative
mip bias. Keys: `aa=off|smaa|taa` wins over `smaa=0/1` when it has a value. Particles and transparents drawn after
the tone mapping are not smoothed, and test depth against the jittered scene (as with `scene_after_tone`).

Two things differ from TAAU in `taau.comp` (push bit 1 of `use_reactive`): a narrower filter (exp(-4 d^2), not
-2.29) and a reveal that drops the history also where the view rests. Mac GPU (`tests/run_taau_mac.sh`, synthetic
scenes of 320x180; error: RMS at the reference's edge points):

| | TAA | before these two changes | no anti-aliasing |
|---|---|---|---|
| still scene: PSNR / edge error | 35.4 dB / 0.019 | 33.2 / 0.024 | one frame 24.4 / 0.074 |
| thin lines: contrast kept light, dark | 0.75, 0.69 | 0.67, 0.59 | 1, 1 |
| moving figure, camera still: trail error | 0.053 | 0.105 | one frame alone 0.055 |
| moving figure, camera panning: trail error | 0.118 | 0.121 | one frame alone 0.082 |

Without the game's object vectors (`object_motion=1` in metaphor.ini, read at start; off by default) the inside of a
moving figure is smeared (error 0.15 against 0.04 with them), as with the upscalers.

Chip time (supposed, from GSR 2 at 1080p being 1.7 ms; TAA itself is not measured): about 3 to 5 ms at 1080p and
1.5 to 2.5 ms at 720p for motion, resolve and a small write, less the 1.5 ms of SMAA's edges and weights.

To try on the Thor: upscaler off, Anti-aliasing TAA, at 1080p and at 720p, standing and walking: the log's
"Scene resolution" line, figures' outlines and thin lines, moving figures, menus (SMAA there), the FPS counter ("TAA").

## The town at night with GSR 2: dancing edges, broken outlines, a purple tint (2026-12-30)

**`scene_lights` and `gsr2_lerp` did nothing on the device.** Lamp boxes, points over 12 of 255:
7.4 to 8.1 % with GSR 2 at 2x, 0.64 with `jitter=0`, 0.51 to 0.98 upscaler off; mask, unmix, mip bias
and object motion off changed little. History reset: 0 in the town's log lines.

**The TAAU runs were GSR 2** (their counter says so): the running game did not know the name `taau`,
which the app and the settings file use. So TAAU has not been tried on the device. Fixed.

**Purple (proven on the Mac).** FSR 3.1 and the upscaler off are right, GSR 2 is not. Its convert pass
packs each color as `c / (max + 1)` cut off to 11, 11 and 10 bits. For one flat dark color
(`tests/test_taau_mac.cpp`): at a scene level of 0.003 red and blue come out 1.16 and 1.15, green
0.73; at 0.001 1.67, 1.59 and 0.24; TAAU is exact. **Now** the brightness's square root and the color
differences relative to it, rounded: green against red and blue within 1 % down to 0.001. Upstream's
own 2 % darkening remains. `gsr2_exact=0`: as before.

**Dancing edges and outlines (on the Mac; not yet seen on the device).** Upstream's convert pass cuts
history wherever this frame's depth has a step (more than about 2 % between neighbours), so
silhouettes, frames and lamps before a wall are shown mostly from this frame's jittered samples. The
test scene had no step at its lights; with one, GSR 2 jumps with the jitter and not without it, 0.52
to 0.69 % against TAAU's 0.04 to 0.06. **Now** only `scene_moved.comp` (what last frame's depth shows
was revealed) cuts the history: 0.07 to 0.13 %; swaying leaves 0.85 to 0.25 %; trails of a mover as
before (a mover with exact vectors of its own, camera still: trail error 0.139 to 0.155).
`gsr2_edges=1`: as before. Bloodborne keeps upstream's packing and cut.

**Longer history** (`gsr2_still=1`, off): upstream gives the history at most the weight of one frame's
samples and, with any motion, drops what leaves the color box. Mac: lights before the wall 0.07 to
0.13 % down to 0.00 to 0.02, swaying leaves 0.25 to 0.10; 1.2 dB lower on a still scene with thin
wires, and the one-point lines below suffer more.

**Outlines: not solved.** One-point lines along a figure drawn at half size (Mac): contrast kept, on
a square-root scale, light line / near-black line: TAAU 53 % / 57 to 68 %, GSR 2 as before 45 / 82,
with the depth cut gone 41 / 72, with longer history 37 / 70. So neither upscaler keeps them whole;
TAAU keeps more of light lines, GSR 2 more of dark ones, and the depth-cut change costs GSR 2 some of
both (`gsr2_edges=1` gives it back). An earlier table of points over a linear threshold made TAAU look
to lose dark lines (10 %); that was the measure. TAAU's thin-line lock threshold was tried lower: no
effect here. With the
game's SMAA on (effects full) edges are smoothed after the upscaler; it cannot put back what is
missing from a line.

## Recording what the upscaler is given (2026-12-30)

Create `files/metaphor/upscaler-record.go` while the game runs (with an upscaler on): the next 32
upscaled frames go to `upscaler-record-<n>.bin` beside it (`upscale/record_format.h`). Each frame:
the reduced scene colour as it is (RGBA16F), depth, motion vectors, view distances, the tone path's
mask, jitter, matrices, exposure and flags; frames 8, 16, 24 and 32 also the written-back colour.
At 960x540 to 1920x1080: 442 MB (refused over 1024 MB, `BB_RECORD_LIMIT_MB`, or with less than
512 MB to spare). The memory is taken before the first frame (one hitch there); each frame then adds
a copy of 12 to 29 MB on the chip; the file is written by a thread afterwards, and one line says
`Upscaler record: ... written to`. It is the player's picture: keep it out of the repository.

**Replay on the Mac:** `tests/replay_upscale.sh <file>` runs the recording through GSR 2 (as before,
now, and each switch), TAAU and FSR 3.1 and tells the points that jump between pictures (motion taken
along) and the share of thin-line points present, against a reference gathered from all the frames'
own samples. The reference is only right where the motion vectors are and nothing is revealed.

## Figures' edges in dashes with every upscaler (2026-12-30)

First real recording (night street, GSR 2 2x). Replayed, GSR 2's own picture has the figures' lines
whole; the dashes appear in the write back: the unmix of `scene_write.comp` replaces an edge pixel's
colour with its side's mean over this frame's few reduced texels, and a figure's rim and ink lines lie
on its silhouette, where the mask's sides meet. The device's recorded picture matches that step.
At figure edges, light / dark line points present: GSR 2 65 / 70 % upscaled, 55 / 63 % after the old
write back, 65 / 69 % now; TAAU 67 / 72, 55 / 63, 66 / 72. **Now** a side's colour is taken only where
the two sides differ much (`scene_unmix_from`, 0.04, squared distance in the squashed space; 0.0001:
as before): the black and white points it was made against need such sides, and the test with a dark
figure before bright ground is unchanged (0.00 %). Not yet seen on the device: whether the choice of
mask, still made from this frame, shows along dim edges.
Also seen on the recording: upstream's depth cut (`gsr2_edges=1`) keeps more of the figures' lines
(71 / 76 %) than the default without it, at 0.32 % of points jumping against 0.25 %.

### What is left: single light and dark points along silhouettes (2026-12-30)

On the Thor (0.9.16) with the unmix off the long dashes are gone; single points stay, about every
second output point, also with the mask step off and with `gsr2_edges=1`. **Cause (read from the
tone mapping and seen on the recording):** 848f33bd takes a point through exposure and film curve
where bit 8 of the mask's alpha is clear and passes the scene colour on where it is set, figures one
way, ground the other. The write back chooses the bit for each output point from this frame's render
texels (the game, with the mask step off, loads the nearest one), so its boundary is a saw of render
points under a colour edge that is smooth. The other passes after the write back (bloom, glow,
composite) are blurred or sampled linearly. **To settle on the device:** `scene_path=1` or `2` (every
point one way; figures' or ground's colours then look wrong): the points must go. **Not fixed:** it
needs the tone mapping done both ways where the sides meet and mixed by a smooth coverage.

### White outlines on the device (2026-12-30, 0.9.18): both defaults taken back

Street at night, 1080p output, 960x540 scene (the main session, pictures not in the repository). With
`scene_unmix_from` 0.04 every far figure has a white outline with GSR 2, TAAU and FSR alike, near figures white
points, and with `scene_edge_cover=1` white rims along legs and sword (worst with TAAU); without an upscaler
none. With `scene_unmix_from=0.0001` outlines and rims are gone, the dashed lines are back, and `scene_edge_cover`
makes no visible difference. So the two sides' mix shows at night too (a dark ground value multiplied by exposure,
or a figure's value passed through it). **The replay could not see this: it measures before tone mapping.**
Defaults now: `scene_unmix_from` 0.0001, `scene_edge_cover` 0.

### Tried: the side at edges gathered over frames (2026-12-30, `scene_edge_cover`, off)

Confirmed on the Thor (0.9.17): with `scene_path=1` and `2` the points are gone. With one path the
colour is still the smooth mix, so a mixed colour through either path does no harm here: the points
came from the boundary between the paths, a saw of render points that flickered. So no second tone
mapping pass is needed. Where the nine render texels around an output point are of both sides,
`scene_write.comp` takes this frame's choice as one sample, weighted by how near the frame's samples
fall, gathers the share along the motion vectors, and sets the bit above half (0.4 to 0.6 keeps what
it was). History only from the frame before and only near edges; a cut or a skipped frame starts anew
and is then as before. The same for every tone mapping shader: it reads the mask as before.
Mac, a figure's side: wrong 2.0 to 0.4-0.8 %, changed between frames 2.5 to 0.0-0.1 %; a one-point
strand 10.7 to 4.5-8.5 % and 15 to 1.6-2.0 %; no halo before bright ground with it on. On the
recording: changed 14.3 to 1.8 % a frame, teeth 3.2 to 2.2 %. No new pass; two output-size RGBA8
pictures (16 MB at 1080p), and for each point near an edge some loads and one store. Not yet seen on
the device. `scene_edge_cover=0`: as before; `BB_SCENE_EDGE_COVER`.

## Upscaling after tone mapping (2026-12-30, `scene_after_tone`, on)

The cause of the edge faults above: the upscaler is given a picture with two kinds of values, one for exposure
and film curve, one already final, told apart by a mask bit; only the tone mapping makes them one. Unless
`scene_after_tone=0` (graphics.state, live; `BB_SCENE_AFTER_TONE=0`) the tone mapping is drawn at the render size,
each texel with its own mask bit, and the upscaler takes its output. No mask step, no unmix, no full-size mask
written (`scene_mask`, `scene_unmix*`, `scene_edge_cover`, the reactive mask: not used).

From a job capture at 1080p and the shaders (numbers only; read, not seen on a device this way):
- The scene's end **is** the tone mapping draw (848f33bd or 3a77ceec): the exposure chain and bloom run before it,
  at the render size already. Nothing lies between.
- Its output is R16F, display-linear, alpha 1; gamma comes in the last pass (d4705726, to 8 bits). Exposure 1.
- After it, at full size as before: depth to R32F, particles and transparents with depth test (one writes the
  mask), their glow (reads the mask), bloom, composite (c828354e: that layer over the tone-mapped scene), SMAA's
  blend, the interface (with depth), gamma. The full-size mask they see is the nearest resolve.
- Bloom is now inside the upscaled picture; before, it was made from the jittered small picture too and added at
  full size behind the resolve. Not visible on the Mac (no recording holds the bloom).
- The way back is the same draw: a tone mapping target that is not a 1920x1080 R16F storage picture that can be
  drawn reduced takes the old way; no known tone mapping means no upscaler, as before. The history is reset when
  the way changes.

Cost, expected from a 1080p perf.log with a 720p scene (write back 2.56 ms, mask step 0.33, tone mapping 0.63):
1.5 to 2.5 ms a frame less.
**On the Thor** (0.9.19, street at night, 1080p output, 960x540 scene): figures' lines whole with GSR 2, TAAU and FSR, no points, no white
outlines, near and far; colours as without upscaler; nothing trails behind the running figure; main menu right. GSR 2 27.1 fps against
25.5 the old way (one window each). Not looked at: day, battle, cutscene. The write back still runs at 1920x1080 (colour and sharpening).
TAA (the Anti-aliasing row) takes the same picture whatever this key says.

## FSR 3.1 soft while the player stands: the camera's sway (PORT-PAD3, 2026-12-31)

Two recordings from the Pad 3 (Grand Trad, 1130x636, standing and turning), checked on the PC. The inputs are right: taking
the last frame to this one with the recorded jitter and motion leaves an error of 1.46 of 255 (standing) and 1.31 (turning),
each other sign, scale or neighbouring frame's camera leaves more (jitter off 2.80, turned round 4.30; motion off 1.61 and
6.22). The camera is never still: it sways 0.2 to 0.8 pixels of a 3840x2160 picture a frame. FSR then resamples its whole
history every frame, and each time some detail goes. AMD cuts the history's weight to 0.15 when the camera moves, but only from
0.5 such pixels on; the sway is just under it. A copy of the accumulation in Python (without locks and shading change), detail
kept against all 32 frames' samples put together, mean change of a point from frame to frame:

| velocityFactor | ground | wall | foliage | PSNR | change, of 255 |
|---|---|---|---|---|---|
| 0 | 57 % | 42 % | 47 % | 28.0 dB | 0.06 |
| 1 (AMD) | 70 | 52 | 57 | 29.0 | 0.10 |
| **2 (proposed)** | 83 | 72 | 74 | 30.3 | 0.20 |
| 8 | 84 | 73 | 74 | 30.2 | 0.20 |

The change is that of the ground; foliage and walls change more: 1.25 to 2.45 and 0.55 to 1.22, points over 12 of 255 in the
foliage 1.3 to 2.7 %. Nothing changes in a real turn (the weight is at 0.15 either way) nor with a camera that rests. Off by default: `fsr_velocity=2` (0 to 8)
in graphics.state, `BB_FSR_VELOCITY`. Set in `fsr_tune.cpp`: AMD's own setter stops at 1. `fsr_test=<bits>`: 1 no HDR flag, 2 no
auto exposure, 4 no moved guard, 8 motion 0, 16 AMD's debug view. **Not yet seen on the device.**
`UpscaleCore::Output` lost its motion pictures at the end of `Record`: recordings held zeros for motion and distance. Fixed.

## SGSR 1 (`upscaler=sgsr1`, PORT-PAD3)

Qualcomm's one-pass spatial upscaler (`host_shaders/sgsr1.comp`), presets as the others. No jitter, history, moved guard or
mask step; mip bias log2 of the scale; the motion pass only after `WantMotion(true)`. The input is the tone mapped picture
(always, whatever `scene_after_tone` says), read from the reduced target and written straight into the game's full-size one.
It smooths no edges, so the game's SMAA stays: by default it runs on the small picture and the upscale follows its blend pass
(SMAA wants unscaled steps, and costs less there). `sgsr_smaa=0`: the upscale first, SMAA at 1920x1080; `2`: no SMAA.
Sharpening off is the filter alone (EdgeSharpness 1), `sharpen=1` with `sharpness=0.5` Qualcomm's own 2. At preset 0 nothing is
done. **Not yet seen on the device.**

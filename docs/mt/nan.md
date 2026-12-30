# Scan for bad texels in float targets (BB_NAN_SCAN)

For a picture that goes black or dim: which pass or dispatch writes NaN, Inf or huge values.
Off unless the variable is set. Code: `gpu/shadps4/video_core/renderer_vulkan/vk_nan_scan.*`, `host_shaders/nan_scan.comp`.
Built for arm64; not yet run on a device (a guess until then: it works).

## Use
1. Start the game with `BB_NAN_SCAN=<trigger file>`, for example `/data/local/tmp/mtaot/user/nan.go`, added to the
   environment the run already uses. `BB_NAN_SCAN_DRAWS=1`: see below. `BB_NAN_SCAN_LIMIT` (1000): what counts as big.
   Upscaler off (`BB_UPSCALER=none`): passes drawn into upscaler proxies are not read.
2. The log says `NanScan: on, waiting for ...`.
3. While the picture is bad: `adb shell touch <trigger file>`. The next frame is scanned; the file is removed.
   Touch it again for another frame (one after `NanScan: end of the frame`). Take one in a good picture too, to compare.
4. `grep NanScan` in the run's log.

## Lines
`NanScan: #order pass vs <hash> ps <hash> draws n target <address> mip layer format WxH nan inf neg big max [BAD]`
- `dispatch cs <hash>` for compute. One line for each float color target (R16F, RG16F, RGBA16F, R32F, RG32F, RGBA32F, R11G11B10F).
- Counts are texels with any channel NaN, Inf, below 0, or above the limit; `max` is the largest finite value.
  `BAD`: NaN, Inf or big (negative alone is normal for motion or normals). A depth copy in R32F may be big by nature.
- Targets of 64x64 and smaller (the exposure chain) also print `first texels` (up to 8, row by row, RGBA).
- The first `BAD` line of the frame is the suspect. A target that is loaded keeps earlier bad texels: compare by address.

## Per draw
With `BB_NAN_SCAN_DRAWS=1`, bad passes with several draws are scanned again in a later frame by themselves
(`NanScan: scanning one frame per draw`): the pass is ended after each draw. Only lines where a count changes are
printed; the first that adds bad texels to an image is marked, with that draw's vs and ps. Keep the enemy in view
until the second `end of the frame`. That frame's picture can differ (a clear repeated by the game's state).

## BB_SHADER_NAN (the translation's NaN rules)
On by default, not for Bloodborne; `BB_SHADER_NAN=0`: as before. The game's programs run with DX10_CLAMP=1 and IEEE=0
and lean on it: their sign() is `clamp(Inf * |x|)`, 0 for x = 0 only because the clamp makes NaN 0. SPIR-V's FClamp of
a NaN is undefined. With the rules: the clamp modifier tests for NaN, V_MIN/V_MAX/V_MIN3/V_MAX3/V_MED3 are NaN-aware,
V_CVT_PKRTZ_F16 stops finite values at 65504, V_MAD/MAC_LEGACY and the `_CLAMP` reciprocals follow GCN (the game's
programs hold none of these). Not done: the compute translator (BB_SHADER_V2) is unchanged.
The rules are part of the shader cache's profile, so the first run after a change translates everything again.
Test: `tools/shader_host/build.sh && python3 tests/test_shader_nan.py`.

## Open: coloured smears in the dark backgrounds of dialogs (2026-12-29, not found)

Reported behind tutorials, the name entry and the save question. In the screen pictures at hand (800x450) the dark backgrounds are smooth or are the artwork: the yellow ochre and blue speckles at the bottom of the difficulty question are also on the screen before it. Not enough to name a pass. Code reading gives two candidates, neither shown: the game blurs the world into small targets, one of them `B10G11R11` (6, 6 and 5 bits of mantissa: coarse in the dark, blue coarsest, but the PS4 uses it too), and one NaN or huge texel in a float target spreads into a coloured blotch in a blur.

To settle it, on a dialog that shows it, in one run: (1) a full-size `adb exec-out screencap -p`; (2) `BB_NAN_SCAN=<file>`, touch the file there, and send the `NanScan` lines; (3) `BB_SCENE_DEBUG=<file>`, touch it there: the passes of that frame; (4) the same place with `BB_SHADER_NAN=0` and with `BB_UPSCALER=none`, a picture each.

## The blue wave in a battle (2026-12-30, open)
Nearly pure blue fluid shapes over the scene, under the interface; still there with the upscaler off.
- Not the upscaler, its mask alignment or the tone mapping's use of the second picture (the latter reads its blue as a
  strength only, and cannot turn colours blue).
- The transparent programs first built at that moment (`93937085`, `95af98b1`, `c79898b2`, `ef7ef537`, `4e6234b0`)
  export their colour with red and blue exchanged, as the target's component swap asks. Other programs of the game do
  the same, so this is right whenever the target is stored blue first and all readers take that into account. Whether
  that holds here is not known.
To find out: `BB_SKIP_PS_FILE=<file>` (a list of pixel shader hashes left out, read every second) names the program
that paints it, and a `BB_CAPTURE_TRIGGER` capture now says for every blending or multi-target draw each target's
address, format, component swap, write mask and blend.

# Shaders: do Metaphor's programs translate? (branch `shaders`, 2026-12-29)

## Result (Mac host, open files only: the loose GSC and the program)
| source | pixel | vertex | compute | translate and pass spirv-val |
|---|---|---|---|---|
| `GFDPS4PRESET.GSC` (107 MB) | 13,497 | 6,922 | 0 | 20,419 of 20,419 |
| `eboot-1.09.elf` | 77 | 22 | 30 | 129 of 129 |

- No geometry, hull, domain, export or local programs in either. `GFDPS4.GSC` (32 bytes) holds none. 7,828 different hashes in the preset.
- Before the fixes, 2 failed: compute programs of the program file with PS4 Pro (Neo) instructions. `sceKernelIsNeoMode` answers 0 here, so the game should not use them.
- Fixed in `shader_recompiler`: `S_PACK_{LL,LH,HH}_B32_B16`, 16 bit float and integer compares, `V_CVT_{F16_U16,F16_I16,U16_F16,I16_F16}`, `V_RCP_F16`, `V_SQRT_F16`,
  `V_MAD_F16`, `V_ADD_NC_I16`, `V_SUB_NC_I16`, `V_SUB_CO_U32` (no carry: a guess). Opcode numbers are recognised from the two programs; results are not checked on a GPU.

## Tool
`tools/shader_host/build.sh`, then `out/shader-host/shader-host --out <dir> <GSC or elf>...` (all 20,548 in about 20 s with 3 jobs).
`--list`, `--only N`, `--disasm N`, `--sample N`, `--subgroup N`. Test: `python3 tests/test_shader_host.py` (hand-made program).
Opcode names come from `opcodes.h` itself: Homebrew's magic_enum gives shifted names for that enum.

## Whole game, 2026-12-29 (second pass)
- **Where programs are:** every file of all 16 PS4 archives (unpacked as needed; textures, sound, movies, message and font files left out) was searched for `OrbShdr`: only two files hold programs, two copies of the preset GSC (7,828 distinct). With the program file that is every shader the game has.
- **The app's translator (v1):** all 20,548 translate and pass spirv-val, also with other made-up formats (`BB_HOST_VARIANT=1`, `2`: float and integer targets, swapped colours, sRGB and integer pictures, other buffer formats). One warning: a Neo compute program asks for 16 bit denormal flushing, which the driver has not. Longest translation on the Mac 5 ms, largest module 197 KB; none near 200 ms (the driver's own compile time is not measured).
- **v2 (compute only in the app):** of 30 compute programs 28 are generated and valid, 2 are refused (`V_SUB_CO_U32`, one IR failure) and fall back to v1. Run: a folder with the two files, `BB_SPIRV_FORMAT_SWEEP=1 bash tools/shader_scan/run_v2_host.sh check <folder>`. Pixel and vertex programs do not use v2 (it would refuse 221 of 7,921).
- Not covered offline: the state a real draw has beyond the variants above (cube, 3D and multisampled pictures), and the driver's compile.

## Container
- GSC: two 16 byte chunk heads (`0SFG`, `0CSG`), records from 0x20. A record from its size field: u32 size (next record at +size+0x22), 0x44 bytes of head
  (the u32 at +0x30 is the program blob's size), the blob (`Shdr`) at +0x44, then parameter and resource names (not parsed).
- Blob: `Shdr`, u16 7, u16 2, u8 type (1 vertex, 2 pixel, 4 compute), 3 bytes, u32 0; common data (slot count in the top byte); stage registers (7; pixel 12);
  input usage slots, then input semantics; code begins `s_mov_b32 vcc_hi, n`; `OrbShdr` trailer at code+(n+1)*8 (stage 0 pixel, 1 vertex, 4 compute; length; hash).
- Slot types seen: 00 resource, 01 sampler, 02 constant buffer, 12 fetch shader, 13/15/16 tables, 17 vertex buffer table, 1b extended user data.

## What the modules ask of the driver
Shader, Int8, Int16, Int64, 8 and 16 bit storage, DrawParameters, DemoteToHelperInvocation (5,766 pixel), SampleRateShading (5,608), image query, 1D images,
FTZ and signed zero/inf/NaN float controls; ImageGatherExtended (2), subgroup quad (1). Neo compute only: Float16, ballot, storage without format,
explicit workgroup layout. No float64, no geometry or tessellation, no AMD extension. Nothing seen that Turnip on the Adreno 740 should lack.

## Not covered
- The profile (Turnip on A740, subgroup 64) is written from memory, not read from a device. No driver has compiled these modules.
- Made up: descriptors (from each program's own use; images 2D or 2D array, never cube, 3D or multisampled), colour formats (RGBA8, integer by export),
  vertex-to-pixel linking (i to i), fetch shaders. A draw's real state gives other variants, so failures of those are not excluded.
- Subgroup 128 breaks one Neo compute module (`lower_wave64_pass.cpp` assumes a smaller one). Pipelines ask for 64 when the driver lets them.

## CPK archives
Their tables are scrambled (no readable `@UTF`), so they were not read through them, and nothing was unscrambled.
Before the instruction to use open files only, their LZ (`CRILAYLA`) blocks were found by magic and unpacked to look for shaders: the only ones seen were
byte copies of the preset in `base.cpk` and `initial.cpk` (patch and DLC: none). No number above rests on this; the copies and that code are deleted.

## For the main session, on the device
Log the driver's features against the list above (float controls, subgroup size 64 for compute and fragment) and build pipelines from the game's real state.

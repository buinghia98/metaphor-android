# libSceFont / libSceFontFt

## Done
- `src/runtime_font.c`: the 24 + 2 functions the eboot imports; names added to `src/import_names.inc`.
  Behaviour follows shadPS4 (GPL-2.0-or-later); glyphs by `third_party/stb/stb_truetype.h` (1.28, public domain / MIT).
- Metrics are FreeType's unhinted ones (26.6 rounding redone); coverage differs by about 1 %.
- Library, renderer and handles are allocated with the game's callbacks; `sceFontMemoryTerm` calls its destroy callback.
- System font sets: `/system/fonts` (Roboto, NotoSansCJK, NotoSansSymbols), or `BB_FONT_DIR`.

## How the game calls it (eboot 1.09, all in one unit at 0xf2d820..0xf2e430)
- MemoryInit (own callbacks, no region), SelectLibraryFt(0), CreateLibraryWithEdition, SupportSystemFonts,
  SupportExternalFonts(n, 0x52), AttachDeviceCacheBuffer(NULL, 1 MiB), SelectRendererFt(0), CreateRendererWithEdition.
- Per font: OpenFontSet(type from the game's table, mode 2) or OpenFontMemory, SetEffectWeight(mode 0), SetEffectSlant,
  SetScalePixel, GetHorizontalLayout, BindRenderer.
- Per glyph: 8-bit surface, GetCharGlyphMetrics, RenderCharGlyphImage with x=-bearingX, y=bearingY-baseline
  (the glyph's box at the surface's corner). On 0x80460042 it tries another code, then '_'.

## Tested (Mac, `tests/test_font.c`, also with address and undefined-behaviour sanitizers)
- Against FreeType with a TrueType font (Lato) and a CFF collection: metrics equal, pixels within 1.2 %.
- Calls, errors, scissor, weight, slant, system sets (with stand-ins under the Android names), allocations balanced.
- `runtime_font.c` and `runtime.c` compile for Android arm64. The whole program was not built or linked.

## Guesses
- System sets: line layout from Roboto's hhea table; which set types mean which CJK order; bold = thickened by 1/24 em.
- Emboldening (weight) is a horizontal and upward spread of coverage, not FreeType's outline emboldening.
- Game fonts: line layout from the font's bounding box (as shadPS4).

## Not done
- A memory descriptor without callbacks, a setup font for OpenFontInstance, a glyph cache.

## To try on the device
- The log has no "Runtime: font:" line (a missing stand-in is named there).
- Text appears, sits right in its boxes (most doubtful with system sets), and Japanese/Korean/Chinese glyphs show.
- That the game's allocator callbacks work from host code (`guest_cpu_call`).

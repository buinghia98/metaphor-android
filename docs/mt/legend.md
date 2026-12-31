# Button legend: PlayStation, Xbox or Nintendo

The side menu's "Button legend" (metaphor.ini `button_legend=playstation|xbox|nintendo`, handed over as `BB_BUTTON_LEGEND`)
changes the pictures of buttons the game draws, while the game runs. Default `playstation`. The pad's mapping does not
change.

| Position | PlayStation | Xbox | Nintendo |
|---|---|---|---|
| bottom, right, left, top | cross, circle, square, triangle | A, B, X, Y | B, A, Y, X |
| shoulders | L1 R1 L2 R2 | LB RB LT RT | L R ZL ZR |
| sticks pressed | L3 R3 | LS RS | L R (stick picture) |
| middle | options, touchpad | menu, view | plus, minus |

The AYN Thor's printed labels are Nintendo's, so `nintendo` matches the device.

## Where the game has them (read from the PS4 files)

Three small BC7 sheets with one mip level, one set for all languages; rectangles in `ui/uv/*.bin`:

| Sheet | Size | Holds | Files |
|---|---|---|---|
| `ui/ss/button.apk` | 512x512 | HUD, menu and battle legends (55 cells, 39 replaced) | `ps4/` and `common/` |
| `ui/ss/msg_icon_pf.apk` | 256x256 | icons inside message texts (20, 12 replaced) | `ps4/` and `common/` |
| `ui/ss/category_button.apk` | 64x64 | "L2", "R2" at a menu's tabs | `common/` |

Texts name buttons only through the `<PAD_ICON n>` tag (the message icon sheet; 61 uses in the English texts): no
private font characters, no face button written as a word. `ui/config/configtable.bin` holds only numbers and is the
same for PS4 and Xbox: no icon set in it. The game has its own "change confirm button" setting; the drawings go by
position, so they stay right with it.

### The button at the speech bubble in the field: a mesh, not a picture

`ps4/effect/icon/icon_0061.epl` (98,749 bytes; the same bytes as `common/effect/icon/ps4_icon_0061.epl`) holds the bubble
and the button as four flat meshes of one colour each: 12-byte corners (a position alone), 16-bit indices, no texture, so
no mip levels either. The program picks this one icon by platform (path builder +0x84d7a0, id 61; the only one of its 116
callers' paths with the platform flag that is an icon). The game ships the others as `common/effect/icon/{xbox,ps5,pc}_icon_0061.epl`;
the bubble's two meshes are the same in all, the last two are the button:

| Part | PlayStation (indices / corners) | Xbox |
|---|---|---|
| sign | 1050 / 346 | 198 / 64 |
| dark disk with a hole of the sign's outline | 2103 / 634 | 1515 / 406 |

Searched for more (2026-12-30): these index lists and the sign's colour in 4,519 effect and 13,052 model, table and event
files (only the files above have them); the 190 models of the other icon effects, looked at; the four signs as a pattern,
at eight scales, in all 4,184 different pictures of the 1,906 UI packs and the 2,880 inside effect and model files (a
sign that is tilted or drawn otherwise is not found this way; the loose `.tex` files of the models were not searched).
Beyond the sheets above and the tutorial pages it finds one sign each in `common/ui/ss/{pause,camp_top,camp_system_01}.apk`. In the layouts (`.ssbp`) only parts named
`(tmp)_...` use those cells: stand-ins, and the program holds the names of these parts and of the `button/...` cells it has
for them. So they are left alone (read from the files, not watched in the game).

## What each style shows

- **Xbox**: the game's own set, `common/ui/ss/button.apk` (same rectangles, coloured letters, its own d-pad and sticks),
  its BC7 blocks copied over the PS4 sheet unchanged. `bb-guide --buttons` reads it from the player's archives (update
  over game) at each start into `metaphor/data/buttons.bin` (app-private; never shipped or committed). Message icons are
  cut from the same set. The set has nothing for the 19x18 tab letters: ours.
- **Nintendo**: the same set; A/B and X/Y change places, and L, R, ZL, ZR, plus and minus are ours on the set's shapes
  (ZR on the battle menu's picture uses the RB plate). The PS4 files hold no Nintendo set.
- **Without the set** (file not readable): our own drawings for both.
- **At the speech bubble**: Xbox the game's own meshes and colour, Nintendo our X in the same style (`DrawPrompt`; the
  colour is that of the set's X); without the file our Y.
- Not changed: the tutorial pages (`ps4*/ui/texture/tutorial*.apk`) are screenshots with PlayStation buttons in them.

## How (video_core/texture_cache/bb_button_legend.*)

Every upload of a single-level BC7 picture of 512, 256 or 64 points a side is fingerprinted (a sum of block hashes over
guest memory: the same whatever order the tiling gives the blocks), also with PlayStation chosen, so that a later change
knows the sheets. Known sheets are kept in a list and excluded from `BB_TEX_HOME`. For another style than PlayStation the
pictures are copied over the sheet after its upload.

The app writes the choice to `metaphor/legend.state`; the GPU library reads it twice a second between submissions. On a
change the listed sheets are marked as written by the game, so each is uploaded from guest memory again at its next use
(the upload's own barriers order it after the frames that read it) and then drawn over, or not: PlayStation is the
game's bytes again. A sheet that is evicted or not yet loaded gets the current style when it is uploaded.

Cost: the fingerprint (13 us for 256 KiB on the Mac) at uploads of pictures of those sizes, the file read, and after a
change at most a few ms per sheet to build it (0.2 to 4 ms on the Mac), once. Nothing per draw for the sheets.
`BB_BUTTON_LEGEND_LIVE=0`: no state file, the style of the start stays (then PlayStation costs nothing at all).

### The speech bubble's button (bb_legend_prompt.*, vk_legend_prompt.cpp)

`bb-guide --buttons` puts the two Xbox meshes behind the sheet in `buttons.bin` (if they cannot be read: the sheet alone).
With Xbox or Nintendo chosen, a draw with 1050 or 2103 indices has its index list compared by fingerprint, then the
positions. If both are the game's, its vertex and index binds point at copies in the stream buffer with the other mesh (the
index list filled up with triangles without area, so the draw's count stays), and the pixel shader's constants at a copy
with the other colour. The program sends the material's colour to the power 2.2 (+0x106b2cd); as stored is known too. The
game's memory is only read: with PlayStation chosen the next picture has the game's own mesh. No simpler mesh or cluster
list is made for such a draw.

Cost: for every other draw one or two comparisons of its index count; for the two draws of a visible bubble two hashes
and copies of 2 to 12 KB in all. The log says once for each part "Button legend: prompt part 0|1: drawn as the chosen pad's",
or why not (then the game's own stays).

Seen on a device (OnePlus Pad 3): the chip gets the corners and indices as they are in the file. Whether the mesh may be
read is asked by its own bytes (`BufferCache::GpuWroteBytes`), not by the 4 KiB pages they lie on: the game keeps these
small meshes in memory the GPU may write beside, and a page marked by a neighbour would leave that part the game's: the
triangle, or, with only one of the two parts replaced, triangle and Y in one another (seen; this cause is to be confirmed). `BB_BUTTON_LEGEND_LOG=1` counts both parts every
5 s ("beside what the GPU wrote": draws the page rule would have left); without it the counts are printed only when a part
was left. A second line `pages` in `legend.state`, or `BB_LEGEND_PAGES=1`, brings the page rule back to compare.

**Not known** (needs the device): whether the game composes legends into pictures of its own (cached text or targets).
Such a picture would keep the old buttons until the game composes it again (closing and opening that screen); none has
been looked for in a running game.

`BB_BUTTON_LEGEND_LOG=1` names pictures of a sheet's size that were not recognized. Test: `tests/test_button_legend.cpp`
(switching, on made-up sheets; the drawings and the BC7 encoder), `tests/test_legend_prompt.cpp` (recognizing, replacing
and going back, on a made-up mesh), `tests/mt/guide-live/run.sh` (`buttons.bin` from made-up archives; with the dump: the
fingerprints in the source are those of the real file, and its Xbox meshes are taken).

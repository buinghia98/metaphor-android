# The screen's own shape (native output on a screen that is not 16:9)

With `output_res=native` the game fills the whole screen. A taller screen shows the same width and more above and
below, a wider one the same height and more at the sides. Fixed output sizes stay 16:9. At 16:9 (within 1 %)
nothing is changed. Off: `screen_shape=0` in metaphor.ini (live in graphics.state: 16:9 with bars), or
`BB_SCREEN_SHAPE=0`. Seen on the Pocket DMG (1240x1080) from 0.9.25 on.

## How
- The game draws into 1920x1080 targets whatever the shape; the finished picture is stretched to the screen.
- **Cameras** (`src/runtime_shape.c`): a GFD camera holds near +0x190, far +0x194, vertical field of view in degrees
  +0x198, aspect +0x19c, kind +0x1a4 (0: perspective). The function at 0xfc2ab0 makes projection and frustum planes
  from them (it reads fov and aspect at three places, read in the code). Around it, and around the view's update
  0xfe9e40 (which also fits shadow cascades from fov and aspect), a 16:9 perspective camera is given the screen's
  shape and then its own numbers back. The function that puts a world place on the screen (0xfc4070) is corrected, so
  markers land where the thing is drawn. The three functions are checked by their bytes, no code is changed.
- Left alone: flat (shadow) cameras and any camera whose aspect is not 16:9 (square maps, portraits of their own).
  A 16:9 perspective camera drawing into a picture of its own would be widened too: none is known.
- **2D** (`Rasterizer::UiSqueeze`): draws of vertex programs 417ddd41 and 6d18d3e3 into the 1920x1080 screen, and
  draws of a video's 8-bit planes, are squeezed towards the middle by what the stretch will undo (vertex shader;
  `Profile::ui_squeeze`). A vertex in a corner of the screen or past it stays: fills and fades cover everything.
  Pictures 960 wide or more are not treated as fills. Scissors and part-screen viewports move with them.
- **Sizes** (`src/screen_shape.h`, `GraphicsRule`): the shape is the screen's, limited to 3:4 .. 32:9 (bars past it:
  more than about 100 degrees up and down or 120 to the sides pulls the edges far apart). Each side of the drawn
  picture is at most the game's (1920 and 1080), so never more than 2.07 million pixels.
- A shape is taken at the start. Changing between native and a fixed size on such a screen asks for a restart; a
  screen that changes while the game runs shows the running shape with bars.

## Cost
1240x1080: 1.34 million pixels drawn without an upscaler, against 0.86 million (1240x698) before: 55 % more, and more
of the scene is visible (more draws). With an upscaler the scene is the preset's share of 1240x1080. Not measured.

## Not covered or not known
- 2D drawn by other vertex programs would be stretched. Videos are recognised only by their 8-bit planes; the black
  around them is whatever the game cleared.
- The game's 2D that is kept on screen by the game itself stays inside the 16:9 middle. Picks from the screen into the
  world (none on a pad game is known) are not corrected.
- Two copies of the camera's fov (in 0xfc8450 and 0xfdd930) see the unchanged one.
- 2D drawn with clipping off is squeezed, fills included.

Tests: `tests/test_screen_shape.cpp` (rules over shapes 9:21 to 32:9, the wrappers on made-up cameras, made-up
pictures computed with the same formulas; `test_screen_shape <folder>` writes them), `tests/mt/GraphicsRuleTest.java`,
`tests/mt/test_run_script.sh`. The vertex shader addition itself is not run by any test.

## The 2D after the first device run (2026-12-30)

- **What covers the screen goes on covering it:** where a sprite or text draw lies is worked out from its vertices and
  the three numbers of its constant block (`Rasterizer::UiBounds`, programs 417ddd41 and 6d18d3e3). A draw that reaches
  both sides of the screen on an axis is not squeezed on it, unless it is a video or a full-size picture drawn without
  blending. `BB_SCENE_DEBUG=<file>`, touched, writes one frame's 2D draws with box, blend and texture sizes.
- **Who draws what** (diagnosis, off): `log_2d=1` in graphics.state writes, once a second, every chain of callers of the
  game's six 2D queue functions (0xda7260, 0xda7480, 0xda7950, 0xda79b0, 0xda7e30, 0xda7ee0) with their count and the
  range of the block's words. Numbers and code addresses only. For anchoring HUD panels at the real edges (not done).
- **Upscaler at the shown size** (after the tone mapping, shaped screen only): GSR 2, FSR 3.1 and TAAU make their
  picture at the drawn size (1240x1080: 1.34 M points, not 2.07 M) and write it into the proxy the passes after the
  scene draw into; jitter and texture level go by that width. TAA and SMAA already worked at that size. 16:9 and
  screens of 1920x1080 or more: as before. Expected about 1 to 1.5 ms less at 1240x1080, **not measured**.
- **Another screen's shape on this one:** `screen_override=2400x1080` (or any WxH) in metaphor.ini, with the native
  output; shown with bars.

## Seen on the Pocket DMG (2026-12-30)
- 0.9.25/0.9.28: "a video" was any draw with a large 8-bit picture. That also took in the scene's lights (faffcc50, some 90 a frame), the shadow pass (3777be15)
  and the picture-wide effect of the field's search (bc6bc894, L2): squeezed, so the middle was darker with hard edges. Now a video is a draw of 2 to 4 planes and nothing else.
- 0.9.28: "spans the screen" alone also took in the menus' art and the videos, which were stretched. Now only plain colour of the screen's size covers it.

## The field's HUD at the real edges (2026-12-30)

The game's 2D queue functions only set a draw order (they are called once per panel, not per picture), so the panels are
told at the draw: the boxes of one frame on the Pocket DMG give each panel its own zone on the 16:9 screen (`BbUi2D::Edge`,
the numbers are in `tests/test_screen_shape.cpp`). Mission to the top, round map with place name and sweep and the party
bar and button prompts to the bottom, date and weather stay (to the right edge on wider screens), markers stay. Only
while the last frame showed the round map with the row of prompts, a party row, the mission or the date
(`HudSigns`; the prompts are gone while the game saves): menus, conversations, videos and the big
map have neither. **Known limits:** a marker over a head that comes into a panel's zone moves with it; a menu that keeps
the map and prompts drawn beneath it would have its own parts in those zones moved; the battle HUD is not done; a panel
sliding in may step when it enters its zone.

**Battle and conversation** (frames of 2026-12-30, 0.9.29): `BbUi2D::Hud` tells the arrangement. Battle (three or more of
the party rows' pictures, lower right): turn icons to the top, party rows, "Retry" and the button row to the bottom; the
command wheel, the target mark and what belongs to a figure stay. Conversation (three or more of its button list's
icons, one above the other): everything reaching into the lowest quarter (portrait, text box, list) goes down together.
Menus and videos show none of the three. Not known: an enemy turn without the party rows would let the panels fall
back to the middle; other layouts of conversations (choices, a portrait on the right) were not seen.

A full party (2026-12-30): the rows above the leader's begin higher than the old zone, so they stayed. A row's pieces
are now told by beginning between 940 and 1580 across, below line 640. A marker over a head that comes into that part
moves with it. The three upper rows are worked out from the leader's and one picture; no frame record of them.

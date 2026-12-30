# The guide on the second screen

A day guide and a combat page on the Thor's bottom screen while the game runs. Menu: "Second screen guide" On/Off (on),
"Prepare the day guide", "Import a day guide". Without a second display nothing is shown. The window never takes the
keys or the pad. Derived from the owner's P3R port (GPL-3.0).

## The day guide
- "Prepare" loads https://www.powerpyx.com/metaphor-refantazio-100-walkthrough/ on the device, at the player's tap only
  (User-Agent `Metaphor-guide/1.0 (Android)`; the site's robots.txt allows it), and writes `files/guide/guide.json` in the
  app's private folder. The page credits the site. The page's text and the made file are never committed or printed.
- On the page as it was on 2026-12-29: one part, 137 entries (6/2 to the last), 540 things to do, read in full.
- Format as p3r-android's schedule guide: `title`, `game`, `author`, `by_date` {"MM-DD": key},
  `schedule` {key: {`label`, `from`, `to`, `periods`: [{`time`, `actions`: [{`text`, `highlight`: []}]}]}}.
  A date inside a span, or without an entry, shows the entry before it.
- Follows the game's date and time of day: the present part of the day is brought into view and marked "now". `<` `>` or a
  swipe look around, TODAY returns; a new date returns by itself. Ticks are kept in `files/guide/ticks.txt`.
- No guide file: the page offers "Prepare" and "Import".

## The look
The design follows the game's own screens: the slanted serif date over torn white strips, today's task on a magenta
strip, ink boxes with fine lines past their corners, brush strokes, astrolabe circles, paper grain. Every shape is drawn
here (`GuideArt`). The letters and date numerals are the game's where they can be read (below). Words are English.

## What is shown when (`GuideShow`; behaviour of p3r-android's second screen)
No tap is needed anywhere. `GuideShow` decides without Android's classes, `GuideStage` draws, `GuideScreen` has window and files.

| When | What | How long |
|---|---|---|
| the game starts; its title screen | the card: name, clock, astrolabe, "Getting the game ready" until the first picture | about 12 pictures a second |
| a save runs (date, field or battle) | brush strokes paint the day's page over the card | 560 ms |
| the date moves | ink sweeps in, each day is cut through by the next (up to seven), the last lands as TODAY, the page opens | 1.57 s, +0.4 s a day |
| `fight` leaves 0 | a slash, the cover laid from it, the word; held while the game loads, about 12 pictures a second | 0.5 s |
| enemies can be read | the cover is torn in two along the slash, the enemies stand behind | 420 ms |
| no enemies in 9 s, or over before | the cover is wiped off | 260 ms |
| enemies without a cover | their page is painted on from the right | 380 ms |
| the fight is over | the day's page is painted on, where it was | 520 ms after 0.4 s |

Other rules: a cover comes over a turning day, which does not turn again afterwards. A day that changes in a fight turns after it. Days that
change while days turn follow in the same turn. A date that goes back, or jumps more than seven days, shows only the new one.
A fight that is on when the window opens gets no cover. A game that writes no `guide.state` for 20 s after its first
picture gets the day's page, turned by hand.

Not as in P3R, on purpose: loading a save turns no day (P3R does; dates that move within 3 s of the first count as loading);
the card comes back at the title screen; the cover starts from the sign of a fight's start, not from its running; the
frame rate is worked out once a second instead of four times; there is no menu mode, the day's page stays in every part of the game.

`fight` in `guide.state` counts when it is there (in part 5 `mode` stays `battle` while the results are shown); without it `mode=battle` or an enemy does.

## What it costs
- Paintings (ink, cover, splashes, plates) are made once by a background thread after the window opens and handed to the
  graphics chip; moves only shift, turn and clip them. Pages are painted when what they say changes. At rest nothing is drawn, but once
  a second the frame rate's line on the day's page. About 50 MB of pictures while the window is open (1240x1080), none without it.
- `guide.state` is looked at every 0.1 s (place, time, size) on a thread of its own and read when that changed; `enemies.json` and `metaphor.ini` once a second.
- Android's animations off: pages change at once, no day turns, the cover and the card stand still.
- The frame rate's line: pictures the app has shown of the game (`BbPresent.framesIfLoaded`), the mean over a second. With
  generated pictures it says SHOWN instead of FPS, as those are counted too. The time of single pictures is not known here.

## The guide over the game ("On-screen guide", off by default)
Its own switch beside "Second screen guide"; either works without the other. With it: a place for the field and one
for fights (Automatic: below the mission at the right, above the date; in a fight the top right), size and opacity, all
remembered. It fades in and out. guide.state does not tell of talks or talk bubbles, so it does not fade for them.
- Field: today's open tasks only. Nothing on the title screen, in story scenes, movies and menus (any mode but
  field/battle), without the date, on a day without a page, or with everything ticked.
- Fight: name, HP bar with its numbers beside it, weakness, then "not" (nulled, repelled, drained); with more than three
  kinds these are signs beside the weakness. Nothing under 16 units (26 points on a 1080 screen).
- A view of the app's window above the game's surface: it takes no touches or focus, and is drawn only on change. The
  game's frames go the same way as before, but Android has one more layer to put together; its cost has to be measured
  on the device (the on-screen controller does the same when it is on).

## What the runtime has to write (branch `guide-live`), renamed into place
- `metaphor/guide.state`: `seq`, `mode` (title|field|battle|other), `fight` (0|1|2), `month`, `day`, `weekday`, `time`,
  `enemyN=id,level,hp,maxhp,alive`. Missing: not known; without the date the page is moved by hand.
- `metaphor/guide/enemies.json`: `{"version":1,"enemies":{"<id>":{"name","level","hp","mp","aff":{element:
  "weak|resist|null|repel|drain|normal"},"skills":[name or {"name"}]}}}`.
- `weekday` and `time` are places in the lists `weekdays` and `times` of `enemies.json` (`docs/mt/guide-live.md`).

## Test
`tests/mt/guide/run.sh [folder]` (or `tests/mt/run_all.sh mt_guide`): `ShowTest` scripted runs of a game (loading, days, fights, stops,
quick changes, 12,000 made-up looks), `GuideTest` the pages, `FilmTest` every move; all with made-up pages and enemies. With a folder: pictures at
1240x1080 and `film-*.png`, strips of each move. Not run on a device.

## On the device (main session)
Log: `adb logcat -s` with the app's tag, lines `guide: ...`: `on display N`, `what the moves need is painted`, `fight a (sign, mode, enemies), was b`,
`the date moved`, and the name of every move. "painted a piece in .. ms" (debug) tells what the background work costs.

## The game's letters
The app's pages (`CanvasPainter`) use the game's own letters, read once in the background from the player's files
(`patch.cpk`, then `initial.cpk`, `base.cpk`) and kept in `files/fonts/`; nothing of them is in the app.
- The game's fonts are TrueType files, `en/font/*.ttf`: `a`/`a_italic` TT Jenevers (display serif), `b` More Pro
  Condensed Bold, `c` (= `f`, `h`, `i`, the same bytes) Medium, `c_italic`. Slots: SERIF `c`, BOLD `b`, ITALIC
  `a_italic` (`c_italic` under size 20), HEAVY `a_italic`. Which face the game uses on which screen was not read from
  the program; the choice here is by eye. `en/font/font_basic_data.bin` lists its text styles by these names.
- The field screen's date numerals are no font: pictures `field/date_day_00`..`09`, `date_month_01`..`12`,
  `date_month_slash` in `common/ui/ss/field.apk` (rectangles in `common/ui/uv/fielduv.bin`). HEAVY draws "DD" and
  "MM." with them (the dot becomes the game's slash).
- Missing or unreadable: the system's serif, and a log line "fonts: ...". An empty file `files/fonts/off` turns the
  game's letters off.
- Test: `tests/mt/fonts/run.sh` (`run_all.sh mt_fonts`), made-up archives. Not run on a device.

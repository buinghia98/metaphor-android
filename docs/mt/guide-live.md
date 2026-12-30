# What the running game tells the guide (branch `guide-live`)

Two files in the app's `bbport` folder, both written aside and renamed. The app's side: `docs/mt/guide.md` (branch `cpu2`).

## `guide.state` (`src/runtime_guide.c`)
On with `BB_GUIDE_STATE_FILE=<path>` (the launch script sets it; `guide=0` in `metaphor.ini`: not). Unset: no thread, no cost. A thread of its own
glances every 0.1 s at a few fixed words (part, date, the field's battle, waiting tasks) and looks at everything when one changed, every 0.5 s, and
in a fight every 0.1 s. It reads with `process_vm_readv` (what is not mapped is an answer, not a fault) and writes only on change.

    seq=7  mode=title|field|battle|other  fight=0|1|2  month=6  day=2  weekday=0..4  time=0..6  enemy1=<id>,<level>,<hp>,<most hp>,<1 alive|0>

`fight`: 0 none; 1 a fight is loaded or has begun and no enemy can be read yet; 2 enemies are there (also dead ones, until the game takes them away).
1 comes from the first of: part 5, the task "battle" waiting or running, the field's own battle (state 1 or 2). It comes only at a fight's start (a
retry is one, when its object lies elsewhere); a fight whose enemies are there at once goes 0 to 2. 0 comes when the task is over (won, lost, fled:
state 3), at the title, 1 s after the last enemy is gone, and after 30 s without an enemy. `mode` says `battle` only with an enemy or in part 5.
Log, always: "Guide fight: 0 -> 1 after .. ms; signs: ..", with what glances and looks cost.

One key a line; what is not known is left out. `enemyN` counts from 1 in the battle's own order. `weekday` 0..4 and `time` 0..6 (dawn, morning,
forenoon, noon, evening, night, midnight) are places in the lists `weekdays` and `times` of `enemies.json`. On the title there is no date.

Where it comes from (offsets from the program's start, version 1.09; found through the natives the scripts call by name):

| What | Where | Read from |
|---|---|---|
| total day | i32 +0x2a1aac0, 0 = first of month 6 | `GetMonth`, `GetDay` (+0x77f070, +0x77ed60): months of 30 days, the twelfth 35; week = total % 5 |
| time of day | i32 +0x2a1aac8 | `GetCalendarTime` (+0x77f310) and the table of seven names at +0x264e770 |
| running part | [[+0x2c28108]+0x48]+4 | `SeqExistCalendar`; names in the table +0x264eae0: 1 title, 2 calendar, 3 field, 5 battle, 6 event, 7 novel, 8 town map, 10 camp, 11 first reading, 13 movie |
| battle object | task "battle" in the lists at +0x2db78b0 (+0x5530 next 0x78, +0x5520 next 0x68), its +0x48; begins with +0x2416cd0 | battle start +0x9c310 |
| the same, second way | [[[+0x2c23ee0]+0x20]]: the task of a battle begun in the field; counts while its state (+0) is 1 or 2 | +0x718240, +0x625600 |
| who takes part | list at object+0x150 (the sides: +0x110, +0x130, taken when it is empty); node+0x28 action; action+0x30 unit; unit+8 numbers | `BTL_GET_ID_HP` (+0x3e4b90) |
| numbers | u16 +4 kind (2 enemy), +8 id, +0xc HP, +0x14 base HP, +0x1c state (0x80000 dead), u16 +0x20 level | the accessors at +0x47d5a0.. |
| most HP | base, +30 % / +15 % with passive skill 0x448 / 0x4d4, + i16 +0x1648 | +0x47d790 |
| alive | HP > 0, not dead, action+8 bit 2 not set | +0x11dbb0, +0x422460 |

A task's name is not in the task: at +0x10 lies one of the program's strings, {u32 kind, pointer to the letters at +8, u32 length at +0x10, u32 sum}.
Until 0.9.6 the letters were looked for in the task itself, so no battle was ever found by either way (both ask for the name) and the guide stayed at
the field. Seen and read in a battle begun in the field on the Thor, 2026-12-30: part 3, field's task in state 2, object and enemy list as below.

A battle begun in the field stays in part 3 (seen on the Thor), so the battle's object decides `mode=battle`, not the part. Who cannot be read is left out.

At the start thirteen pieces of that code are summed; with any other program it says so, removes the file and stays off.

## `guide/enemies.json` (`tools/android/guide/bb_guide.cpp`, `bionic/bin/bb-guide`)
`bb-guide OUT.json --game DIR [--update DIR] [--lang en] [--check] [--force]`, run by the launch script before the game. Made from the player's own
archives (`initial.cpk`, `base.cpk`, `localize.cpk`, then the update's `patch.cpk` over them), kept until an archive or the language changes.

    {"version":1,"source":..,"lang":"en","weekdays":[5],"times":[7],"enemies":{"<id>":{"name","level","hp","mp","aff":{..},"skills":[..]}}}

`aff` always has slash, pierce, strike, fire, ice, electric, wind, light, dark, almighty: weak, resist, null, repel, drain or normal. Languages: de en es fr it
jp ko pt-br ru zh-cn zh-tw (from `BB_LANGUAGE`; else English). A failure keeps the old file and the game starts.

## Proven, and not
- Tables: the PS4's have the form of the PC version's; all 398 named enemies are the same in every field when both are read. No skill without a name, no enemy
  of the 1100 fights missing. In all 11 languages.
- Date: read from the code; the owner's auto save holds total day 1, noon, that is the second of month 6, the first day of the written guides. Weekday
  order: the fifth word is the day whose number ends in 5 or 0, as in the guides.
- Date, weekday, time and parts 1, 3, 11: right on the Thor. An enemy's numbers (id, HP, base HP, level) lie as written, found there by the search.
- The way from the program to those numbers: read from the code only; the first try on the Thor did not find the battle, the reason is **not known yet**. Not covered: enemies struck in the field without a battle.
- `fight`: read from the code, tried on a made-up program only. Task states and numbers: +0xfefb80, +0xfefe60, +0xff00e0, the runner +0xff02b0.
- A guess: that no date is shown until a game was begun or loaded, and that between two parts (-1) the mode stays as it was.

## Tests
`tests/mt/run_all.sh guide_state mt_guide_live mt_run_script`: a made-up program image with broken lists and unmapped places; made-up archives, cut and
changed at random; the real tables when the dump is there.

## On the device (main session)
`tests/mt/guide-live/verdict.py run.log [samples] [enemy= level= hp=]` reads the log of one fight: signs with times, the enemy, its HP, the end.
In `files/metaphor/bionic-local.sh`: `export BB_GUIDE_STATE_LOG=1 BB_GUIDE_SCAN=$base/scan.txt`. Then start, load a save before a battle, fight.
- `grep Guide logs/android-game.log`: "Guide state: on", then a line with every place and value whenever one changes: which way led to the battle ("by name",
  "by field") and at which check it failed. "Guide tasks:" are the names and objects of all tasks, while there is no battle.
- `cat guide.state` against the screen: title, field (date, time), battle (level, HP after each hit, dead), after the battle.
- If a value is wrong: write `enemy=<id>[,<HP now>]` and/or `date=<month>,<day>` into `scan.txt` during the battle. Within half a second the memory is
  searched and the log says "Guide scan:" with each place, +0x.. for one inside the program. It also looks for battle objects and climbs from the numbers to unit, action, list and task (up to four more
  passes, 3 to 4 s each on the Thor); the file is removed. Works
  with an unknown version as well.

# Cheats

Side menu > Cheats (`Cheats.java`), all off at first, live: the app keeps them in `metaphor.ini` and rewrites `metaphor/game-cheats.state`; a thread of
the runtime (`src/runtime_cheats.c`) follows it four times a second. `run-metaphor.sh` writes the file at the start (`BB_GAME_CHEATS_FILE`).

| Row | Setting | What it does |
|---|---|---|
| EXP | `cheat_exp` 1, 2, 5, 10, 20 | the amount given to +0x462c80 (member, amount, flag) is multiplied when the flag is 0: battles and items. Flag 1 puts a member to a level and stays |
| Archetype EXP | `cheat_archetype_exp` | the same for +0x425200, only when a battle's end calls it (return address +0xddd504): the other callers fill up to a set rank or are items |
| Maximum money | `cheat_money` | the number at +0x2a0c530 is held at 9,999,999, the game's own limit |
| Maximum MAG | `cheat_mag` | the same for +0x2a0ccd4 |

- No code of the game is changed and the CPU instructions stay as they are: the two functions are wrapped (`guest_cpu_wrap_rare`) when their cheat is first
  switched on. The code around all places is compared with that of 1.09 first; another version: no cheats, a line in the log.
- What was gained is saved with the game. Switching off does not take it back.
- The screen after a battle has its own copy of the numbers: it may show the amount without the factor.
- Places: the cheats for 1.03 by d01v in the GoldHEN collection (GPL-3.0) name the same functions; in 1.09 they lie 0xc0 to 0xd0 bytes further. None of their
  code is used.
- Test: `tests/test_cheats.cpp` calls the game's own translated function on an Apple Silicon Mac.

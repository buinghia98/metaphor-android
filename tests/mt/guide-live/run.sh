#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# bb-guide (tools/android/guide) on made-up archives in the game's form; then, when the dump is there (MT_DUMP, only read), the
# checks of the battle tables on the real one: numbers only, nothing of the game is printed or kept.
set -euo pipefail
cd -- "$(dirname -- "$0")/../../.."
work=$(mktemp -d); trap 'rm -rf "${work:?}"' EXIT
c++ -std=c++17 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined tools/android/guide/bb_guide.cpp -o "$work/bb-guide"
python3 -I tests/mt/guide-live/make_archives.py "$work/ga me" "$work/update"
g() { "$work/bb-guide" "$@"; }
g "$work/e.json" --game "$work/ga me" --update "$work/update" --check
python3 -I - "$work/e.json" <<'PY'
import json, sys
d = json.load(open(sys.argv[1]))
assert d['version'] == 1 and d['lang'] == 'en' and d['weekdays'] == ['W1', 'W2', 'W3', 'W4', 'W5'] and d['times'][6] == 'T7', d
assert list(d['enemies']) == ['1', '2'], d     # 3 has no HP, 4 no name
a, b = d['enemies'].values()
assert (a['name'], a['level'], a['hp'], a['mp'], a['skills']) == ('Ann "the Big" one', 21, 70000, 91, ['Poke', 'Shout']), a
assert list(a['aff'].items()) == [('slash', 'weak'), ('pierce', 'resist'), ('strike', 'null'), ('fire', 'repel'), ('ice', 'drain'), ('electric', 'normal'),
                                  ('wind', 'weak'), ('light', 'normal'), ('dark', 'normal'), ('almighty', 'normal')], a
assert b['name'] == 'Bo\\b' and b['skills'] == [], b
PY
g "$work/e.json" --game "$work/ga me" --update "$work/update" | grep -q kept
g "$work/e.json" --game "$work/ga me" | grep -q '2 enemies'            # without the update: made again, the game's own table
grep -q '"level":11' "$work/e.json"
g "$work/e.json" --game "$work/ga me" --lang de | grep -q '2 enemies'; grep -q 'Änne' "$work/e.json"
g "$work/e.json" --game "$work/ga me" --lang xx | grep -q 'English instead'; grep -q '"lang":"en"' "$work/e.json"
[ ! -e "$work/e.json.tmp" ]
# Refused with a reason, never a crash, and the file there before stays.
before=$(cksum < "$work/e.json")
bad() { local rc=0 out; out=$(g "$@" 2>&1) || rc=$?; [[ $rc == 1 && $out == bb-guide:* ]] || { echo "FAIL ($rc): $* -> $out"; exit 1; }; }
bad "$work/e.json" --game "$work"
bad "$work/e.json" --game "$work/ga me" --lang ../x
bad
mkdir "$work/cut"
size=$(stat -f %z "$work/ga me/initial.cpk" 2>/dev/null || stat -c %s "$work/ga me/initial.cpk")
for ((n = 1; n < size; n += size / 40)); do head -c "$n" "$work/ga me/initial.cpk" > "$work/cut/initial.cpk"; bad "$work/e.json" --game "$work/cut"; done
[[ $before == "$(cksum < "$work/e.json")" ]]
# Changed bytes anywhere: an answer or a reason, no fault (the sanitizers would end with another status).
python3 -I - "$work/ga me/initial.cpk" "$work/cut" "$work/bb-guide" <<'PY'
import pathlib, random, subprocess, sys
d, folder = bytearray(pathlib.Path(sys.argv[1]).read_bytes()), pathlib.Path(sys.argv[2])
random.seed(5)
for n in range(120):
    x = bytearray(d)
    for _ in range(3): x[random.randrange(len(x))] = random.randrange(256)
    (folder / 'initial.cpk').write_bytes(x)
    p = subprocess.run([sys.argv[3], str(folder / 'o.json'), '--game', str(folder)], capture_output=True, text=True)
    assert p.returncode in (0, 1) and 'runtime error' not in p.stderr, (n, p.returncode, p.stderr[-2000:])
PY
echo "PASS: made-up archives"
# --buttons (docs/mt/legend.md): the sheet, then the prompt's two meshes; meshes that cannot be read do not lose the sheet.
g "$work/b.bin" --buttons --game "$work/ga me" | grep 'prompt meshes' > /dev/null
g "$work/c.bin" --buttons --game "$work/sheet" | grep "without the prompt's meshes" > /dev/null
python3 -I - "$work" <<'PY'
import pathlib, struct, sys
b, c = ((pathlib.Path(sys.argv[1]) / n).read_bytes() for n in ('b.bin', 'c.bin'))
sheet = 8 + 128 * 128 * 16 + 512 * 512 * 4
assert len(c) == sheet and c == b[:sheet] and c[:8] == b'BBBTN1\0\0', len(c)
d = b[sheet:]
assert d[:8] == b'BBPRM1\0\0', d[:8]
at = 8
for corners, triangles, green in (7, 6, .1), (8, 7, .3):
    p, n, *colour = struct.unpack_from('<2I3f', d, at)
    assert (p, n) == (corners, 3 * triangles) and [round(x, 5) for x in colour] == [.1, round(green, 5), .3], (p, n, colour)
    at += 20
    assert struct.unpack_from('<f', d, at + 12 * p - 4)[0] == struct.unpack('<f', struct.pack('<f', (3 * p - 1) / 1000))[0]
    assert max(struct.unpack_from(f'<{n}H', d, at + 12 * p)) == p - 1
    at += 12 * p + 2 * n
assert at == len(d), (at, len(d))
PY
echo "PASS: the button file"
# The verdict over a run's log (tests/mt/guide-live/verdict.py): a good one, and one that never found the fight.
python3 -I - "$work" <<'PY'
import pathlib, subprocess, sys
w = pathlib.Path(sys.argv[1])
fight = lambda t, a, b, s: f'{t} Guide fight: {a} -> {b} after 5 ms; signs: {s}; part 3, task 7, enemies 1; a glance costs 9 us, a look 80 us (most 300)\n'
foe = lambda t, hp: f'{t} Guide state: part 3 (at 0x1), dated; battle task 0x2 (way: name; by name holds, by field no), package 0x3, enemies 1; [0x4] id 9 level 2 HP {hp}/50\n'
start = '10.0 Guide state: on (x)\n'
good = start + fight(20.0, 0, 1, 'task waits') + fight(23.5, 1, 2, 'task runs, enemies') + foe(23.5, 50) + foe(30.1, 31) + foe(35.1, 0) + fight(40.0, 2, 0, 'none')
def run(log, samples):
    (w / 'l').write_text('noise\n' + log), (w / 's').write_text(samples)
    p = subprocess.run([sys.executable, '-I', 'tests/mt/guide-live/verdict.py', str(w / 'l'), str(w / 's'), 'enemy=9', 'level=2', 'hp=50'], capture_output=True, text=True)
    return p.returncode, p.stdout + p.stderr
rc, out = run(good, '1.0|seq=1;mode=field;fight=0;\n2.0|seq=2;mode=field;fight=1;\n3.0|mode=battle;fight=2;\n4.0|mode=field;fight=0;\n')
assert rc == 0 and 'HP: 50 31 0' in out and 'all of it holds' in out, out
rc, out = run(start, '1.0|seq=1;mode=field;\n')
assert rc == 1 and 'no sign of a fight' in out and 'Traceback' not in out, out
PY
echo "PASS: the verdict"
dump=${1:-${MT_DUMP:-}}
game=$(ls -d "$dump"/game/*/ 2>/dev/null | head -1) update=$(ls -d "$dump"/update/*/ 2>/dev/null | head -1)
if [[ -n $dump && -f ${game}initial.cpk && -f ${update}patch.cpk ]]; then
    g "$work/real.json" --game "${game%/}" --update "${update%/}" --check | grep '^check:' | tee "$work/check"
    grep -q '398 named; 801 affinity rows, 0 missing, 0 with two answers at once; .* 0 without a name; 1100 fights, 0 enemies' "$work/check"
    echo "PASS: the real tables"
    # The prompt the game loads is the one the GPU library knows, and the library takes the meshes made from the real files.
    g "$work/real.bin" --buttons --game "${game%/}" --update "${update%/}" --check | grep '^check: prompt' > "$work/check"
    cache=gpu/shadps4/video_core/texture_cache
    [[ $(wc -l < "$work/check") -eq 2 ]]
    while read -r _ _ indices corners a b; do
        tr '\n' ' ' < $cache/bb_legend_prompt.h | tr -s ' ' | grep -qiF "{$indices, $corners, 0x$a, 0x$b}" || { echo "FAIL: another prompt: $indices $corners $a $b"; exit 1; }
    done < "$work/check"
    c++ -std=c++20 -O1 -Igpu/shadps4 tests/test_legend_prompt.cpp $cache/bb_legend_prompt.cpp $cache/bb_button_legend.cpp -o "$work/prompt"
    "$work/prompt" "$work/real.bin"
    echo "PASS: the real prompt"
fi

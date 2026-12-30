# SPDX-License-Identifier: GPL-3.0-or-later
"""Reads the log of a run with BB_GUIDE_STATE_LOG=1 through one fight and says what held.
verdict.py run.log [samples] [enemy=232 level=3 hp=200]; samples: lines "<seconds>|<guide.state with ; for line ends>". Status 1: something did not hold."""
import re, sys

args = [a for a in sys.argv[1:] if '=' not in a or '/' in a]
want = dict(enemy=232, level=3, hp=200)
want.update((a.split('=')[0], int(a.split('=')[1])) for a in sys.argv[1:] if a not in args)
fights, foes, tasks, costs, first = [], [], [], '', None
on = False
for line in open(args[0], errors='replace'):
    m = re.match(r'\s*([0-9]+\.[0-9]+)\s+(Guide .*)', line)
    if not m: continue
    t, text = float(m[1]), m[2]
    first = t if first is None else first
    on |= text.startswith('Guide state: on')
    if text.startswith('Guide tasks'): tasks.append(text)
    f = re.match(r'Guide fight: (\d) -> (\d) .*?; signs: ([^;]*); .*?; (a glance.*)', text)
    if f: fights.append((t, int(f[1]), int(f[2]), f[3])); costs = f[4]
    way = re.search(r'\(way: (\w+);', text)
    for i, level, hp, most in re.findall(r'\bid (\d+) level (\d+) HP (-?\d+)/(\d+)', text):
        foes.append((t, int(i), int(level), int(hp), int(most), way[1] if way else '?'))
bad = 0
def say(ok, text):
    global bad
    bad += not ok
    print(('OK    ' if ok else 'FAIL  ') + text)
say(on, 'the guide\'s state is on' if on else 'no line "Guide state: on": another program version, or BB_GUIDE_STATE_FILE is not set')
for t, a, b, signs in fights: print(f'      {t - first:7.1f} s  fight {a} -> {b}  ({signs})')
begun = next((f for f in fights if f[1] == 0 and f[2]), None)
there = next((f for f in fights if f[2] == 2), None)
over = next((f for f in fights if there and f[0] > there[0] and f[2] == 0), None)
say(bool(begun and begun[2] == 1), f'the fight is told before its enemies: by {begun[3]}' if begun and begun[2] == 1 else
    'the enemies came without a 1 before them' if begun else 'no sign of a fight')
say(bool(there), f'enemies {there[0] - begun[0]:.1f} s after the first sign' if there else 'fight never came to 2')
mine = [f for f in foes if f[1] == want['enemy']]
if mine:
    say(mine[0][2:4] == (want['level'], want['hp']), f'enemy {want["enemy"]}: level {mine[0][2]}, HP {mine[0][3]} of {mine[0][4]} (found by {mine[0][5]})')
    hp = [f[3] for f in mine]
    steps = [hp[0]] + [b for a, b in zip(hp, hp[1:]) if a != b]
    say(len(steps) > 1 and steps == sorted(steps, reverse=True), 'HP: ' + ' '.join(map(str, steps)))
else: say(False, f'enemy {want["enemy"]} was never read' + (f'; others: {sorted({f[1] for f in foes})}' if foes else ''))
after = [f for f in fights if over and f[0] > over[0]]
say(bool(over), f'the fight is over {over[0] - there[0]:.1f} s later' if over else 'fight did not go back to 0')
if after: print(f'      {len(after)} more changes after it (another fight, or it does not hold still)')
if len(args) > 1:
    seen = [l.rstrip('\n').split('|', 1) for l in open(args[1], errors='replace') if '|' in l]
    keys = [(float(t), dict(p.split('=', 1) for p in s.split(';') if '=' in p)) for t, s in seen]
    row = [k.get('fight', '?') + '/' + k.get('mode', '?') for _, k in keys]
    row = [a for i, a in enumerate(row) if not i or a != row[i - 1]]
    say('1' in {r[0] for r in row} and '2/battle' in row and row[-1] == '0/field', 'guide.state itself (fight/mode): ' + ' '.join(row))
if costs: print('      ' + costs)
if bad:
    states = [l for l in open(args[0], errors='replace') if 'Guide state:' in l and 'part' in l]
    for l in states[-2:]: print('      ' + l.strip()[:700])
    for l in tasks[-3:]: print('      ' + l[:700])
print('VERDICT: ' + ('all of it holds' if not bad else f'{bad} did not hold'))
sys.exit(bool(bad))

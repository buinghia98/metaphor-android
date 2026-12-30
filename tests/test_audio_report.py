#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""tools/mt/audio_report.py on made-up dumps with known faults."""
import array, math, os, struct, sys, tempfile
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'tools', 'mt'))
import audio_report as r


def wav(path, channels, frames):
    data = array.array('h', [int(x * 32767) for f in frames for x in f]).tobytes()
    head = b'RIFF' + struct.pack('<I', 36) + b'WAVEfmt ' + struct.pack('<IHHIIHH', 16, 1, channels, 48000, 96000 * channels, 2 * channels, 16)
    open(path, 'wb').write(head + b'data' + struct.pack('<I', 0) + data)  # sizes stale, as after a kill


def tone(i, hz=300, level=0.3):
    return level * math.sin(2 * math.pi * hz * i / 48000)


def run(frames, channels=2, events=(), name='d'):
    with tempfile.TemporaryDirectory() as d:
        wav(os.path.join(d, name + '.wav'), channels if name == 'd' else 2, frames if name == 'd' else [(0.1, 0.1)])
        if events:
            with open(os.path.join(d, 'd.csv'), 'w') as f:
                f.write('t_ns,what,port,a,b\n' + ''.join('%d,%s,%d,%d,%d\n' % e for e in events))
        return ' | '.join(r.report(os.path.join(d, 'd.wav'), out=lambda s: None))


good = [(tone(i), tone(i)) for i in range(48000)]
assert run(good) == '', run(good)
gap = list(good)
gap[20000:20600] = [(0, 0)] * 600
assert 'mixed: 1 gaps' in run(gap), run(gap)
click = list(good)
click[30000] = (0.95, tone(30000))
assert 'clicks' in run(click), run(click)
loud = [(max(-1, min(1, 4 * a)), max(-1, min(1, 4 * b))) for a, b in good]
assert 'clipped runs' in run(loud), run(loud)
left = [(a, 0) for a, b in good]
assert 'one side' in run(left), run(left)
# 8 channels with a 3 kHz tone on the low-frequency channel.
eight = [(tone(i), tone(i), 0, tone(i, 3000), 0, 0, 0, 0) for i in range(48000)]
assert 'low-frequency' in run(eight, channels=8), run(eight, channels=8)
# The output takes 512 frames every 12 ms instead of 10.67 ms.
slow = [(i * 12000000, 'M', -1, 0, 0) for i in range(400)]
assert 'wrong speed' in run(good, events=slow), run(good, events=slow)
hole = [(i * 10666667, 'M', -1, 0, 0) for i in range(400)] + [(1, 'U', 0, 256, 0)]
assert run(good, events=hole) == '1 holes while a port was playing', run(good, events=hole)
print('PASS: audio report')

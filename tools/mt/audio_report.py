#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Reads a BB_AUDIO_DUMP=<file.wav> dump (src/runtime_audio.c): what nobody has to listen to.

    python3 tools/mt/audio_report.py <file.wav> [--list N]

Looks at the mixed output and every <file>.port*.wav: gaps (silence cut into sound), clicks (jumps far
above the sound around them), clipping, level left and right, 8-channel ports with high tones where the
low-frequency channel should be (a sign of a wrong channel order), and from <file>.csv the speed against
the clock, late buffers and holes. It cannot know what the game meant to play: left and right swapped
needs one listen to a sound whose side is known."""
import argparse, array, glob, math, struct, sys

RATE = 48000


def read_wav(path):
    data = open(path, 'rb').read()
    if data[:4] != b'RIFF' or data[8:12] != b'WAVE':
        raise ValueError(path + ': not a WAV file')
    tag, channels = struct.unpack_from('<HH', data, 20)
    body = data[44:]  # the app is killed, not closed: the file's length counts, not the header's
    kind = 'f' if tag == 3 else 'h'
    a = array.array(kind)
    a.frombytes(body[:len(body) - len(body) % (a.itemsize * channels)])
    scale = 1.0 if tag == 3 else 1 / 32768
    return channels, [[x * scale for x in a[c::channels]] for c in range(channels)]


def when(frame):
    return '%d:%06.3f' % (frame // (60 * RATE), frame % (60 * RATE) / RATE)


def gaps(chans, least=0.004, most=1.0):
    """Runs of exact silence with sound on both sides within 50 ms. Longer ones are pauses."""
    n = len(chans[0])
    loud = [any(c[i] for c in chans) for i in range(n)]
    out, i = [], 0
    near = int(0.05 * RATE)
    while i < n:
        if loud[i]:
            i += 1
            continue
        j = i
        while j < n and not loud[j]:
            j += 1
        if least * RATE <= j - i <= most * RATE and i > 0 and j < n:
            before = max(abs(c[k]) for c in chans for k in range(max(0, i - near), i))
            after = max(abs(c[k]) for c in chans for k in range(j, min(n, j + near)))
            if before > 0.003 and after > 0.003:
                out.append((i, j - i))
        i = j
    return out


def clicks(chan, block=480):
    """A step between two samples over 0.2 of full scale and ten times the usual step around it."""
    out = []
    for start in range(0, len(chan) - 1, block):
        part = chan[start:start + block + 1]
        steps = [abs(b - a) for a, b in zip(part, part[1:])]
        if not steps or max(steps) < 0.2:
            continue
        usual = sorted(steps)[len(steps) * 9 // 10]
        for k, s in enumerate(steps):
            if s >= 0.2 and s > 10 * usual + 0.02 and (not out or start + k - out[-1] > block):
                out.append(start + k)
    return out


def clipping(chan, least=3):
    """Runs of at least `least` samples at full scale."""
    out, run = [], 0
    for i, x in enumerate(chan):
        if x >= 32766 / 32768 or x <= -32767 / 32768:
            run += 1
            if run == least:
                out.append(i - least + 1)
        else:
            run = 0
    return out


def rms(chan):
    return math.sqrt(sum(x * x for x in chan) / len(chan)) if chan else 0.0


def height(chan):
    """RMS of the steps over RMS: 2 sin(pi f / rate) for one tone; small for low sounds only."""
    r = rms(chan)
    return rms([b - a for a, b in zip(chan, chan[1:])]) / r if r else 0.0


def db(x):
    return '%.1f dB' % (20 * math.log10(x)) if x > 0 else 'silent'


def read_events(path):
    out = []
    try:
        with open(path) as f:
            next(f, None)
            for line in f:
                part = line.strip().split(',')
                if len(part) == 5:
                    out.append((int(part[0]), part[1], int(part[2]), int(part[3]), int(part[4])))
    except FileNotFoundError:
        pass
    return out


def timing(events):
    """Lines about speed and the faults the runtime itself counted."""
    lines, faults = [], []
    mixed = [e[0] for e in events if e[1] == 'M']
    if len(mixed) > 100:
        speed = (len(mixed) - 1) * 512 / RATE / ((mixed[-1] - mixed[0]) / 1e9)
        lines.append('output took %d periods: %.3f x real time' % (len(mixed), speed))
        if abs(speed - 1) > 0.01:
            faults.append('wrong speed: the output is taken at %.3f x real time' % speed)
        stalls = sum(1 for a, b in zip(mixed, mixed[1:]) if b - a > 50e6)
        if stalls:
            faults.append('%d stalls of the output over 50 ms' % stalls)
    ports = {}
    for t, what, port, a, b in events:
        if what == 'G':
            p = ports.setdefault(port, {'first': t, 'last': t, 'frames': 0, 'over': 0, 'n': 0})
            p['last'], p['n'] = t, p['n'] + 1
            p['frames'] += a
            p['over'] += b
    for port, p in sorted(ports.items()):
        span = (p['last'] - p['first']) / 1e9
        if span > 1 and p['n'] > 1:
            speed = p['frames'] * (p['n'] - 1) / p['n'] / RATE / span
            lines.append('port %d: the game gave %.1f s of sound in %.1f s (%.3f x)' % (port, p['frames'] / RATE, span, speed))
            if speed < 0.97:
                faults.append('port %d: the game is slower than the sound: %.3f x' % (port, speed))
        if p['over']:
            lines.append('port %d: %d float samples over full scale' % (port, p['over']))
    for what, name in (('U', 'holes while a port was playing'), ('P', 'times silence was put before a late buffer'),
                       ('L', 'buffers over a period late'), ('D', 'buffers dropped (output not read)')):
        hit = [e for e in events if e[1] == what]
        if hit:
            faults.append('%d %s' % (len(hit), name))
    clipped = sum(e[3] for e in events if e[1] == 'M')
    if clipped:
        faults.append('%d samples clipped by mixing the ports' % clipped)
    return lines, faults


def report(path, listed=10, out=print):
    base = path[:-4] if path.endswith('.wav') else path
    lines, faults = timing(read_events(base + '.csv'))
    files = sorted(glob.glob(glob.escape(base) + '.port*.wav'))
    if glob.os.path.exists(base + '.wav'):
        files.insert(0, base + '.wav')
    for name in files:
        channels, chans = read_wav(name)
        n = len(chans[0])
        short = name[len(base) + 1:] if name != base + '.wav' else 'mixed'
        out('%s: %d channels, %.1f s' % (short, channels, n / RATE))
        if not n:
            continue
        out('  level: ' + '  '.join('%d: %s' % (i, db(rms(c))) for i, c in enumerate(chans)))
        if max(rms(c) for c in chans) == 0:
            continue
        found = gaps(chans)
        if found:
            faults.append('%s: %d gaps' % (short, len(found)))
            out('  gaps: ' + ', '.join('%s (%.0f ms)' % (when(i), l * 1000 / RATE) for i, l in found[:listed]))
        for what, finder in (('clicks', clicks), ('clipped runs', clipping)):
            hit = sorted(i for c in chans for i in finder(c))
            if hit:
                faults.append('%s: %d %s' % (short, len(hit), what))
                out('  %s: %s' % (what, ', '.join(when(i) for i in hit[:listed])))
        if channels == 2:
            left, right = rms(chans[0]), rms(chans[1])
            if min(left, right) < 0.1 * max(left, right):
                faults.append('%s: one side is silent or 20 dB weaker (left %s, right %s)' % (short, db(left), db(right)))
        if channels == 8:
            # Order in the dump: FL FR C LFE BL BR SL SR.
            if rms(chans[3]) > 0.001 and height(chans[3]) > 0.15:
                faults.append('%s: the low-frequency channel carries high tones (channel order?)' % short)
    for line in lines:
        out(line)
    out('faults:' if faults else 'no faults found')
    for f in faults:
        out('  ' + f)
    return faults


if __name__ == '__main__':
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('wav')
    ap.add_argument('--list', type=int, default=10, help='how many places to name for each fault')
    args = ap.parse_args()
    report(args.wav, args.list)

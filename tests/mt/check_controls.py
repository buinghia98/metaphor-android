#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The names the app writes into the pad file (PadBridge.java, TouchControllerOverlay.java) are the ones the runtime reads."""
import pathlib, re, sys
root = pathlib.Path(__file__).resolve().parents[2]
java = root / 'tools/android/frontend/src/com/ducvd89/metaphor'
runtime = (root / 'src/runtime_pad.c').read_text()
table = runtime[runtime.index('} pad_names[]'):runtime.index('#define PAD_NAMES')]
read = set(re.findall(r'\{"(\w+)",BTN_', table))
bridge = (java / 'PadBridge.java').read_text()
sent = set(re.findall(r'"(\w+)"', re.search(r'BUTTONS=\{(.*?)\}', bridge, re.S).group(1)))
overlay = (java / 'TouchControllerOverlay.java').read_text()
touch = set(re.findall(r'"(\w+)"', re.search(r'NAMES=\{(.*?)\}', overlay, re.S).group(1))) - {'leftstick'}
missing = (sent | touch) - read
missing |= {n for n in ('touchpad', 'options', 'l3', 'r3') if n not in sent or n not in touch}
missing |= {f'{a}=' for a in ('lx', 'ly', 'rx', 'ry', 'l2', 'r2') if f'"{a}=' not in runtime and f'"{a[:2]}=' not in runtime}
if missing: sys.exit('not read by the runtime or not offered: ' + ', '.join(sorted(missing)))
print(f'PASS: {len(sent)} controller and {len(touch)} touch buttons are read by the runtime')

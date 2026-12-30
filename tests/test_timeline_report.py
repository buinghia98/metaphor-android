#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""tools/mt/timeline_report.py on a made-up timeline: the GPU's idle time and whom it is charged to."""
import io
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "mt"))
import timeline_report as t  # noqa: E402

MS = 1000000
lines = []


def at(ms, event, arg=0, arg2=0):
    lines.append("%d %d %d %d\n" % (MS * 100 + int(ms * MS), event, arg, arg2))


at(0, t.SUBMIT_DONE, 1)
at(1, t.VK_SUBMIT, 10)
at(5, t.GPU_DONE, 10)
# 5..8: the game holds: the lock for 2 ms, then on its own; 8..9 translating; 9 submit.
at(4, t.DIDLE_B)
at(5, t.LOCK_B)
at(7, t.LOCK_E)
at(8, t.DIDLE_E)
at(9, t.VK_SUBMIT, 11)
at(12, t.GPU_DONE, 11)
# 12..15: a flip label.
at(12, t.LABEL_B, 1)
at(15, t.LABEL_E)
at(15, t.VK_SUBMIT, 12)
# No gap: the next is submitted before the GPU is done with 12.
at(16, t.VK_SUBMIT, 13)
at(20, t.GPU_DONE, 12)
at(2, t.FLIP_REQ, 1)
at(3, t.FLIP_DONE, 1)
at(20, t.SUBMIT_DONE, 2)

events = t.parse(lines + ["0 0 0 0\n"])
r = t.analyse(events)
assert [(g[2], (g[1] - g[0]) // MS) for g in r["gaps"]] == [(11, 4), (12, 3)], r["gaps"]
got = {name: ns / MS for name, ns in r["by_cause"].items()}
assert got == {"no command list: the game waits for the submit lock": 2.0,
               "no command list: the game is building or waiting on its own": 1.0,
               "translating (command and recording threads)": 1.0,
               "command stream waits for a flip label (present thread)": 3.0}, got
text = io.StringIO()
t.report(events, out=text)
assert "1 frames of 20.00 ms" in text.getvalue() and "GPU idle: 7.00 ms" in text.getvalue(), text.getvalue()
print("timeline report: ok")

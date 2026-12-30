#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""tools/mt/soft_report.py on a made-up census: what may go to half size, the runs and the estimate."""
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "mt"))
import soft_report as s  # noqa: E402


def line(number, elements, samples, blend="1 4 5 0 1 5 0", depth="1 0 3", color=0):
    return ("%d prim 4 elements %d instances 1 vs 00 ps 00 blend %s sep 0 mask f depth %s stencil 0 attach 1 "
            "fragcoord 0 zexport 0 discard 0 writes 0 readscolor %d readsdepth 1 tex - samples %d\n"
            % (number, elements, blend, depth, color, samples))


draws = s.parse(["# softcensus 1 precise 1 draws 8\n",
                 line(0, 6, 1000000),                       # over: run 1
                 line(1, 6, 500000, "1 4 1 0 1 1 0"),       # additive: same run
                 line(2, 3000, 100000),                     # sparks: 100 samples a triangle
                 line(3, 6, 2000000),                       # run 2
                 line(5, 6, 100000),                        # a draw elsewhere before it: run 3
                 line(6, 6, 300000, "0 1 0 0 1 0 0"),       # opaque
                 line(7, 6, 0, color=1)])
total, groups, kept = s.analyse(draws, 1000)
assert total == 4000000
assert [(g["draws"], g["samples"]) for g in groups] == [(2, 1500000), (1, 2000000), (1, 100000)], groups
assert set(kept) == {"small triangles", "opaque", "reads the colour"}, kept
gain, good = s.estimate(total, groups, 8.0, 1.3)
assert len(good) == 2 and abs(gain - (8 * 0.375 * 0.75 - 1.3 + 8 * 0.5 * 0.75 - 1.3)) < 1e-9, (gain, good)
print("soft report: ok")

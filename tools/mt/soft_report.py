#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""What drawing the soft blended draws at half size would win, from a soft_census.txt
(gpu/shadps4/video_core/renderer_vulkan/vk_soft_census.h).

  soft_report.py soft_census.txt --pass-ms 7.65 [--group-ms 1.3] [--min-area 1000]

A draw can go to the half-size target when it blends over (source alpha or premultiplied) or adds, writes
no depth, uses no stencil, does not read the scene colour, writes no memory or depth and does not take its
place from the pixel position. It is worth it when its triangles are large (covered samples a triangle).
Draws that follow one another form a group; each group costs a depth reduction and a blend-up. The pass
time is split by covered samples, which is not the same as cost (shaders differ): an estimate."""
import argparse

ONE, SRC_ALPHA, INV_SRC_ALPHA = 1, 4, 5


def parse(lines):
    draws = []
    for line in lines:
        part = line.split()
        if not part or part[0] == "#":
            continue
        d = {"number": int(part[0])}
        i = 1
        while i < len(part):
            key = part[i]
            if key == "blend":
                d["blend"] = [int(v) for v in part[i + 1:i + 8]]
                i += 8
            elif key == "depth":
                d["depth"] = [int(v) for v in part[i + 1:i + 4]]
                i += 4
            else:
                value = part[i + 1]
                d[key] = value if key in ("vs", "ps", "tex", "mask") else int(value)
                i += 2
        draws.append(d)
    return draws


def mode(d):
    """"over", "add", or why the draw stays at full size."""
    enable, src, dst, func = d["blend"][:4]
    if not enable:
        return "opaque"
    if func != 0 or src not in (ONE, SRC_ALPHA):
        return "other blend %d %d %d" % (src, dst, func)
    if dst not in (ONE, INV_SRC_ALPHA):
        return "other blend %d %d %d" % (src, dst, func)
    if d["depth"][1] and d["depth"][0]:
        return "writes depth"
    for key, why in (("stencil", "stencil"), ("readscolor", "reads the colour"), ("writes", "writes memory"),
                     ("zexport", "writes depth"), ("fragcoord", "uses the pixel position")):
        if d[key]:
            return why
    return "over" if dst == INV_SRC_ALPHA else "add"


def triangles(d):
    # Primitive types: 4 list, 5 fan, 6 strip (the rest: taken as a list).
    elements = max(0, d["elements"] - 2) if d["prim"] in (5, 6) else d["elements"] // 3
    return max(1, elements * max(1, d["instances"]))


def analyse(draws, min_area):
    groups, kept, previous = [], {}, None
    total = sum(max(0, d["samples"]) for d in draws)
    for d in draws:
        kind = mode(d)
        if kind in ("over", "add") and d["samples"] >= 0 and d["samples"] / triangles(d) < min_area:
            kind = "small triangles"
        samples = max(0, d["samples"])
        if kind in ("over", "add"):
            # A draw elsewhere in between (a hole in the numbering) ends the group too.
            if not groups or previous != d["number"] - 1:
                groups.append({"draws": 0, "samples": 0})
            groups[-1]["draws"] += 1
            groups[-1]["samples"] += samples
            previous = d["number"]
        else:
            count, sum_ = kept.get(kind, (0, 0))
            kept[kind] = (count + 1, sum_ + samples)
            previous = None
    return total, groups, kept


def estimate(total, groups, pass_ms, group_ms):
    """(gain of all groups that pay, those groups)."""
    good = []
    gain = 0.0
    for g in groups:
        one = pass_ms * g["samples"] / max(1, total) * 0.75 - group_ms
        if one > 0:
            good.append(g)
            gain += one
    return gain, good


def main():
    args = argparse.ArgumentParser()
    args.add_argument("census")
    args.add_argument("--pass-ms", type=float, required=True)
    args.add_argument("--group-ms", type=float, default=1.3)
    args.add_argument("--min-area", type=float, default=1000)
    args = args.parse_args()
    with open(args.census) as f:
        draws = parse(f)
    total, groups, kept = analyse(draws, args.min_area)
    print("%d draws into the scene colour, %.1f screens of samples" % (len(draws), total / (1920 * 1080)))
    eligible = sum(g["samples"] for g in groups)
    print("could go to half size: %d draws in %d runs, %.0f %% of the samples" %
          (sum(g["draws"] for g in groups), len(groups), 100 * eligible / max(1, total)))
    for g in sorted(groups, key=lambda g: -g["samples"])[:10]:
        print("  run of %d draws, %.0f %% of the samples" % (g["draws"], 100 * g["samples"] / max(1, total)))
    print("stays at full size:")
    for why, (count, samples) in sorted(kept.items(), key=lambda k: -k[1][1]):
        print("  %-28s %3d draws, %.0f %%" % (why, count, 100 * samples / max(1, total)))
    gain, good = estimate(total, groups, args.pass_ms, args.group_ms)
    print("estimated gain: %.1f ms from %d runs (%.2f ms assumed for each run's depth reduction and blend-up)" %
          (gain, len(good), args.group_ms))


if __name__ == "__main__":
    main()

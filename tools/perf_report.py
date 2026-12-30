#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""perf.log (the measuring mode, gpu/shim/bbport_perf.h) as ranked tables.

  tools/perf_report.py perf.log            all reports together (weighted by their sampled frames)
  tools/perf_report.py perf.log --last N   the last N reports
  tools/perf_report.py perf.log --dump     the last full report of one frame, in its order
"""
import argparse
import collections


def counts(text):
    if text == "-":
        return {}
    return {k: float(v) for k, v in (part.split("=") for part in text.split())}


def parse(lines):
    """The reports of a log: each a dict with 'window', 'seg', 'thread', 'extra', 'dump'."""
    reports = []
    for line in lines:
        fields = line.rstrip("\n").split("\t")
        kind = fields[0]
        try:
            if kind == "W":
                window = dict(part.split("=") for part in fields[1].split())
                reports.append({"window": {k: float(v) for k, v in window.items()},
                                "seg": [], "thread": [], "extra": [], "dump": []})
            elif not reports:
                continue
            elif kind == "S":
                reports[-1]["seg"].append((float(fields[1]), float(fields[2]),
                                           counts(fields[3]), fields[4]))
            elif kind == "T":
                reports[-1]["thread"].append((float(fields[1]), float(fields[2]), fields[3]))
            elif kind == "X":
                reports[-1]["extra"].append((float(fields[1]), fields[2]))
            elif kind == "D":
                reports[-1]["dump"].append((int(fields[1]), float(fields[2]),
                                            counts(fields[3]), fields[4]))
        except (ValueError, IndexError):
            continue  # a line cut short (the game was stopped while writing)
    return reports


def kb(c, name):
    return c.get(name, 0) / 1024.0


def row(ms, share, n, c, label):
    moved = f"{kb(c, 'load_b') / 1024:6.1f} {kb(c, 'store_b') / 1024:6.1f}"
    return (f"{ms:7.3f} {share:5.1f}% {n:6.1f} {c.get('draws', 0):6.0f} "
            f"{c.get('indices', 0) / 1000:6.0f} "
            f"{c.get('dispatches', 0):5.0f} {c.get('pipelines', 0):5.0f} "
            f"{c.get('barriers', 0):5.0f} {moved} "
            f"{(kb(c, 'copy_b') + kb(c, 'upload_b')) / 1024:6.1f}  {label}")


HEAD = ("     ms  share      n  draws kindex  disp  pipe  barr loadMB storMB copyMB  "
        "label")


def combine(reports, top):
    weight = sum(r["window"].get("sampled", 0) for r in reports) or 1
    frames = sum(r["window"].get("frames", 0) for r in reports) or 1
    seconds = sum(r["window"].get("window", 0) for r in reports) or 1
    segments = collections.defaultdict(lambda: [0.0, 0.0, collections.Counter()])
    for r in reports:
        w = r["window"].get("sampled", 0) / weight
        for ms, n, c, label in r["seg"]:
            total = segments[label]
            total[0] += ms * w
            total[1] += n * w
            for k, v in c.items():
                total[2][k] += v * w
    gpu = sum(v[0] for v in segments.values())
    idle = sum(v[0] for k, v in segments.items() if k.startswith("(between"))
    out = [f"{frames:.0f} frames in {seconds:.0f} s: {frames / seconds:.2f} fps, "
           f"worst p99 {max(r['window'].get('p99', 0) for r in reports):.1f} ms, "
           f"longest {max(r['window'].get('max', 0) for r in reports):.1f} ms",
           f"GPU {gpu - idle:.2f} ms a frame busy, {idle:.2f} ms between submissions "
           f"({weight:.0f} frames sampled)", "", HEAD]
    total = collections.Counter()
    for label, (ms, n, c) in segments.items():
        total.update(c)
    for label, (ms, n, c) in sorted(segments.items(), key=lambda i: -i[1][0])[:top]:
        out.append(row(ms, 100 * ms / gpu if gpu else 0, n, c, label))
    out.append("")
    out.append("per frame: " + ", ".join(
        f"{k} {v / 1048576:.1f} MB" if k.endswith("_b") else f"{k} {v:.0f}"
        for k, v in sorted(total.items())))
    threads = collections.defaultdict(lambda: [0.0, 0.0])
    extra = {}
    for r in reports:
        w = r["window"].get("frames", 0) / frames
        for run, wait, name in r["thread"]:
            threads[name][0] += run * w
            threads[name][1] += wait * w
        for ms, name in r["extra"]:
            extra[name] = ms  # the latest timing
    if threads:
        out += ["", "CPU ms a frame by thread (running, waiting for a core):"]
        for name, (run, wait) in sorted(threads.items(), key=lambda i: -i[1][0])[:top]:
            out.append(f"{run:7.2f} {wait:6.2f}  {name}")
    if extra:
        out += ["", "Draw thread, ms a frame by part of a draw (nested parts count twice):"]
        for name, ms in sorted(extra.items(), key=lambda i: -i[1]):
            out.append(f"{ms:7.3f}  {name}")
    return "\n".join(out)


def dump(reports):
    for r in reversed(reports):
        if r["dump"]:
            out = ["one frame in order:", HEAD]
            total = sum(ms for _, ms, _, _ in r["dump"])
            for _, ms, c, label in r["dump"]:
                out.append(row(ms, 100 * ms / total if total else 0, 1, c, label))
            out.append(f"{total:7.3f} ms in all")
            return "\n".join(out)
    return "no full report in the log (make the trigger file while the game runs)"


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("log")
    ap.add_argument("--last", type=int, default=0, help="only the last N reports")
    ap.add_argument("--top", type=int, default=30)
    ap.add_argument("--dump", action="store_true")
    args = ap.parse_args()
    with open(args.log, errors="replace") as f:
        reports = parse(f)
    if not reports:
        raise SystemExit("no reports in " + args.log)
    if args.last > 0:
        reports = reports[-args.last:]
    print(dump(reports) if args.dump else combine(reports, args.top))


if __name__ == "__main__":
    main()

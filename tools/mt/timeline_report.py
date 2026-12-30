#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Where the GPU waited for work and on whom, from a timeline.txt (gpu/shim/bbport_timeline.h).

  timeline_report.py timeline.txt [--lib out/build/gpu/libbbgpu.so] [--gaps 12]

The GPU's idle time is the stretch between the end of a submission and the next one's submit (GPU ends
are when a waiting thread woke: a fraction of a millisecond late). Each stretch is split by what the
threads were doing then."""
import argparse
import collections
import os
import subprocess
import sys

(GUEST_SUBMIT, SUBMIT_DONE, GUEST_WAIT_B, GUEST_WAIT_E, DECODE_B, DECODE_E, PIPE_TASK, VK_SUBMIT, GPU_DONE,
 RETIRED, DIDLE_B, DIDLE_E, LOCK_B, LOCK_E, FLIP_REQ, FLIP_DONE, LABEL_B, LABEL_E, PRESENT_B, PRESENT_E,
 RSLEEP_B, RSLEEP_E, DRAIN_B, DRAIN_E, FLUSH_REASON) = range(25)

SPANS = {"present wait": (PRESENT_B, PRESENT_E), "label wait": (LABEL_B, LABEL_E),
         "decoder idle": (DIDLE_B, DIDLE_E), "submit lock": (LOCK_B, LOCK_E),
         "previous frame wait": (GUEST_WAIT_B, GUEST_WAIT_E), "drain": (DRAIN_B, DRAIN_E),
         "recorder sleep": (RSLEEP_B, RSLEEP_E)}


def parse(lines):
    events = []
    for line in lines:
        part = line.split()
        if len(part) == 4 and part[0] != "0":
            events.append((int(part[0]), int(part[1]), int(part[2]), int(part[3])))
    events.sort()
    return events


def intervals(events, begin, end, first, last):
    """[from, to, arg] of a begin/end pair; one open at either edge runs to the edge."""
    out, opened, seen = [], [], False
    for ns, ev, arg, _ in events:
        if ev == begin:
            opened.append((ns, arg))
            seen = True
        elif ev == end:
            if opened:
                start, a = opened.pop()
                out.append((start, ns, a))
            elif not seen:
                out.append((first, ns, 0))
            seen = True
    out.extend((start, last, a) for start, a in opened)
    return out


def overlap(spans, a, b):
    return sum(max(0, min(b, e) - max(a, s)) for s, e, _ in spans)


def cause(open_now, flip_pending):
    """One name for a moment of GPU idleness, the thread holding the frame back first."""
    if "present wait" in open_now:
        return "flipping thread waits for the GPU (frames ahead)"
    if "label wait 1" in open_now:
        return "command stream waits for a flip label (present thread)"
    if "label wait" in open_now:
        return "command stream waits for a label"
    if "decoder idle" in open_now:
        late = " (a flip is waiting for the present thread)" if flip_pending else ""
        if "submit lock" in open_now:
            return "no command list: the game waits for the submit lock" + late
        if "previous frame wait" in open_now:
            return "no command list: the game waits for the previous frame" + late
        return "no command list: the game is building or waiting on its own" + late
    return "translating (command and recording threads)"


def analyse(events):
    first, last = events[0][0], events[-1][0]
    spans = {name: intervals(events, b, e, first, last) for name, (b, e) in SPANS.items()}
    submits, done = {}, {}
    for ns, ev, arg, _ in events:
        if ev == VK_SUBMIT:
            submits[arg] = ns
        elif ev == GPU_DONE:
            done[arg] = ns
    gaps = []
    for tick in sorted(submits):
        previous = done.get(tick - 1)
        if previous is not None and submits[tick] > previous:
            gaps.append((previous, submits[tick], tick))
    flips, pending = [], collections.deque()
    for ns, ev, arg, _ in events:
        if ev == FLIP_REQ:
            pending.append(ns)
        elif ev == FLIP_DONE and pending:
            flips.append((pending.popleft(), ns, arg))
    by_cause = collections.Counter()
    detail = []
    for a, b, tick in gaps:
        cuts = {a, b}
        for name, list_ in spans.items():
            for s, e, _ in list_:
                cuts.update(t for t in (s, e) if a < t < b)
        for s, e, _ in flips:
            cuts.update(t for t in (s, e) if a < t < b)
        parts = collections.Counter()
        cuts = sorted(cuts)
        for x, y in zip(cuts, cuts[1:]):
            mid = (x + y) // 2
            open_now = set()
            for name, list_ in spans.items():
                for s, e, arg in list_:
                    if s <= mid < e:
                        open_now.add(name)
                        if name == "label wait" and arg == 1:
                            open_now.add("label wait 1")
            flip_pending = any(s <= mid < e for s, e, _ in flips)
            parts[cause(open_now, flip_pending)] += y - x
        by_cause.update(parts)
        detail.append((b - a, tick, parts))
    frames = [ns for ns, ev, _, _ in events if ev == SUBMIT_DONE]
    return {"first": first, "last": last, "spans": spans, "submits": submits, "done": done, "gaps": gaps,
            "by_cause": by_cause, "detail": detail, "flips": flips, "frames": frames}


def reasons(events, lib):
    offsets = collections.Counter(arg2 for _, ev, _, arg2 in events if ev == FLUSH_REASON)
    names = {}
    tool = "/opt/homebrew/opt/llvm/bin/llvm-addr2line"
    if lib and offsets and os.path.exists(tool):
        for offset in offsets:
            out = subprocess.run([tool, "-e", lib, "-f", "-C", "-i", "0x%x" % (offset - 4)],
                                 capture_output=True, text=True).stdout.split("\n")
            if len(out) > 1:
                names[offset] = "%s %s" % (out[0].split("(")[0], os.path.basename(out[1]))
    return [(names.get(o, "lib+0x%x" % o), n) for o, n in offsets.most_common()]


def report(events, lib=None, worst=12, out=sys.stdout):
    r = analyse(events)
    frames = max(1, len(r["frames"]) - 1)
    length = (r["last"] - r["first"]) / 1e6
    period = (r["frames"][-1] - r["frames"][0]) / 1e6 / frames if len(r["frames"]) > 1 else 0
    idle = sum(b - a for a, b, _ in r["gaps"]) / 1e6
    print("%.0f ms recorded, %d frames of %.2f ms, %.1f submissions a frame" %
          (length, frames, period, len(r["submits"]) / frames), file=out)
    print("GPU idle: %.2f ms a frame" % (idle / frames), file=out)
    for name, ns in r["by_cause"].most_common():
        print("  %6.2f ms  %s" % (ns / 1e6 / frames, name), file=out)
    print("Waits, ms a frame (whether or not the GPU was idle):", file=out)
    for name, list_ in r["spans"].items():
        if list_:
            print("  %6.2f ms  %s (%.1f times)" %
                  (sum(e - s for s, e, _ in list_) / 1e6 / frames, name, len(list_) / frames), file=out)
    if r["flips"]:
        took = sorted((e - s) / 1e6 for s, e, _ in r["flips"])
        print("Flips: asked to taken, median %.2f ms, longest %.2f ms" % (took[len(took) // 2], took[-1]),
              file=out)
    ends = sorted(r["done"])
    lag = sorted((r["done"][t] - r["submits"][t]) / 1e6 for t in ends if t in r["submits"])
    if lag:
        print("Submission to GPU end: median %.2f ms" % lag[len(lag) // 2], file=out)
    why = reasons(events, lib)
    if why:
        print("Submissions asked for by (a frame):", file=out)
        for name, count in why[:8]:
            print("  %5.2f  %s" % (count / frames, name), file=out)
    print("Longest GPU gaps (ms, tick, split):", file=out)
    for length_, tick, parts in sorted(r["detail"], key=lambda d: -d[0])[:worst]:
        print("  %6.2f  %d  %s" % (length_ / 1e6, tick, "; ".join(
            "%.2f %s" % (ns / 1e6, name) for name, ns in parts.most_common(3))), file=out)
    return r


def main():
    args = argparse.ArgumentParser()
    args.add_argument("timeline")
    args.add_argument("--lib")
    args.add_argument("--gaps", type=int, default=12)
    args = args.parse_args()
    with open(args.timeline) as f:
        events = parse(f)
    if not events:
        sys.exit("no events")
    report(events, args.lib, args.gaps)


if __name__ == "__main__":
    main()

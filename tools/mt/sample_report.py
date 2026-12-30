#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Names the stacks of a sample.txt (gpu/shim/bbport_sample.h).

  sample_report.py sample.txt [--build out/build] [--top 30] [--thread DrawRec]

Symbols come from the unstripped libraries under --build, found by file name; they must be the build that ran.
For each thread: its CPU time, the functions the samples were in (self, inlined functions counted apart),
the functions on the stack (inclusive) and the source lines."""
import argparse
import collections
import os
import shutil
import subprocess


def parse(lines):
    modules, threads = {}, []
    for line in lines:
        part = line.rstrip("\n").split("\t")
        if part[0] == "M":
            modules[part[1]] = part[2]
        elif part[0] == "T":
            threads.append({"name": part[1], "samples": int(part[2]), "cpu_ms": float(part[3]), "stacks": []})
        elif part[0] == "C":
            threads[-1]["cpus"] = part[1]
        elif part[0] == "S":
            threads[-1]["stacks"].append((int(part[1]), part[2].split(" ")))
    return modules, threads


def symbolize(frames, modules, build, tool):
    """frame -> [(function, file:line), ...], innermost inlined function first."""
    files = {}
    for root, _, names in os.walk(build):
        for name in names:
            if name.startswith("lib") and ".so" in name or name == "bb-probe":
                if not name.startswith("._"):
                    files.setdefault(name, os.path.join(root, name))
    by_module = collections.defaultdict(list)
    for frame in frames:
        by_module[frame.split(":")[0]].append(frame)
    named = {}
    for module, group in by_module.items():
        path = modules.get(module, "?")
        base = os.path.basename(path)
        if base in files and tool:
            out = subprocess.run([tool, "-e", files[base], "-f", "-C", "-i", "-a"],
                                 input="".join("0x%s\n" % f.split(":")[1] for f in group),
                                 capture_output=True, text=True, check=True).stdout.split("\n")
            current, i, result = None, 0, []
            while i < len(out):
                if out[i].startswith("0x"):
                    result.append([])
                    i += 1
                elif out[i]:
                    result[-1].append((out[i], out[i + 1]))
                    i += 2
                else:
                    i += 1
            for frame, chain in zip(group, result):
                named[frame] = [(base + "+" + frame.split(":")[1] if fn == "??" else fn, at) for fn, at in chain]
        else:
            for frame in group:
                named[frame] = [(base + "+" + frame.split(":")[1], "?")]
    return named


def report(modules, threads, named, top):
    for thread in threads:
        total = max(1, sum(count for count, _ in thread["stacks"]))
        own, inclusive, lines = collections.Counter(), collections.Counter(), collections.Counter()
        for count, stack in thread["stacks"]:
            chains = [named[f] for f in stack]
            own[chains[0][0][0]] += count
            lines["%s  %s" % (chains[0][0][1].split("/")[-1], chains[0][0][0][:70])] += count
            for function in {fn for chain in chains for fn, _ in chain}:
                inclusive[function] += count
        print("== %s: %d samples, %.0f ms CPU" % (thread["name"], total, thread["cpu_ms"]))
        if thread.get("cpus"):
            print("samples by CPU: " + thread["cpus"])
        for title, counter in (("self", own), ("inclusive", inclusive), ("lines", lines)):
            print("-- " + title)
            for name, count in counter.most_common(top):
                print("%5.1f%%  %s" % (100.0 * count / total, name[:150]))


def main():
    args = argparse.ArgumentParser()
    args.add_argument("sample")
    args.add_argument("--build", default="out/build")
    args.add_argument("--top", type=int, default=30)
    args.add_argument("--thread", default="")
    args = args.parse_args()
    with open(args.sample, errors="replace") as f:
        modules, threads = parse(f)
    threads = [t for t in threads if args.thread in t["name"]]
    tool = next((t for t in ("/opt/homebrew/opt/llvm/bin/llvm-addr2line", shutil.which("llvm-addr2line"))
                 if t and os.path.exists(t)), None)
    frames = {f for t in threads for _, stack in t["stacks"] for f in stack}
    report(modules, threads, symbolize(frames, modules, args.build, tool), args.top)


if __name__ == "__main__":
    main()

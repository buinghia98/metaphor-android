#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""What a live setting costs the processor, on the running game (docs/mt/cpu-power.md).

  tools/mt/cpu_power.py [options] NAME[:KEY=VALUE[,KEY=VALUE...]] ...
  tools/mt/cpu_power.py now reuse:submit_reuse=1 now reuse          about a minute
  tools/mt/cpu_power.py now nohint:cpu_hint=off now nohint

Each NAME is measured in the order given; a name given again needs no keys again, one that never had any is the game as it
is. Leave the figure standing still. Changes nothing but keys of metaphor/graphics.state, which are put back at the end, also
when it is interrupted (not when it is killed with -9), and which must show up in the game's log, else it stops. A run
during which a cluster's ceiling was below its top clock is marked THROTTLED and left out of the averages.

  --seconds N   measured for each (8)     --settle N  before that (5.5: a window of perf.log is 5 s)
  --battery     watts from the battery's own meter; only with the charger unplugged (adb over the network), else refused.
                That is the only honest meter here: plugged in, the charger's current hardly moves. Use --seconds 30.
  --save FILE   everything as JSON
ADB (adb), ADB_SERIAL, APP (com.ducvd89.metaphor), PROCESS (metaphor-game).
"""
import argparse
import base64
import json
import os
import re
import signal
import subprocess
import sys
import time

APP = os.environ.get("APP", "com.ducvd89.metaphor")
PROCESS = os.environ.get("PROCESS", "metaphor-game")
ROOT = os.environ.get("CPU_POWER_ROOT", "")  # the test's stand-in for /
BASE = "files/metaphor"
STATE, LOG, PERF = BASE + "/graphics.state", BASE + "/logs/android-game.log", BASE + "/user/perf.log"
IDLE = "(between submissions: GPU idle)"


class Stop(Exception):
    pass


class NotTaken(Stop):
    pass


def adb(command, timeout=60):
    line = [os.environ.get("ADB", "adb")]
    if os.environ.get("ADB_SERIAL"):
        line += ["-s", os.environ["ADB_SERIAL"]]
    done = subprocess.run(line + ["shell", command], stdin=subprocess.DEVNULL, capture_output=True, timeout=timeout)
    return done.stdout.decode(errors="replace").replace("\r", "")


def app(command, timeout=60):
    """As the app itself, in its folder. `command` must hold no single quote."""
    assert "'" not in command
    return adb(f"run-as {APP} sh -c '{command}'", timeout)


# ---- graphics.state ----
def parse(text):
    """The file's keys in their order; None unless it is wholly written."""
    out = {}
    for line in text.split("\n"):
        if line == "end=1":
            return out
        key, eq, value = line.partition("=")
        if eq and key:
            out[key] = value
    return None


def read_state():
    values = parse(app(f"cat {STATE}"))
    if not values:
        raise Stop("graphics.state cannot be read, or is not whole")
    return values


def write_state(values):
    text = "".join(f"{k}={v}\n" for k, v in values.items()) + "end=1\n"
    if len(text) >= 2048:
        raise Stop("graphics.state would be longer than the game reads (2048)")
    packed = base64.b64encode(text.encode()).decode()
    back = app(f"echo {packed} | base64 -d > {STATE}.t && mv {STATE}.t {STATE} && cat {STATE}")
    if back != text:
        raise Stop("graphics.state was not written")


def log_size():
    size = app(f"wc -c < {LOG}").strip()
    if not size.isdigit():
        raise Stop("the game's log cannot be read")
    return int(size)


def lines_for(before, after):
    """What the game says when these values change."""
    lines = [f"Live: {k}={v}" for k, v in after.items() if before.get(k) != v]
    return lines + [f"Live: {k}=(as started)" for k in before if k not in after]


def change(before, after, wait=6.0):
    """Writes `after` and waits until the game has said each change."""
    lines = lines_for(before, after)
    if not lines:
        return
    start = log_size()
    write_state(after)
    end = time.monotonic() + wait
    while True:
        said = app(f"tail -c +{start + 1} {LOG}").split("\n")
        missing = [l for l in lines if l not in said]
        if not missing:
            return
        if time.monotonic() > end:
            raise NotTaken("not taken by the game (no line in its log): " + ", ".join(missing))
        time.sleep(0.4)


def undone(now, ours, original):
    """`now` with our own keys put back. `ours`: each key we wrote with every value we gave it. What has another value by
    now was changed by the player in the menu meanwhile, and stays."""
    out = dict(now)
    for key, values in ours.items():
        if now.get(key) not in values:
            continue
        if key in original:
            out[key] = original[key]
        else:
            out.pop(key, None)
    return out


# ---- measuring ----
def snapshot(pid):
    return (
        'echo @up; cut -d" " -f1 $R/proc/uptime; '
        'for p in $R/sys/devices/system/cpu/cpufreq/policy*; do echo @policy ${p##*policy} $(cat $p/cpuinfo_max_freq); '
        'cat $p/stats/time_in_state; done; '
        f"echo @tasks; run-as {APP} sh -c '"
        f'for t in {ROOT}/proc/{pid}/task/*; do echo "${{t##*/}}|$(cat $t/comm)|$(sed "s/.*)//" $t/stat)|$(grep ctxt $t/status | cut -f2 | tr "\\n" " ")"; done'
        "' 2>/dev/null; "
        'echo @heat; for z in $R/sys/class/thermal/thermal_zone*; do echo $(cat $z/type 2>/dev/null) $(cat $z/temp 2>/dev/null); done; '
        'echo @cooling; for c in $R/sys/class/thermal/cooling_device*; do echo $(cat $c/type 2>/dev/null) $(cat $c/cur_state 2>/dev/null); done; '
        'echo @status; dumpsys thermalservice 2>/dev/null | grep -m1 "Thermal Status"; ')


def measure(pid, seconds, battery):
    meter = "$(cat $R/sys/class/power_supply/battery/current_now) $(cat $R/sys/class/power_supply/battery/voltage_now)" \
        if battery else "0 0"
    perf_from = app(f"wc -c < {PERF}").strip()
    text = adb(f"R={ROOT}; echo @@a; {snapshot(pid)} echo @@m; i=0; while [ $i -lt {round(seconds * 2)} ]; do "
               f"echo \"$(cat $R/sys/class/kgsl/kgsl-3d0/gpu_busy_percentage 2>/dev/null | tr -d \" %\")|{meter}|"
               f"$(for p in $R/sys/devices/system/cpu/cpufreq/policy*; do cat $p/scaling_max_freq 2>/dev/null || echo 0; done | tr \"\\n\" \" \")\"; "
               f"i=$((i+1)); sleep 0.5; done; echo @@b; {snapshot(pid)}", timeout=seconds + 60)
    log = app(f"tail -c +{int(perf_from or 0) + 1} {PERF}") if perf_from.isdigit() else ""
    parts = dict(re.findall(r"@@(\w)\n(.*?)(?=@@|\Z)", text, re.S))
    if set(parts) != {"a", "m", "b"}:
        raise Stop("the device did not answer in full")
    return evaluate(read_snapshot(parts["a"]), parts["m"], read_snapshot(parts["b"]), log)


def read_snapshot(text):
    s = {"clocks": {}, "top": {}, "tasks": {}, "heat": {}, "cooling": {}, "status": None, "up": 0.0}
    section, policy = "", ""
    for line in text.split("\n"):
        if line.startswith("@"):
            section, *rest = line[1:].split()
            if section == "policy":
                policy = rest[0]
                s["top"][policy] = int(rest[1])
                s["clocks"][policy] = {}
        elif not line.strip():
            continue
        elif section == "up":
            s["up"] = float(line)
        elif section == "policy":
            khz, ticks = line.split()
            s["clocks"][policy][int(khz)] = int(ticks)
        elif section == "tasks" and line.count("|") == 3:
            tid, name, stat, switches = line.split("|")
            f = stat.split()
            if len(f) > 12:
                n = [int(x) for x in switches.split()] + [0, 0]
                s["tasks"][tid] = (name, int(f[11]), int(f[12]), int(f[7]), n[0])
        elif section in ("heat", "cooling"):
            name, _, value = line.rpartition(" ")
            if name and value.lstrip("-").isdigit():
                s[section][name] = max(int(value), s[section].get(name, -10**9))
        elif section == "status":
            found = re.search(r"(\d+)\s*$", line)
            s["status"] = int(found.group(1)) if found else None
    return s


def frames_of(log):
    """fps, the slowest hundredth, and what the chip worked a frame, from the windows written meanwhile."""
    windows = []
    for line in log.split("\n"):
        f = line.split("\t")
        if f[0] == "W" and len(f) > 1:
            windows.append({k: float(v) for k, v in (x.split("=") for x in f[1].split())} | {"idle": 0.0})
        elif f[0] == "S" and windows and len(f) > 2 and f[-1] == IDLE:
            windows[-1]["idle"] += float(f[1])
    if not windows:
        return None
    seconds = sum(w["window"] for w in windows)
    n = len(windows)
    return {"fps": sum(w["frames"] for w in windows) / seconds, "p99": sum(w["p99"] for w in windows) / n,
            "chip": sum(w["gpu"] - w["idle"] for w in windows) / n}


def evaluate(a, middle, b, log):
    r = {"seconds": b["up"] - a["up"], "clock": {}, "ceiling": {}, "why": []}
    for p in a["clocks"]:
        spent = {f: b["clocks"][p].get(f, 0) - t for f, t in a["clocks"][p].items()}
        total = sum(spent.values())
        r["clock"][p] = sum(f * t for f, t in spent.items()) / total / 1000 if total else 0.0
    busy, watts, ceilings = [], [], []
    for line in middle.strip().split("\n"):
        chip, meter, tops = line.split("|")
        if chip.isdigit():
            busy.append(int(chip))
        current, voltage = (int(x) for x in meter.split())
        watts.append(abs(current) * voltage / 1e12)
        ceilings.append([int(x) for x in tops.split()])
    for i, p in enumerate(a["top"]):
        # 0: the system does not let us read it (the Thor's small cores).
        r["ceiling"][p] = min((c[i] for c in ceilings if i < len(c)), default=0) / 1000
        if 0 < r["ceiling"][p] * 1000 < a["top"][p]:
            r["why"].append(f"cores from {p} held to {r['ceiling'][p]:.0f} of {a['top'][p] / 1000:.0f} MHz")
    r["busy"] = sum(busy) / len(busy) if busy else None
    r["watts"] = sum(watts) / len(watts)
    r["status"] = b["status"]
    r["cooling"] = {k: v for k, v in b["cooling"].items() if v > 0 and re.search("cpu|gpu|ddr|kgsl", k, re.I)}
    hot = lambda s, what: max((v for k, v in s["heat"].items() if k.startswith(what) and 0 < v < 200000), default=0) / 1000
    r["heat"] = {w: (hot(a, w), hot(b, w)) for w in ("cpu", "gpuss", "battery")}
    r.update(frames_of(log) or {"fps": 0.0, "p99": 0.0, "chip": 0.0})
    if not r["fps"]:
        r["why"].append("no window in perf.log")
    threads = {}
    for tid, (name, user, kernel, faults, waits) in b["tasks"].items():
        old = a["tasks"].get(tid)
        if not old or old[0] != name:
            continue
        t = threads.setdefault(re.sub(r"_?\d+$", "*", name), [0.0, 0.0, 0.0, 0.0])
        # Ticks of 10 ms: ms a second, then a frame below.
        for i, d in enumerate(((user - old[1] + kernel - old[2]) * 10, (kernel - old[2]) * 10, faults - old[3], waits - old[4])):
            t[i] += d / r["seconds"] if r["seconds"] else 0.0
    r["threads"] = threads
    r["cpu"] = sum(t[0] for t in threads.values()) / 10  # % of a core
    r["kernel"] = sum(t[1] for t in threads.values()) / 10
    if not threads:
        r["why"].append("the threads cannot be read")
    return r


def show(name, r):
    fps = r["fps"] or 1.0
    print(f"\n{name}: " + ("THROTTLED or not usable, left out: " + "; ".join(r["why"]) if r["why"] else "ok"))
    print(f"  {r['fps']:.1f} fps, slowest hundredth {r['p99']:.1f} ms; the chip works {r['chip']:.1f} ms a frame"
          + (f", busy {r['busy']:.0f} %" if r["busy"] is not None else "")
          + (f"; battery {r['watts']:.2f} W" if r["watts"] else ""))
    print("  average clock " + ", ".join(f"cores from {p} {c:.0f} MHz (ceiling {'%.0f' % r['ceiling'][p] if r['ceiling'][p] else 'unknown'})" for p, c in r["clock"].items()))
    print("  heat before and after: " + ", ".join(f"{k} {x:.0f} {y:.0f} C" for k, (x, y) in r["heat"].items())
          + f"; Android's thermal status {r['status']}; cooling at work: "
          + (", ".join(f"{k} {v}" for k, v in sorted(r["cooling"].items())) or "none seen"))
    print(f"  processor {r['cpu']:.0f} % of a core, {r['kernel']:.0f} % of it in the kernel; ms a frame (kernel), waits a frame, faults a second:")
    for thread, t in sorted(r["threads"].items(), key=lambda x: -x[1][0])[:10]:
        print(f"    {thread:16} {t[0] / fps:6.2f} ({t[1] / fps:5.2f}) {t[3] / fps:7.1f} {t[2]:8.0f}")


def summary(results, battery):
    order = list(dict.fromkeys(name for name, _ in results))
    print("\nAverages of the runs that count:")
    print(f"  {'':12} runs   fps    p99  chip ms  cpu %  kernel %  cpu ms/frame" + ("   watt" if battery else "") + "   MHz of each cluster")
    for name in order:
        good = [r for n, r in results if n == name and not r["why"]]
        if not good:
            print(f"  {name:12}    0   nothing to compare")
            continue
        m = lambda get: sum(get(r) for r in good) / len(good)
        print(f"  {name:12} {len(good):4} {m(lambda r: r['fps']):5.1f} {m(lambda r: r['p99']):6.1f} {m(lambda r: r['chip']):8.1f} "
              f"{m(lambda r: r['cpu']):6.0f} {m(lambda r: r['kernel']):9.0f} {m(lambda r: r['cpu'] * 10 / r['fps']):13.1f}"
              + (f" {m(lambda r: r['watts']):6.2f}" if battery else "")
              + "   " + " ".join(f"{m(lambda r: r['clock'][p]):.0f}" for p in good[0]["clock"]))
    if not battery:
        print("  Clocks and processor time only: power is not measured (see --battery).")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("runs", nargs="+", metavar="NAME[:KEY=VALUE,...]")
    parser.add_argument("--seconds", type=float, default=8)
    parser.add_argument("--settle", type=float, default=5.5)
    parser.add_argument("--battery", action="store_true")
    parser.add_argument("--save")
    o = parser.parse_args()
    keys, runs = {}, []
    for run in o.runs:
        name, colon, given = run.partition(":")
        if colon:
            pairs = [p.partition("=") for p in given.split(",") if p]
            if any(not k or not eq for k, eq, _ in pairs):
                parser.error(f"not KEY=VALUE: {given}")
            keys[name] = {k: v for k, _, v in pairs}
        runs.append(name)

    def stop(number, frame):
        raise Stop("interrupted")
    for s in (signal.SIGINT, signal.SIGTERM, signal.SIGHUP):
        signal.signal(s, stop)

    results, original, wrote, ours, failed = [], None, None, {}, 0
    try:
        pid = adb(f"pidof {PROCESS}").split()
        if not pid:
            raise Stop("the game is not running")
        if o.battery and re.search(r"(AC|USB|Wireless|Dock) powered: true", adb("dumpsys battery")):
            raise Stop("--battery: the charger is plugged in, the battery's meter says nothing then")
        original = wrote = read_state()
        for name in runs:
            wanted = {**original, **keys.get(name, {})}
            if read_state() != wrote:
                raise Stop("the settings were changed from elsewhere meanwhile")
            last, wrote = wrote, wanted
            for key in wanted:
                if wanted[key] != original.get(key):
                    ours.setdefault(key, set()).add(wanted[key])
            change(last, wanted)
            time.sleep(o.settle)
            result = measure(pid[0], o.seconds, o.battery)
            results.append((name, result))
            show(name, result)
            sys.stdout.flush()
    except (Stop, subprocess.TimeoutExpired, OSError) as e:
        print(f"cpu_power: {e}", file=sys.stderr)
        failed = 1
    finally:
        for s in (signal.SIGINT, signal.SIGTERM, signal.SIGHUP):
            signal.signal(s, signal.SIG_IGN)
        if ours:
            for attempt in range(3):
                try:
                    now = read_state()
                    change(now, undone(now, ours, original))
                    print("The settings are as before.")
                    break
                except NotTaken as e:
                    print(f"cpu_power: put back in the file, but {e}", file=sys.stderr)
                    failed = 1
                    break
                except (Stop, subprocess.TimeoutExpired, OSError) as e:
                    print(f"cpu_power: putting the settings back: {e}", file=sys.stderr)
                    time.sleep(1)
            else:
                print("cpu_power: NOT PUT BACK. By hand in graphics.state: " + ", ".join(
                    f"{k}={original[k]}" if k in original else f"without {k}" for k in ours), file=sys.stderr)
                failed = 1
    if results:
        summary(results, o.battery)
        if o.save:
            with open(o.save, "w") as f:
                json.dump(results, f, indent=1)
    return failed


if __name__ == "__main__":
    sys.exit(main())

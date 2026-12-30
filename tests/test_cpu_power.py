#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""tools/mt/cpu_power.py against a stand-in for the device: its shell commands run for real over a made-up /proc and /sys, and
a small "game" follows graphics.state as bbport_live.h does, writes its log and perf.log and uses processor time."""
import json
import os
import pathlib
import shutil
import signal
import subprocess
import sys
import tempfile
import threading
import time
import unittest

TOOL = pathlib.Path(__file__).resolve().parent.parent / "tools/mt/cpu_power.py"
sys.path.insert(0, str(TOOL.parent))
import cpu_power  # noqa: E402

START = {"show_fps": "0", "fps_limit": "60", "thor_cpus": ""}
POLICIES = {0: 2016000, 3: 2803200, 7: 3187200}


def text(values):
    return "".join(f"{k}={v}\n" for k, v in values.items()) + "end=1\n"


class Device:
    def __init__(self, deaf=(), ceiling=None, plugged=True):
        # A path without a space, as the device's have none.
        self.dir = pathlib.Path(tempfile.mkdtemp(dir="/private/tmp" if sys.platform == "darwin" else None))
        self.root, self.home = self.dir / "root", self.dir / "app"
        self.deaf, self.ticks, self.t = set(deaf), 0, 0.0
        for d in ("files/metaphor/logs", "files/metaphor/user"):
            (self.home / d).mkdir(parents=True)
        self.state = self.home / cpu_power.STATE
        self.log, self.perf = self.home / cpu_power.LOG, self.home / cpu_power.PERF
        self.state.write_text(text(START))
        self.log.write_text("Placement: drawing on cores 7\n")
        self.perf.write_text("# bbperf 1\n")
        for n, top in POLICIES.items():
            self.put(f"sys/devices/system/cpu/cpufreq/policy{n}/cpuinfo_max_freq", top)
            self.put(f"sys/devices/system/cpu/cpufreq/policy{n}/scaling_max_freq", (ceiling or {}).get(n, top))
        self.put("sys/class/kgsl/kgsl-3d0/gpu_busy_percentage", "98 %")
        self.put("sys/class/thermal/thermal_zone0/type", "cpu-1-0")
        self.put("sys/class/thermal/thermal_zone0/temp", 81000)
        self.put("sys/class/thermal/cooling_device0/type", "thermal-cpufreq-3")
        self.put("sys/class/thermal/cooling_device0/cur_state", 0)
        self.put("sys/class/power_supply/battery/current_now", -2000000)
        self.put("sys/class/power_supply/battery/voltage_now", 4000000)
        for tid, name in ((77, "metaphor-game"), (78, "bb:DrawRec"), (79, "job_update_0"), (80, "job_update_1")):
            self.put(f"proc/77/task/{tid}/comm", name)
        self.use()
        stubs = self.dir / "bin"
        stubs.mkdir()
        self.script(stubs / "run-as", f'shift; cd "{self.home}" && exec "$@"')
        self.script(stubs / "pidof", "echo 77")
        self.script(stubs / "dumpsys", 'case $1 in battery) echo "  USB powered: %s";; *) echo "Thermal Status: 1";; esac'
                    % ("true" if plugged else "false"))
        self.script(self.dir / "adb", f'shift; PATH="{stubs}:$PATH" exec sh -c "$1"')
        self.running = True
        self.game = threading.Thread(target=self.play)
        self.game.start()

    def script(self, path, body):
        path.write_text("#!/bin/sh\n" + body + "\n")
        path.chmod(0o755)

    def put(self, path, value):
        file = self.root / path
        file.parent.mkdir(parents=True, exist_ok=True)
        part = file.with_suffix(".part")
        part.write_text(f"{value}\n")
        part.replace(file)

    def use(self, saving=False):
        """A tenth of a second of play: 4 frames."""
        self.ticks += 1
        self.t += 0.1
        self.put("proc/uptime", f"{self.t:.2f} 0.00")
        for n, top in POLICIES.items():
            self.put(f"sys/devices/system/cpu/cpufreq/policy{n}/stats/time_in_state",
                     f"600000 {self.ticks * 5}\n{top} {self.ticks * 5}")
        for tid, user in ((77, 5), (78, 4 if saving else 8), (79, 2), (80, 1)):
            head = f"{tid} (a name) (x) S 1 1 0 0 -1 0"
            self.put(f"proc/77/task/{tid}/stat", f"{head} {self.ticks * 100} 0 0 0 {self.ticks * user} {self.ticks} 0 0 20 0")
            self.put(f"proc/77/task/{tid}/status", f"voluntary_ctxt_switches:\t{self.ticks * 40}\nnonvoluntary_ctxt_switches:\t3")

    def play(self):
        holds, last = dict(START), None
        windows = 0
        while self.running:
            time.sleep(0.1)
            now = cpu_power.parse(self.state.read_text())
            if now and now == last:
                with self.log.open("a") as log:
                    for key in {**holds, **now}:
                        if now.get(key) != holds.get(key) and key not in self.deaf:
                            log.write(f"Live: {key}={now.get(key, '(as started)')}\n")
                holds = now
            last = now
            self.use(saving=holds.get("submit_reuse") == "1")
            windows += 1
            if windows % 5 == 0:
                with self.perf.open("a") as perf:
                    perf.write("W\tt=1.0 window=0.50 frames=20 sampled=2 fps=40.00 p50=25.00 p99=30.00 max=31.00 gpu=25.00\n"
                               "S\t20.0000\t9.00\tdraws=1\ta pass\n"
                               f"S\t3.0000\t5.00\tdraws=0\t{cpu_power.IDLE}\nT\t25.0\t1.0\tbb:DrawRec\n")

    def command(self, *arguments):
        return [sys.executable, str(TOOL), "--seconds", "1.5", "--settle", "0.6", *arguments]

    @property
    def env(self):
        return {**os.environ, "ADB": str(self.dir / "adb"), "CPU_POWER_ROOT": str(self.root)}

    def run(self, *arguments):
        return subprocess.run(self.command(*arguments), env=self.env, capture_output=True, text=True, timeout=120)

    def close(self):
        self.running = False
        self.game.join()
        shutil.rmtree(self.dir)


class CpuPower(unittest.TestCase):
    def device(self, **how):
        d = Device(**how)
        self.addCleanup(d.close)
        return d

    def test_measures_and_puts_back(self):
        d = self.device()
        out = d.dir / "out.json"
        done = d.run("--save", str(out), "now", "reuse:submit_reuse=1,fps_limit=40", "now", "reuse")
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
        self.assertEqual(d.state.read_text(), text(START))
        self.assertFalse((d.home / (cpu_power.STATE + ".t")).exists())
        self.assertIn("The settings are as before.", done.stdout)
        runs = json.loads(out.read_text())
        self.assertEqual([n for n, _ in runs], ["now", "reuse", "now", "reuse"])
        now, reuse = runs[0][1], runs[1][1]
        self.assertEqual(now["why"], [])
        self.assertAlmostEqual(now["fps"], 40)
        self.assertAlmostEqual(now["chip"], 22)  # without the 3 ms the chip had nothing to do
        self.assertAlmostEqual(now["clock"]["3"], (600 + 2803.2) / 2)
        self.assertEqual(now["busy"], 98)
        # 8 + 1 ticks of 10 ms in each tenth of a second are 900 ms a second; 4 + 1 with the saving.
        self.assertAlmostEqual(now["threads"]["bb:DrawRec"][0], 900, delta=140)
        self.assertAlmostEqual(reuse["threads"]["bb:DrawRec"][0], 500, delta=140)
        self.assertAlmostEqual(now["threads"]["bb:DrawRec"][1], 100, delta=20)
        self.assertAlmostEqual(now["threads"]["bb:DrawRec"][2], 1000, delta=150)  # page faults a second
        self.assertAlmostEqual(now["threads"]["job_update*"][0], 500, delta=90)  # both together
        self.assertAlmostEqual(now["cpu"], (600 + 900 + 500) / 10, delta=32)
        self.assertIn("power is not measured", done.stdout)
        self.assertRegex(done.stdout, r"(?m)^  reuse +2 +40\.0")

    def test_key_that_never_arrives(self):
        d = self.device(deaf=["wake_batch_us"])
        done = d.run("nap:wake_batch_us=5000,submit_reuse=1")
        self.assertEqual(done.returncode, 1)
        self.assertIn("not taken by the game (no line in its log): Live: wake_batch_us=5000", done.stderr)
        self.assertNotIn("nap:", done.stdout)
        self.assertEqual(d.state.read_text(), text(START))

    def test_interrupted(self):
        for number in (signal.SIGINT, signal.SIGTERM):
            d = self.device()
            tool = subprocess.Popen(d.command("--seconds", "30", "x:submit_reuse=1"), env=d.env, stdout=subprocess.PIPE,
                                    stderr=subprocess.PIPE, text=True)
            for _ in range(100):
                if "submit_reuse" in d.state.read_text():
                    break
                time.sleep(0.1)
            time.sleep(1.5)
            tool.send_signal(number)
            out, err = tool.communicate(timeout=60)
            self.assertEqual(tool.returncode, 1)
            self.assertIn("interrupted", err)
            self.assertEqual(d.state.read_text(), text(START), out + err)

    def test_changed_from_elsewhere(self):
        d = self.device()
        tool = subprocess.Popen(d.command("--seconds", "3", "x:submit_reuse=1", "y"), env=d.env, stdout=subprocess.PIPE,
                                stderr=subprocess.PIPE, text=True)
        for _ in range(100):
            if "submit_reuse" in d.state.read_text():
                break
            time.sleep(0.1)
        time.sleep(1.5)
        d.state.write_text(text({**START, "fps_limit": "30", "submit_reuse": "1"}))
        out, err = tool.communicate(timeout=60)
        self.assertEqual(tool.returncode, 1)
        self.assertIn("changed from elsewhere", err)
        self.assertEqual(d.state.read_text(), text({**START, "fps_limit": "30"}))

    def test_throttled_run_is_left_out(self):
        d = self.device(ceiling={3: 1056000})
        done = d.run("now")
        self.assertEqual(done.returncode, 0, done.stderr)
        self.assertIn("THROTTLED", done.stdout)
        self.assertIn("cores from 3 held to 1056 of 2803 MHz", done.stdout)
        self.assertIn("nothing to compare", done.stdout)

    def test_battery(self):
        done = self.device().run("--battery", "now")
        self.assertEqual(done.returncode, 1)
        self.assertIn("the charger is plugged in", done.stderr)
        done = self.device(plugged=False).run("--battery", "now")
        self.assertEqual(done.returncode, 0, done.stderr)
        self.assertIn("battery 8.00 W", done.stdout)

    def test_undone(self):
        original = {"a": "1", "b": "2"}
        ours = {"a": {"5", "6"}, "n": {"1"}}
        self.assertEqual(cpu_power.undone({"a": "5", "b": "3", "n": "1"}, ours, original), {"a": "1", "b": "3"})
        self.assertEqual(cpu_power.undone({"a": "9", "b": "2", "n": "0"}, ours, original), {"a": "9", "b": "2", "n": "0"})
        self.assertIsNone(cpu_power.parse("a=1\n"))


if __name__ == "__main__":
    unittest.main()

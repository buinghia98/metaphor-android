#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Run the game process over adb shell for a given time and fetch its log. See docs/mt/build.md.
#   [MT_GAME_DIR=<folder on the device>] [MT_ENV="NAME=value ..."] tools/mt/run-on-device.sh <seconds>
# MT_GAME_DIR: the game as the process sees it (/app0); without it only the executable, the modules and
# param.sfo are there. TU_DEBUG=sysmem as in the app (run-metaphor.sh); MT_ENV="TU_DEBUG=" for tiles. Several devices: choose with ANDROID_SERIAL. The serial is never printed.
set -euo pipefail
cd -- "$(dirname -- "$0")/../.."
root=$PWD
seconds=${1:-}
[[ $seconds =~ ^[1-9][0-9]*$ ]] || { echo "usage: $0 <seconds>" >&2; exit 2; }
dir=/data/local/tmp/mtaot
game=${MT_GAME_DIR:-$dir/game}
[[ $game != *\'* ]] || { echo "MT_GAME_DIR must not contain a quote" >&2; exit 2; }
dev=$root/out/device
[[ -f $dev/bin/bb-probe && -f $dev/lib/libmtaot.so ]] || { echo "out/device is incomplete: run tools/mt/build.sh" >&2; exit 1; }
adb=${ADB:-$(command -v adb || echo "$root/.local-deps/bb-android/sdk/platform-tools/adb")}
# adb's own messages can name the device: serials are replaced before anything is shown.
hide() { sed -E -e "s/(device|emulator) '[^']*'/\1 <hidden>/g" ${ANDROID_SERIAL:+-e "s/${ANDROID_SERIAL//\//\\/}/<hidden>/g"}; }
run_adb() { "$adb" "$@" 2>&1 | hide; }
"$adb" get-state >/dev/null 2>&1 || { echo "No single ready device (set ANDROID_SERIAL if there are several)" >&2; exit 1; }

echo "== copying changed files to $dir"
find "$dev" -name '._*' -delete # AppleDouble files of the external drive
run_adb shell "mkdir -p $dir/bin $dir/lib $dir/data $dir/game $dir/user $dir/logs" >/dev/null
for part in bin lib data game; do run_adb push --sync "$dev/$part/." "$dir/$part/" | tail -n 1; done
run_adb shell "chmod 755 $dir/bin/bb-probe" >/dev/null

echo "== running for at most $seconds s"
# --timeout: the process's own watchdog, which writes all threads' stacks to the log. timeout: the backstop.
status=0
"$adb" shell "cd $dir && rm -f logs/run.log logs/aot-misses.log && \
env LD_LIBRARY_PATH=$dir/lib BB_AOT=$dir/lib/libmtaot.so BB_AOT_MISS_LOG=$dir/logs/aot-misses.log \
HOME=$dir/user TMPDIR=$dir/logs TU_DEBUG=sysmem ${MT_ENV:-} \
timeout -s KILL $((seconds + 20)) ./bin/bb-probe data/boot-linked.bin --content-profile data/content.bin \
--app0 '$game' --user $dir/user --timeout $seconds > logs/run.log 2>&1" 2>&1 | hide || status=$?

logs=$root/out/device-logs/$(date +%Y%m%d-%H%M%S)
mkdir -p "$logs"
run_adb pull "$dir/logs/run.log" "$logs/run.log" >/dev/null || true
run_adb pull "$dir/logs/aot-misses.log" "$logs/aot-misses.log" >/dev/null 2>&1 || true
echo "exit status $status (142: stopped by the time limit)"
echo "log: ${logs#"$root"/}/run.log"
[[ -f $logs/run.log ]] && tail -n 25 "$logs/run.log" | hide

#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# The measuring runs N1 to N3 of docs/mt/perf.md on the device, one call:
#   LAUNCH="zsh /path/lodrun.sh" tools/mt/perf_runs.sh OUTDIR [N1 N2 N3]      (default: all three)
# LAUNCH takes <name> [ENV=value...] and returns with the game standing in the district (it may pull logs itself).
# For each run: perf.dump and sample.go of an earlier run are removed first (a left perf.dump is answered at the title
# screen), the upscaler is set (PRESET, default GSR 2 performance), and the frame rate must be the district's
# (FPS_MIN to FPS_MAX, default 15 to 45; a title screen or a menu gives 60): else the run is named BAD and the script
# ends with 1. N1 also takes perf.dump and a sample, and keeps the libraries the sample's addresses belong to.
# ADB (adb), DEVICE_DIR (/data/local/tmp/mtaot), BUILD (out/build), SETTLE (30 s), PRESET ("3 0 6 0").
set -euo pipefail
cd -- "$(dirname -- "$0")/../.."
[[ $# -ge 1 && -n ${LAUNCH:-} ]] || { sed -n '3,11p' "$0" >&2; exit 2; }
out=$1; shift
runs=("$@"); [[ ${#runs[@]} -gt 0 ]] || runs=(N1 N2 N3)
adb=${ADB:-adb} dir=${DEVICE_DIR:-/data/local/tmp/mtaot} build=${BUILD:-out/build} settle=${SETTLE:-30}
preset=${PRESET:-3 0 6 0} fps_min=${FPS_MIN:-15} fps_max=${FPS_MAX:-45}
mkdir -p "$out"
bad=0
for name in "${runs[@]}"; do
    case $name in
        N1) env=(BB_SEMA_STATS=1 "BB_CPU_SAMPLE_THREADS=bb:DrawRec,job_update,job_render") ;;
        N2) env=(BB_SEMA_STATS=1 BB_FAST_SEMA=1 BB_JOB_BARRIER_SLEEP=1) ;;
        N3) env=(BB_SMAA_SKIP=1) ;;
        *) echo "perf_runs: no run $name (N1, N2, N3)" >&2; exit 2 ;;
    esac
    echo "== $name: ${env[*]}"
    run=$out/$name
    mkdir -p "$run"
    # The libraries of this build, before anything rebuilds them.
    for lib in "$build/gpu/libbbgpu.so" "$build/libbbcpu.so" "$build/cpu/libbbcpu.so" "$build/bb-probe"; do
        [[ -f $lib ]] && cp "$lib" "$run/"
    done
    "$adb" shell "rm -f $dir/user/perf.dump $dir/user/sample.go $dir/user/sample.txt"
    $LAUNCH "$name" "${env[@]}"
    "$adb" shell "echo '$preset' > $dir/user/preset.txt"
    sleep "$settle"
    if [[ $name == N1 ]]; then
        "$adb" shell "touch $dir/user/perf.dump"; sleep 8
        "$adb" shell "touch $dir/user/sample.go"; sleep 14
        "$adb" pull "$dir/user/sample.txt" "$run/sample.txt" >/dev/null || echo "perf_runs: $name: no sample.txt"
        "$adb" shell "rm -f $dir/user/perf.dump"
    fi
    "$adb" pull "$dir/user/perf.log" "$run/perf.log" >/dev/null
    "$adb" pull "$dir/logs/run.log" "$run/run.log" >/dev/null
    fps=$(awk -F'fps=' '/^W/{split($2,a,/[ \t]/); v=a[1]} END{print v}' "$run/perf.log")
    if [[ -z $fps ]] || ! awk -v f="$fps" -v lo="$fps_min" -v hi="$fps_max" 'BEGIN{exit !(f>=lo && f<=hi)}'; then
        echo "BAD: $name: fps=${fps:-none} is not the district's ($fps_min to $fps_max)" | tee "$run/BAD"
        bad=1
    else
        echo "$name: fps=$fps"
        rm -f "$run/BAD"
    fi
done
exit $bad

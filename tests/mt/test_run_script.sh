#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# The Metaphor app's launch script, run on the computer with stand-ins for bb-prepare and bb-probe: it must get to the start
# of the game with every variable set, and name the update, the frame limit and the upscaler as the runtime reads them.
set -euo pipefail
cd -- "$(dirname -- "$0")/../.."
work=$(mktemp -d)
trap 'rm -rf "${work:?}"' EXIT
files=$work/files base=$work/files/metaphor
mkdir -p "$base/bionic/bin" "$base/bionic/lib" "$base/aot" "$work/game" "$work/update"
: > "$work/update/eboot.bin"; : > "$base/aot/libmtaot.so"
cp tools/mt/app/metaphor.ini "$base/metaphor.default.ini"
printf '#!/bin/sh\necho "prepare $*"\n' > "$base/bionic/bin/bb-prepare"
printf '#!/bin/sh\nfor a; do printf "guide <%%s>\\n" "$a"; done; exit ${GUIDE_FAILS:-0}\n' > "$base/bionic/bin/bb-guide"
printf '#!/bin/sh\necho "probe $*"; env | grep "^BB_" | sort\n' > "$base/bionic/bin/metaphor-game"
chmod 755 "$base"/bionic/bin/*
sed 's|^export PATH=/system/bin$|:|' tools/mt/app/run-metaphor.sh > "$work/run.sh"
sh=${MT_SH:-/bin/sh}   # (the phone's shell, mksh, takes 10#... as macOS's does; Linux's dash does not)
"$sh" -c ': $((10#08))' 2>/dev/null || sh="$(command -v bash)"
out=$(env -i PATH=/usr/bin:/bin FXD_FILES="$files" BB_GAME_DIR="$work/game" BB_UPDATE_DIR="$work/update" BB_SCREEN_W=1920 BB_SCREEN_H=1080 \
    BB_SCREEN_HZ=120 BB_ADDCONT=/a:/b "$sh" "$work/run.sh" game 2>&1) || { echo "$out"; echo FAIL; exit 1; }
has() { grep -qF -- "$1" <<<"$out" || { echo "$out"; echo "FAIL: no '$1'"; exit 1; }; }
has "prepare $work/game $base/data $work/update"
has "--app0 $work/game"
has "BB_UPDATE_DIR=$work/update"
has "BB_ADDCONT=/a:/b"
has "BB_FPS_LIMIT=30"
has "BB_UPSCALER=off"
has "BB_AOT=$base/aot/libmtaot.so"
for v in "BB_IME_FILE=$base/ime.request" "BB_DIALOG_FILE=$base/dialog.request" "BB_PAD_FILE=$base/android-pad.state" BB_ANDROID_INPUT=1; do
    out2=$(env -i PATH=/usr/bin:/bin FXD_FILES="$files" BB_ANDROID_INPUT=1 BB_GAME_DIR="$work/game" BB_UPDATE_DIR="$work/update" "$sh" "$work/run.sh" game 2>&1)
    grep -qF -- "$v" <<<"$out2" || { echo "FAIL: no '$v'"; exit 1; }
done
# the guide: its files, paths with a space whole, the game's language; a failure or guide=0 does not keep the game from starting
has "BB_GUIDE_STATE_FILE=$base/guide.state"
for v in "guide <$base/guide/enemies.json>" "guide <$work/update>" "guide <en>"; do has "$v"; done
mkdir -p "$work/up date"; : > "$work/up date/eboot.bin"
sed 's/^language=.*//' tools/mt/app/metaphor.ini > "$base/metaphor.ini"; echo language=4 >> "$base/metaphor.ini"
echo old > "$base/guide.state"
out=$(env -i PATH=/usr/bin:/bin FXD_FILES="$files" GUIDE_FAILS=1 BB_GAME_DIR="$work/game" BB_UPDATE_DIR="$work/up date" "$sh" "$work/run.sh" game 2>&1)
for v in "guide <$work/up date>" "guide <de>" "Guide: no enemies this time" "probe $base/data"; do has "$v"; done
[ ! -e "$base/guide.state" ] || { echo "FAIL: an old guide.state is left"; exit 1; }
echo guide=0 >> "$base/metaphor.ini"
out=$(env -i PATH=/usr/bin:/bin FXD_FILES="$files" BB_GUIDE_STATE_FILE=x BB_GAME_DIR="$work/game" BB_UPDATE_DIR="$work/update" "$sh" "$work/run.sh" game 2>&1)
has "probe $base/data"
grep -qE '^guide <.*enemies\.json>|BB_GUIDE_STATE_FILE' <<<"$out" && { echo "FAIL: guide=0"; exit 1; }
# what the side menu writes reaches the variables
for pair in 40:40 90:90 120:120 45:45 77:30; do
    sed "s/^fps_limit=.*/fps_limit=${pair%:*}/; s/^upscaler=.*/upscaler=taa/; s/^preset=.*/preset=1/; s/^lsfg_multiplier=.*/lsfg_multiplier=2/" \
        tools/mt/app/metaphor.ini > "$base/metaphor.ini"
    out=$(env -i PATH=/usr/bin:/bin FXD_FILES="$files" BB_GAME_DIR="$work/game" BB_UPDATE_DIR="$work/update" BB_SCREEN_HZ=120 "$sh" "$work/run.sh" game 2>&1)
    has "BB_FPS_LIMIT=${pair#*:}"
done
has "BB_UPSCALER=taau"
has "BB_UPSCALE_PRESET=1"
# ultra performance is a level of its own; what is no level falls back to performance
for pair in 4:4 5:3 x:3; do
    sed "s/^upscaler=.*/upscaler=gsr2/; s/^preset=.*/preset=${pair%:*}/" tools/mt/app/metaphor.ini > "$base/metaphor.ini"
    out=$(env -i PATH=/usr/bin:/bin FXD_FILES="$files" BB_GAME_DIR="$work/game" BB_UPDATE_DIR="$work/update" "$sh" "$work/run.sh" game 2>&1)
    has "BB_UPSCALE_PRESET=${pair#*:}"
done
sed "s/^upscaler=.*/upscaler=taa/; s/^preset=.*/preset=1/; s/^lsfg_multiplier=.*/lsfg_multiplier=2/" tools/mt/app/metaphor.ini > "$base/metaphor.ini"
out=$(env -i PATH=/usr/bin:/bin FXD_FILES="$files" BB_GAME_DIR="$work/game" BB_UPDATE_DIR="$work/update" BB_SCREEN_HZ=120 "$sh" "$work/run.sh" game 2>&1)
grep -qx 'multiplier=2' "$base/lsfg.state" || { echo "FAIL: multiplier"; exit 1; }
grep -qx 'screen_hz=120' "$base/lsfg.state" || { echo "FAIL: screen_hz"; exit 1; }
# the native output takes the screen's own shape whatever aspect_ratio says; a fixed size and screen_shape=0 stay 16:9
for case in native:1:1240x1080:1240x1080 native:1:2400x1080:2400x1080 native:0:1240x1080:1920x1080 1280x720:1:1280x720:1280x720 1600x900:1:1600x900:1600x900; do
    IFS=: read -r res shape surface want <<<"$case"
    sed "s/^output_res=.*/output_res=$res/; s/^screen_shape=.*/screen_shape=$shape/" tools/mt/app/metaphor.ini > "$base/metaphor.ini"
    out=$(env -i PATH=/usr/bin:/bin FXD_FILES="$files" BB_GAME_DIR="$work/game" BB_UPDATE_DIR="$work/update" BB_SCREEN_W=${surface%x*} \
        BB_SCREEN_H=${surface#*x} "$sh" "$work/run.sh" game 2>&1)
    has "BB_OUTPUT_RES=$want"
done
# the speed switches: nothing set as shipped, the runtime's variables when changed
cp tools/mt/app/metaphor.ini "$base/metaphor.ini"
out=$(env -i PATH=/usr/bin:/bin FXD_FILES="$files" BB_GAME_DIR="$work/game" BB_UPDATE_DIR="$work/update" "$sh" "$work/run.sh" game 2>&1)
grep -qE '^BB_(SOFT_HALF|SUBMIT_EVERY|MESH_LOD)' <<<"$out" && { echo "FAIL: speed switches set as shipped"; exit 1; }
sed 's/^soft_half=.*/soft_half=0/; s/^submit_within_frame=.*/submit_within_frame=0/; s/^distant_models=.*/distant_models=simpler/' \
    tools/mt/app/metaphor.ini > "$base/metaphor.ini"
out=$(env -i PATH=/usr/bin:/bin FXD_FILES="$files" BB_GAME_DIR="$work/game" BB_UPDATE_DIR="$work/update" "$sh" "$work/run.sh" game 2>&1)
for v in BB_SOFT_HALF=0 BB_SUBMIT_EVERY=0 BB_MESH_LOD=all BB_MESH_LOD_NOMINAL=1; do has "$v"; done
# the cheats: off as shipped, kept from one start to the next, anything else is off
[ "$(sed -n '1,5p' "$base/game-cheats.state" | tr '\n' ' ')" = "exp=1 archetype_exp=1 money=0 mag=0 end=1 " ] || { echo "FAIL: cheats as shipped"; exit 1; }
sed 's/^cheat_exp=.*/cheat_exp=20/; s/^cheat_archetype_exp=.*/cheat_archetype_exp=7/; s/^cheat_money=.*/cheat_money=1/' tools/mt/app/metaphor.ini > "$base/metaphor.ini"
out=$(env -i PATH=/usr/bin:/bin FXD_FILES="$files" BB_GAME_DIR="$work/game" BB_UPDATE_DIR="$work/update" "$sh" "$work/run.sh" game 2>&1)
[ "$(tr '\n' ' ' < "$base/game-cheats.state")" = "exp=20 archetype_exp=1 money=1 mag=0 end=1 " ] || { echo "FAIL: cheats kept: $(cat "$base/game-cheats.state")"; exit 1; }
# Native FG: nothing of it as shipped; chosen, all it needs at the start, and Bloodframe off
cp tools/mt/app/metaphor.ini "$base/metaphor.ini"
play() { env -i PATH=/usr/bin:/bin FXD_FILES="$files" BB_GAME_DIR="$work/game" BB_UPDATE_DIR="$work/update" BB_NATIVE_FG_FILE="$work/native-fg.txt" "$@" "$sh" "$work/run.sh" game 2>&1; }
hasnt() { grep -qE -- "$1" <<<"$out" && { echo "$out"; echo "FAIL: '$1' is there"; exit 1; }; return 0; }
out=$(play); hasnt '^BB_(NATIVE_FG(=|_(FIG|[LWR]))|CACHE_TAG|SCENE_OBJECT|OBJECT_MOTION|ARENA)'; grep -qx native_fg=0 "$base/graphics.state" || { echo "FAIL: native_fg in graphics.state"; exit 1; }
sed 's/^lsfg_model=.*/lsfg_model=native/; s/^upscaler=.*/upscaler=sgsr1/; s/^preset=.*/preset=2/' tools/mt/app/metaphor.ini > "$base/metaphor.ini"
out=$(play); hasnt '^BB_(NATIVE_FG(=|_(FIG|[LWR]))|CACHE_TAG|SCENE_OBJECT)'   # the model alone, frame generation off
sed -i.old 's/^lsfg_multiplier=.*/lsfg_multiplier=2/' "$base/metaphor.ini"
out=$(play)
for v in BB_UPSCALER=sgsr1 BB_UPSCALE_PRESET=2 BB_NATIVE_FG=1 BB_NATIVE_FG_LAYER=1 BB_NATIVE_FG_WORLD=2 BB_NATIVE_FG_WORDS=1 BB_NATIVE_FG_FIGURE=1 BB_SCENE_OBJECT_MOTION=1 \
    BB_OBJECT_MOTION_MATCH=3 BB_CACHE_TAG=-nfg2; do grep -qx -- "$v" <<<"$out" || { echo "$out"; echo "FAIL: Native FG: no $v"; exit 1; }; done
hasnt '^BB_(NATIVE_FG_RULES|ARENA_READ|FRAME_GEN)='
grep -qx native_fg=1 "$base/graphics.state" && grep -qx multiplier=0 "$base/lsfg.state" && grep -qx model=lsfg "$base/lsfg.state" || { echo "FAIL: Bloodframe beside Native FG"; exit 1; }
# another value: a line of the text file (numbers only, known names only), then the environment, then bionic-local.sh
printf '# by hand, C:\\card\\new\r\nBB_NATIVE_FG_WORLD = 1\r\nBB_NATIVE_FG_LAYER=$(id)\nBB_NATIVE_FG_WORDS=0;id\nBB_ARENA_READ=1\nBB_AOT=7\n' > "$work/native-fg.txt"
out=$(play); for v in BB_NATIVE_FG_WORLD=1 BB_NATIVE_FG_LAYER=1 BB_NATIVE_FG_WORDS=1 BB_ARENA_READ=1 "BB_AOT=$base/aot/libmtaot.so"; do has "$v"; done
out=$(play BB_NATIVE_FG_WORLD=0); grep -qx BB_NATIVE_FG_WORLD=0 <<<"$out" || { echo "FAIL: the environment wins"; exit 1; }
echo 'export BB_NATIVE_FG_WORLD=0 BB_NATIVE_FG_LAYER=0' > "$base/bionic-local.sh"
out=$(play); for v in BB_NATIVE_FG_WORLD=0 BB_NATIVE_FG_LAYER=0; do grep -qx "$v" <<<"$out" || { echo "FAIL: bionic-local.sh wins"; exit 1; }; done
rm "$base/bionic-local.sh"
# low latency: nothing said as shipped; the text file's line counts with Native FG and without it
out=$(play); hasnt '^BB_(INPUT_TIMING|NATIVE_FG_DRAIN)='
printf 'BB_INPUT_TIMING=0\nBB_NATIVE_FG_DRAIN=0\n' > "$work/native-fg.txt"
out=$(play); for v in BB_INPUT_TIMING=0 BB_NATIVE_FG_DRAIN=0; do grep -qx "$v" <<<"$out" || { echo "FAIL: low latency off: no $v"; exit 1; }; done
cp tools/mt/app/metaphor.ini "$base/metaphor.ini"
out=$(play); grep -qx BB_INPUT_TIMING=0 <<<"$out" || { echo "FAIL: low latency off without Native FG"; exit 1; }
hasnt '^BB_NATIVE_FG_(DRAIN|LAYER)='; rm "$work/native-fg.txt"
# what the script starts the game with is what the app writes for the same settings, line by line (else a first change would apply more)
if [ -n "${MT_STATES:-}" ]; then for m in shipped native; do
    cp tools/mt/app/metaphor.ini "$base/metaphor.ini"
    [ $m = shipped ] || sed -i.old 's/^lsfg_model=.*/lsfg_model=native/; s/^upscaler=.*/upscaler=sgsr1/; s/^lsfg_multiplier=.*/lsfg_multiplier=2/' "$base/metaphor.ini"
    play BB_SCREEN_W=1920 BB_SCREEN_H=1080 > /dev/null; cp "$base/metaphor.ini" "$MT_STATES/$m.ini"; cp "$base/graphics.state" "$MT_STATES/$m.state"
done; fi
echo PASS

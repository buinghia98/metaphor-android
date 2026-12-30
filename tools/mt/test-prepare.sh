#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Host test of bb-prepare on a Metaphor dump: the image it writes from the game folder plus the update folder must be
# the reference one (scripts/prepare.py + scripts/link_modules.py, data/out/boot-linked.bin).
#   tools/mt/test-prepare.sh GAME_DIR UPDATE_DIR [REFERENCE]
# GAME_DIR and UPDATE_DIR are only read. Also checks the refusals, on folders of symbolic links made under out/.
set -euo pipefail
game=$(cd -- "$1" && pwd) update=$(cd -- "$2" && pwd)
cd -- "$(dirname -- "$0")/../.."
ref=${3:-data/out/boot-linked.bin}
work=${TMPDIR:-/tmp}/mt-prepare-test.$$
build=out/prep-test
mkdir -p "$build" "$work"
trap 'rm -rf "$work"' EXIT
for f in tools/android/prepare/*.cpp; do
    clang++ -std=c++17 -O2 -Wall -Wextra -Werror -Wno-unused-parameter -c "$f" -o "$build/$(basename "$f" .cpp).o"
done
clang++ "$build"/*.o -lz -o "$build/bb-prepare"
p=$build/bb-prepare
"$p" "$game" "$work/data" "$update"
cmp "$work/data/boot-linked.bin" "$ref"
echo "PASS: identical to $ref"
"$p" "$game" "$work/data" "$update" | grep -q 'matches selected game' && echo "PASS: kept"
refuse() { # <name> <expected text> <bb-prepare args...>
    local name=$1 text=$2; shift 2
    local out
    if out=$("$p" "$@" 2>&1); then echo "FAIL $name: accepted"; exit 1; fi
    grep -qF -- "$text" <<<"$out" || { echo "FAIL $name: $out"; exit 1; }
    echo "PASS: $name"
}
refuse 'no update' 'needs update 1.09' "$game" "$work/d1"
# a game folder of links without one module; an update folder of another title; an update folder that is version 1.00
mkdir -p "$work/nomod/sce_module" "$work/nomod/sce_sys"
ln -s "$game/eboot.bin" "$work/nomod/eboot.bin"; ln -s "$game/sce_sys/param.sfo" "$work/nomod/sce_sys/param.sfo"
ln -s "$game/sce_module/libc.prx" "$work/nomod/sce_module/libc.prx"
ln -s "$game/sce_module/libSceFios2.prx" "$work/nomod/sce_module/libSceFios2.prx"
refuse 'missing module' 'sce_module/libSceNpCppWebApi.prx is missing' "$work/nomod" "$work/d2" "$update"
mkdir -p "$work/empty"
refuse 'update folder without param.sfo' 'no readable sce_sys/param.sfo' "$game" "$work/d3" "$work/empty"
refuse 'base game as the update' 'needs update 1.09' "$game" "$work/d4" "$game"

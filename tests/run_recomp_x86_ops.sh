#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# tests/recomp_x86_ops.cpp against the objects of a built bb-recomp (macOS on Apple Silicon).
#   tests/run_recomp_x86_ops.sh <bb-recomp build dir> [rounds]
set -euo pipefail
build=$(cd "$1" && pwd); shift
tests=$(cd "$(dirname "$0")" && pwd)
cd "$build/fex"
# the compile and link lines of bb-recomp itself, with main.cpp swapped for the test
cmds=$(ninja -t commands Bin/bb-recomp)
compile=$(grep -- '-c [^ ]*/src/lifter\.cpp$' <<<"$cmds")
compile=${compile%% -MD *}
eval "$compile -I\"$build/../../tools/recomp/src\" -o bbr_x86_ops.o -c \"$tests/recomp_x86_ops.cpp\""
link=$(grep -- '-o Bin/bb-recomp ' <<<"$cmds")
link=${link#: && }; link=${link% && :}
link=$(sed -e 's#CMakeFiles/bb-recomp.dir/[^ ]*/main\.cpp\.o#bbr_x86_ops.o#' -e 's#-o Bin/bb-recomp #-o bbr-x86-ops #' <<<"$link")
eval "$link" 2>&1 | grep -v 'was built for newer' || true
./bbr-x86-ops "$@"

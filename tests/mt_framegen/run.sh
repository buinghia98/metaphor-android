#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Mac tests of frame generation's plain logic. With a Bloodframe build folder and a Lossless.dll, also the
# check that the library's own reader takes the dll:  run.sh [bloodframe-src Lossless.dll]
set -euo pipefail
cd -- "$(dirname -- "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
clang++ -std=c++20 -O1 -Wall -Wextra -Werror -Igpu/shim tests/mt_framegen/pace_test.cpp -o "$tmp/pace_test"
"$tmp/pace_test"
clang++ -std=c++20 -O1 -Wall -Wextra -Werror -Igpu/shim tests/mt_framegen/input_timing_test.cpp -o "$tmp/input_timing_test"
"$tmp/input_timing_test"
if [[ $# == 2 ]]; then
    pe=$1/thirdparty/pe-parse/pe-parser-library
    clang++ -std=c++20 -O1 -w -I"$1/include" -I"$pe/include" tests/mt_framegen/dll_check.cpp "$1/src/extract/extract.cpp" \
        "$pe/src/parse.cpp" "$pe/src/buffer.cpp" "$pe/src/unicode_codecvt.cpp" -o "$tmp/dll_check"
    "$tmp/dll_check" "$2"
fi

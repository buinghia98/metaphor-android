#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# ps4-pkg-tool on synthetic packages: unpacks a fake PKG, continues a stopped unpacking, refuses one whose image key does not open.
#   BB_PKG_TOOL_SRC=<ps4-pkg-tools> tests/mt/pkg/run.sh      (after tools/android/build_pkg_tool.sh host)
set -euo pipefail
cd -- "$(dirname -- "$0")/../../.."
tool=${BB_PKG_TOOL:-out/host/pkg-tool/ps4-pkg-tool}
src=${BB_PKG_TOOL_SRC:-.local-deps/src/ps4-pkg-tools}
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
python3 -I tests/mt/pkg/make_fake_pkg.py "$src/src/core/crypto/keys.h" "$work"
"$tool" "$work/fake.pkg" "$work/out" > "$work/log" 2>&1 || { cat "$work/log"; echo "FAIL: unpack"; exit 1; }
root=$work/out/CUSA00000
for f in eboot.bin base.cpk empty.dat; do cmp "$root/$f" "$work/expect/$f"; done
grep -q 'TITLE_ID' "$root/sce_sys/param.sfo"
echo "PASS: unpacked"
# a stopped unpacking: one file cut in the middle of a block, one missing, one complete (marked, to see that it is not rewritten)
head -c 200000 "$work/expect/base.cpk" > "$root/base.cpk"
printf 'x%.0s' $(seq 100) > "$root/eboot.bin"
rm "$root/empty.dat"
BB_PKG_RESUME=1 "$tool" "$work/fake.pkg" "$work/out" > "$work/log" 2>&1 || { cat "$work/log"; echo "FAIL: resume"; exit 1; }
cmp "$root/base.cpk" "$work/expect/base.cpk"
cmp "$root/empty.dat" "$work/expect/empty.dat"
[[ $(head -c 1 "$root/eboot.bin") == x ]] || { echo "FAIL: a complete file was written again"; exit 1; }
tail -n 3 "$work/log" | grep -q "Extraction complete"
grep -q "Progress-bytes: $(( 100 + 5 * 65536 + 123 )) $(( 100 + 5 * 65536 + 123 ))" "$work/log"
echo "PASS: continued"
if "$tool" "$work/retail.pkg" "$work/retail" > "$work/log" 2>&1; then echo "FAIL: retail accepted"; exit 1; fi
grep -q 'RETAIL: this PKG is encrypted for a retail PS4' "$work/log" || { cat "$work/log"; echo "FAIL: retail message"; exit 1; }
[[ ! -f $work/retail/CUSA00000/eboot.bin && ! -f $work/retail/CUSA00000/base.cpk ]]
echo "PASS: retail refused"

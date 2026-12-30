#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# The ABI version of the native code is one number in three places: the Rebuild Tool (its VERSION file), the app (NativeCpu.ABI_VERSION, asked before
# each start) and the runtime (BbrAbiVersion, asked when the library is loaded).   tools/mt/check_abi.sh <the tool's VERSION file>
set -euo pipefail
cd -- "$(dirname -- "$0")/../.."
tool=$(sed -n 's/^abi_version \([0-9]*\)$/\1/p' "$1")
app=$(sed -n 's/.*ABI_VERSION = \([0-9]*\);.*/\1/p' tools/android/frontend/src/com/ducvd89/metaphor/NativeCpu.java)
runtime=$(sed -n 's/.*BbrAbiVersion = \([0-9]*\);.*/\1/p' cpu/guest_cpu_aot.cpp)
[[ -n $tool && $tool == "$app" && $tool == "$runtime" ]] || {
    echo "ABI version: the Rebuild Tool makes '$tool', the app takes '$app', the runtime '$runtime'. Build the tool again: tools/mt/build-recomp-android.sh" >&2; exit 1; }
echo "ABI version $tool: tool, app and runtime agree"

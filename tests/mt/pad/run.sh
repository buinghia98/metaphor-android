#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# The press latch from end to end on the computer: PadBridge.java (with stand-ins for the four Android classes it uses)
# writes the pad file, the runtime's scePadReadState reads it (tests/test_pad_latch.c).
set -euo pipefail
cd -- "$(dirname -- "$0")/../../.."
[[ -z ${JAVA_HOME:-} && -d /opt/homebrew/opt/openjdk@17 ]] && JAVA_HOME=/opt/homebrew/opt/openjdk@17/libexec/openjdk.jdk/Contents/Home
export PATH="${JAVA_HOME:+$JAVA_HOME/bin:}/opt/homebrew/bin:$PATH"
work=$(mktemp -d)
trap 'rm -rf "${work:?}"' EXIT
javac -encoding utf-8 -d "$work/classes" tests/mt/pad/android/*/*.java tools/android/frontend/src/com/ducvd89/metaphor/PadBridge.java tests/mt/pad/PadBridgeTest.java
java -cp "$work/classes" com.ducvd89.metaphor.PadBridgeTest "$work"
mac=()
[[ $(uname -s) != Darwin ]] || mac=(-Dst_atim=st_atimespec -Dst_mtim=st_mtimespec -Dst_ctim=st_ctimespec)
# shellcheck disable=SC2046
cc -std=c11 -O1 -Wall -Wextra -Werror -pthread -I. -Isrc ${mac[@]+"${mac[@]}"} $(pkg-config --cflags vulkan sdl3) tests/test_pad_latch.c \
    $(pkg-config --libs sdl3) -o "$work/latch"
"$work/latch" "$work"

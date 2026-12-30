#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# The reader of the game's letters on made-up archives, on the computer's Java.   tests/mt/fonts/run.sh
set -euo pipefail
cd -- "$(dirname -- "$0")/../../.."
[[ -z ${JAVA_HOME:-} && -d /opt/homebrew/opt/openjdk@17 ]] && JAVA_HOME=/opt/homebrew/opt/openjdk@17/libexec/openjdk.jdk/Contents/Home
export PATH="${JAVA_HOME:+$JAVA_HOME/bin:}$PATH"
work=$(mktemp -d)
trap 'rm -rf "${work:?}"' EXIT
s=tools/mt/app/src/com/ducvd89/metaphor
javac -encoding utf-8 -d "$work" $s/GameArchive.java $s/GameBc7.java $s/GameFonts.java tests/mt/fonts/GameFontsTest.java
java -cp "$work" com.ducvd89.metaphor.GameFontsTest "$work"

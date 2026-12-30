#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Desktop test of the app's update rules and download (UpdateRules, UpdateDownload). No network.
set -euo pipefail
cd -- "$(dirname -- "$0")/../../.."
[[ -z ${JAVA_HOME:-} && -d /opt/homebrew/opt/openjdk@17 ]] && JAVA_HOME=/opt/homebrew/opt/openjdk@17/libexec/openjdk.jdk/Contents/Home
export PATH="${JAVA_HOME:+$JAVA_HOME/bin:}$PATH"
work=$(mktemp -d)
trap 'rm -rf "${work:?}"' EXIT
a=tools/android/frontend/src/com/ducvd89/metaphor m=tools/mt/app/src/com/ducvd89/metaphor
javac --release 17 -encoding utf-8 -d "$work/classes" $a/SafeWrite.java $a/MiniJson.java $m/Title.java $m/UpdateProblem.java $m/UpdateRules.java $m/UpdateDownload.java \
    tests/mt/update/UpdateTest.java
java -cp "$work/classes" com.ducvd89.metaphor.UpdateTest "$work/work"

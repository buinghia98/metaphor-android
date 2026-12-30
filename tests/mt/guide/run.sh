#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# The second screen guide on made-up data, on the computer's Java.   tests/mt/guide/run.sh [folder for pictures]
set -euo pipefail
cd -- "$(dirname -- "$0")/../../.."
[[ -z ${JAVA_HOME:-} && -d /opt/homebrew/opt/openjdk@17 ]] && JAVA_HOME=/opt/homebrew/opt/openjdk@17/libexec/openjdk.jdk/Contents/Home
export PATH="${JAVA_HOME:+$JAVA_HOME/bin:}$PATH"
work=$(mktemp -d)
trap 'rm -rf "${work:?}"' EXIT
s=tools/mt/app/src/com/ducvd89/metaphor
javac -encoding utf-8 -d "$work" $s/GuideJson.java $s/GuideMaker.java $s/GuideBook.java $s/GuideData.java $s/GuidePages.java $s/GuideArt.java $s/GuideOverlay.java $s/GuideShow.java $s/GuideStage.java $s/GuideRate.java \
    tests/mt/guide/GuideTest.java tests/mt/guide/ShowTest.java tests/mt/guide/FilmTest.java
run() { java -Djava.awt.headless=true -cp "$work" "com.ducvd89.metaphor.$@"; }
run ShowTest
run GuideTest "$@"
run FilmTest "$@"

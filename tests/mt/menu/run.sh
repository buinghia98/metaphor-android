#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# The app's menu and pages (MtPage, MtLook) on the computer's Java.   tests/mt/menu/run.sh [folder for pictures]
set -euo pipefail
cd -- "$(dirname -- "$0")/../../.."
[[ -z ${JAVA_HOME:-} && -d /opt/homebrew/opt/openjdk@17 ]] && JAVA_HOME=/opt/homebrew/opt/openjdk@17/libexec/openjdk.jdk/Contents/Home
export PATH="${JAVA_HOME:+$JAVA_HOME/bin:}$PATH"
work=$(mktemp -d)
trap 'rm -rf "${work:?}"' EXIT
s=tools/mt/app/src/com/ducvd89/metaphor
javac -encoding utf-8 -d "$work" $s/GuideJson.java $s/GuideBook.java $s/GuideData.java $s/GuidePages.java $s/GuideArt.java $s/GuideShow.java \
    $s/ButtonNames.java $s/MtPage.java $s/SavesPage.java $s/UpdatePage.java $s/SaveKeeper.java $s/SaveGuard.java $s/SaveStore.java $s/SaveArchive.java $s/Title.java \
    tools/android/frontend/src/com/ducvd89/metaphor/{SafeWrite,SaveBackup}.java $s/Cheats.java $s/DebugPage.java tools/android/frontend/src/com/ducvd89/metaphor/CpuCores.java $s/MtLook.java tests/mt/menu/MenuTest.java
java -Djava.awt.headless=true -cp "$work" com.ducvd89.metaphor.MenuTest "$@"

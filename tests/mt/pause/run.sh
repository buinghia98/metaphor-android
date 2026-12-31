#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# The pause of the app on the computer's Java: who holds the game and what keys do (PauseState), when the notification's
# service comes and goes (HoldState), the stopping itself (GamePauser), and the pause screen drawn.   tests/mt/pause/run.sh [folder for pictures]
set -euo pipefail
cd -- "$(dirname -- "$0")/../../.."
[[ -z ${JAVA_HOME:-} && -d /opt/homebrew/opt/openjdk@17 ]] && JAVA_HOME=/opt/homebrew/opt/openjdk@17/libexec/openjdk.jdk/Contents/Home
export PATH="${JAVA_HOME:+$JAVA_HOME/bin:}$PATH"
work=$(mktemp -d)
trap 'rm -rf "${work:?}"' EXIT
s=tools/mt/app/src/com/ducvd89/metaphor
javac -encoding utf-8 -d "$work" $s/GuideJson.java $s/GuideBook.java $s/GuideData.java $s/GuidePages.java $s/GuideArt.java $s/GuideShow.java \
    $s/ButtonNames.java $s/MtPage.java $s/SavesPage.java $s/UpdatePage.java $s/SaveKeeper.java $s/SaveGuard.java $s/SaveStore.java $s/SaveArchive.java $s/Title.java \
    tools/android/frontend/src/com/ducvd89/metaphor/{SafeWrite,SaveBackup}.java $s/Cheats.java $s/DebugPage.java tools/android/frontend/src/com/ducvd89/metaphor/CpuCores.java $s/MtLook.java $s/PauseLook.java $s/PauseState.java $s/HoldState.java tests/mt/menu/MenuTest.java tests/mt/pause/PauseTest.java
# The pauser on a real process: its own native side, with stand-ins for two Android classes.
javac -encoding utf-8 -d "$work/p" $(find tests/mt/pause/android -name '*.java' ! -name '._*') $s/GamePauser.java tests/mt/pause/PauserTest.java
os=$(uname -s | tr '[:upper:]' '[:lower:]'); [[ $os != darwin ]] || so=dylib
cc -std=gnu11 -O2 -Wall -Wextra -Werror -fPIC -shared -DBB_PAUSE_JNI -Isrc -I"$JAVA_HOME/include" -I"$JAVA_HOME/include/$os" \
    tools/android/frontend/jni/bbpresent/bbpause.c -o "$work/libbbpresent.${so:-so}"
java -Djava.library.path="$work" -cp "$work/p" com.ducvd89.metaphor.PauserTest "$work/pause.page"
java -Djava.awt.headless=true -cp "$work" com.ducvd89.metaphor.PauseTest "$@"

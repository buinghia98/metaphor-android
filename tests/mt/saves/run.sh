#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Desktop test of the app's save backups (SaveKeeper, SaveArchive, SaveStore): full storage, a kill in the middle,
# a folder no longer allowed; of the player's own save folder (SaveFolder), and of a test build that leaves the other app's folders alone (SaveGuard). Synthetic saves only.
set -euo pipefail
cd -- "$(dirname -- "$0")/../../.."
[[ -z ${JAVA_HOME:-} && -d /opt/homebrew/opt/openjdk@17 ]] && JAVA_HOME=/opt/homebrew/opt/openjdk@17/libexec/openjdk.jdk/Contents/Home
export PATH="${JAVA_HOME:+$JAVA_HOME/bin:}$PATH"
work=$(mktemp -d)
trap 'rm -rf "${work:?}"' EXIT
mkdir -p "$work/classes"
a=tools/android/frontend/src/com/ducvd89/metaphor m=tools/mt/app/src/com/ducvd89/metaphor
javac --release 17 -encoding utf-8 -d "$work/classes" $a/SafeWrite.java $a/SaveBackup.java $m/Title.java $m/SaveStore.java \
    $m/SaveArchive.java $m/SaveKeeper.java $m/SaveTree.java $m/SaveFolder.java $m/SaveGuard.java \
    tests/mt/saves/BesideTest.java tests/mt/saves/SaveTest.java tests/mt/saves/FolderTest.java
java -cp "$work/classes" com.ducvd89.metaphor.SaveTest "$work/work"
java -cp "$work/classes" com.ducvd89.metaphor.FolderTest "$work/folder"
java -cp "$work/classes" com.ducvd89.metaphor.BesideTest "$work/beside"

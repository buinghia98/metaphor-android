#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Desktop test of the Metaphor app's pure classes with synthetic PKGs.
#   BB_PKG_TOOL_SRC=<ps4-pkg-tools> tests/mt/app/run.sh [DUMP BB_PREPARE REFERENCE_IMAGE]
# after tools/android/build_pkg_tool.sh host; DUMP (read only) needs tools/mt/test-prepare.sh's out/prep-test/bb-prepare.
set -euo pipefail
cd -- "$(dirname -- "$0")/../../.."
tool=${BB_PKG_TOOL:-out/host/pkg-tool/ps4-pkg-tool}
src=${BB_PKG_TOOL_SRC:-.local-deps/src/ps4-pkg-tools}
[[ -z ${JAVA_HOME:-} && -d /opt/homebrew/opt/openjdk@17 ]] && JAVA_HOME=/opt/homebrew/opt/openjdk@17/libexec/openjdk.jdk/Contents/Home
export PATH="${JAVA_HOME:+$JAVA_HOME/bin:}$PATH"
work=$(mktemp -d)
trap 'rm -rf "${work:?}"' EXIT
mkdir -p "$work/pkgs" "$work/classes"
make() { # <name> <category> <version> <content id>
    python3 -I tests/mt/pkg/make_fake_pkg.py "$src/src/core/crypto/keys.h" "$work/pkgs/$1.d" CUSA47038 "$2" "$3" "$4"
    mv "$work/pkgs/$1.d/fake.pkg" "$work/pkgs/$1.pkg"
}
make base gd 01.00 UP0000-CUSA47038_00-SYNTHETICGAME000
make update gp 01.09 UP0000-CUSA47038_00-SYNTHETICGAME000
make addon ac 01.00 UP0000-CUSA47038_00-SYNTHETICDLC0001
mv "$work/pkgs/addon.d/retail.pkg" "$work/pkgs/retail.pkg"
# the same file sizes in the three: any one "expect" serves
mv "$work/pkgs/addon.d/expect" "$work/pkgs/expect"
a=tools/android/frontend/src/com/ducvd89/metaphor m=tools/mt/app/src/com/ducvd89/metaphor
javac --release 17 -encoding utf-8 -d "$work/classes" $a/FsUtil.java $a/SafeWrite.java $a/MiniJson.java $a/Sfo.java $a/NativeCpu.java \
    $a/AotBuild.java $m/Title.java $m/MtDump.java $m/MtPkg.java $m/OldFolder.java $m/CpuGroup.java tests/mt/app/MtTest.java
java -cp "$work/classes" com.ducvd89.metaphor.MtTest "$tool" "$work/pkgs" "$work/work" "$@"

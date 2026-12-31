#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# The Metaphor app as a debug-signed APK.  tools/mt/build-apk.sh        (bash 4+, macOS or Linux; BB_JOBS, default 3)
# Needs: the Android SDK (platform 35, build-tools 35.0.0; BB_ANDROID_SDK), NDK 29 (BB_NDK), a JDK 17 (JAVA_HOME), the ps4-pkg-tools
# source (BB_PKG_TOOL_SRC) and the Rebuild Tool for Android of this repository (tools/mt/build-recomp-android.sh).
# Input from outside this script: the runtime, MT_DEVICE_DIR (default out/device, made by tools/mt/build.sh): bin/ (bb-probe, ...), lib/*.so,
# optionally run.sh and licenses/. Without it the APK still sets up the dump and builds the native code, but cannot start the game.
# Bundled when present: the Turnip GPU driver (BB_DRIVERS_DIR) and the MAKO-FG model (BB_MAKO_DIR). Never: Lossless.dll, game files.
# MT_UPDATE_REPO: the public GitHub repository the app looks for its updates in (default below; empty: none, and no network use for it).
# MT_APP_ID, MT_APP_LABEL, MT_APP_VERSION: a test build with an application id of its own, beside the installed app (docs/mt/build.md);
# MT_APP_VERSION_CODE: its version code (default the manifest's), higher than that of the test build it is to replace;
# it has its own icon and keeps its save backups in a folder of their own.  MT_KEYSTORE: another place for the key below.
# Signed with a test key this script makes in out/mt-app/ (not in git). Result: out/mt-app/Metaphor-Android-debug.apk
set -euo pipefail
cd -- "$(dirname -- "$0")/../.."
root=$PWD
. tools/android/host.sh
export BB_JOBS=${BB_JOBS:-3} COPYFILE_DISABLE=1
sdk=${BB_ANDROID_SDK:-$root/.local-deps/bb-android/sdk}
[[ -d $sdk ]] || sdk=$root/.local-deps/android/sdk
bt=$sdk/build-tools/35.0.0; jar=$sdk/platforms/android-35/android.jar
ndk=$(cd "${BB_NDK:-$sdk/ndk/29.0.14206865}" && pwd -P); export BB_NDK=$ndk
llvm=$(ndk_llvm "$ndk")
if [[ -z ${JAVA_HOME:-} && -d /opt/homebrew/opt/openjdk@17 ]]; then JAVA_HOME=/opt/homebrew/opt/openjdk@17/libexec/openjdk.jdk/Contents/Home; fi
export JAVA_HOME PATH="${JAVA_HOME:+$JAVA_HOME/bin:}$PATH"
final=$root/out/mt-app
# Built on the computer's own disk: the external drive (ExFAT) has lost what linkers and strip wrote through a mapping.
out=$(mktemp -d "${MT_TMP:-${TMPDIR:-/tmp}}/mt-apk.XXXXXX")
trap 'rm -rf "${out:?}"' EXIT
export BB_BIONIC_OUT=$out/bionic
mkdir -p "$final"
device=${MT_DEVICE_DIR:-$root/out/device}
recomp=${MT_RECOMP_DIR:-$root/out/recomp-android/android}
drivers=${BB_DRIVERS_DIR:-$root/.local-deps/bb-android/drivers}
mako=${BB_MAKO_DIR:-$root/.local-deps/bb-android/mako-fg}
[[ -x $recomp/libbbrecomp.so ]] || { echo "No Rebuild Tool in $recomp: tools/mt/build-recomp-android.sh" >&2; exit 1; }
src=tools/android/frontend/src/com/ducvd89/metaphor
# What the packed tool builds must be what this app and its runtime take: else every library made on the phone would be refused.
"$BASH" tools/mt/check_abi.sh "$recomp/VERSION"
mt=tools/mt/app/src/com/ducvd89/metaphor
app_id=${MT_APP_ID:-com.ducvd89.metaphor} beside=false
[[ $app_id =~ ^[a-z][a-z0-9_]*(\.[a-z][a-z0-9_]*)+$ ]] || { echo "MT_APP_ID is no application id: $app_id" >&2; exit 1; }
[[ $app_id == com.ducvd89.metaphor ]] || beside=true
update_repo=${MT_UPDATE_REPO-ducvd89/metaphor-android}
if $beside; then update_repo=; fi   # the releases are the other app's
[[ -z $update_repo || $update_repo =~ ^[A-Za-z0-9-]+/[A-Za-z0-9._-]+$ ]] || { echo "MT_UPDATE_REPO is not owner/name: $update_repo" >&2; exit 1; }

# The programs built here: the game preparation and the PKG tool (and the GPU chip reader).
"$BASH" tools/android/build_prepare.sh android
"$BASH" tools/android/build_pkg_tool.sh android
"$llvm/bin/aarch64-linux-android30-clang" -fuse-ld=lld -std=c11 -O2 -pie tools/android/kgsl_chip_id.c -o "$BB_BIONIC_OUT/bin/kgsl-chip-id"

stage=$out/stage/metaphor
mkdir -p "$out/classes" "$out/dex" "$out/res" "$out/assets" "$out/lib/arm64-v8a" "$stage/bionic/bin" "$stage/bionic/lib" \
    "$stage/licenses" "$stage/data" "$stage/logs" "$stage/user"

# ---- The runtime archive: the runtime's folder, then this script's own programs and scripts ----
# Taken from the runtime's folder: the programs and libraries only. NEVER the translated game (lib/libmtaot.so), data/ or game/:
# they are made from the player's copy. Each file is read back past the cache.
nc() { python3 -I tools/mt/nccopy.py "$1" "$2"; }
runtime=absent
if [[ -f $device/bin/bb-probe ]]; then
    runtime=present
    nc "$device/bin/bb-probe" "$stage/bionic/bin/metaphor-game"   # the name the game's process has on the device
    for f in libbbcpu.so libbbgpu.so libbloodframe.so libc++_shared.so; do
        [[ -f $device/lib/$f ]] || { echo "The runtime has no lib/$f: tools/mt/build.sh" >&2; exit 1; }
        nc "$device/lib/$f" "$stage/bionic/lib/$f"
    done
    [[ ! -d $device/share ]] || nc "$device/share" "$stage/bionic/share"
    [[ ! -d $device/licenses ]] || nc "$device/licenses" "$stage/licenses"
    [[ ! -d $device/../bloodframe/licenses ]] || nc "$device/../bloodframe/licenses" "$stage/licenses"
    "$llvm/bin/llvm-readelf" -h -S "$stage"/bionic/bin/metaphor-game "$stage"/bionic/lib/*.so >/dev/null || { echo "A file of the runtime is not a whole ELF file" >&2; exit 1; }
else
    echo "NOTE: no runtime in $device (tools/mt/build.sh): the APK cannot start the game"
fi
for p in bb-prepare bb-guide ps4-pkg-tool kgsl-chip-id; do cp "$BB_BIONIC_OUT/bin/$p" "$stage/bionic/bin/$p"; done
if [[ -f $device/run.sh ]]; then cp "$device/run.sh" "$stage/run-bionic.sh"; else cp tools/mt/app/run-metaphor.sh "$stage/run-bionic.sh"; fi
cp tools/mt/app/metaphor.ini "$stage/metaphor.default.ini"
cp tools/android/ps4-pkg-tool.NOTICE "$stage/licenses/"
find "$out/stage" -name '._*' -delete
for f in "$stage"/bionic/bin/* "$stage"/bionic/lib/*.so; do
    [[ -f $f ]] || continue
    "$llvm/bin/llvm-strip" --strip-debug "$f"
    chmod 755 "$f"
done
chmod 755 "$stage/run-bionic.sh"
find "$out/stage" -name '._*' -delete
# No file name of this computer's home folder in the APK: the name becomes x's of the same length (assert texts of the programs).
blank() {
    python3 -I - "$@" <<'PY'
import pathlib, sys
home = pathlib.Path.home()
name = home.name.encode()
old, new = str(home).encode() + b'/', str(home.parent).encode() + b'/' + b'x' * len(name) + b'/'
for f in map(pathlib.Path, sys.argv[1:]):
    data = f.read_bytes()
    if old in data: f.write_bytes(data.replace(old, new))
PY
}
for f in "$stage"/bionic/bin/* "$stage"/bionic/lib/*.so; do [[ ! -f $f ]] || blank "$f"; done
python3 -I - "$out/stage" "$out/assets/runtime.payload" <<'PY'
import sys, tarfile
def clean(m):
    if m.name.rsplit('/', 1)[-1].startswith('._'): return None
    m.uid = m.gid = 0; m.uname = m.gname = ''
    return m
with tarfile.open(sys.argv[2], 'w:gz', format=tarfile.PAX_FORMAT) as tar:
    tar.add(sys.argv[1] + '/metaphor', arcname='metaphor', filter=clean)
PY
sha256sum "$out/assets/runtime.payload" | cut -d' ' -f1 > "$out/assets/runtime.sha256"

# ---- The Rebuild Tool ----
nc "$recomp/libbbrecomp.so" "$out/lib/arm64-v8a/libbbrecomp.so"
blank "$out/lib/arm64-v8a/libbbrecomp.so"
mkdir -p "$out/assets/recomp"
nc "$recomp/bundle" "$out/assets/recomp/bundle"; nc "$recomp/VERSION" "$out/assets/recomp/VERSION"

# ---- Licences; the bundled driver and model ----
rule() { printf '\n--------------------------------------------------------------------------------\n%s\n--------------------------------------------------------------------------------\n\n' "$1"; }
{
    rule "This app: GPL-3.0-or-later (contact: ducvd89@gmail.com)"; cat tools/mt/NOTICE
    rule "ADDITIONAL_TERMS.md"; cat ADDITIONAL_TERMS.md
    rule "GNU General Public License, version 3"; cat LICENSE
    rule "ps4-pkg-tool (shadPS4's PKG code)"; cat tools/android/ps4-pkg-tool.NOTICE
    rule "Rebuild Tool (libbbrecomp.so): FEX-Emu, LLVM, mimalloc and helpers"; cat "$recomp/licenses/NOTICES.txt"
    for f in FEX-MIT.txt LLVM-Apache-2.0-with-LLVM-exception.txt mimalloc-MIT.txt x87-helpers-NOTICE.txt; do rule "$f"; cat "$recomp/licenses/$f"; done
    rule "Native FG in libbbgpu.so: shaders of BananaNative (MIT)"; cat gpu/shadps4/video_core/host_shaders/nfg/LICENSE.txt
    rule "Snapdragon Game Super Resolution 1 in libbbgpu.so (BSD-3-Clause), by way of BananaNative (MIT, the text above)"
    sed -n '/^#version/d; /^\/\//!q; s/^\/\/ \{0,1\}//p' gpu/shadps4/video_core/host_shaders/sgsr1.comp
    rule "Snapdragon Game Super Resolution 2 in libbbgpu.so (BSD-3-Clause)"
    sed -n '/^Snapdragon Game Super Resolution 2/,/^SPDX-License-Identifier: BSD-3-Clause/p' tools/android/frontend/THIRD_PARTY_LICENSES.txt
    for f in "$stage"/licenses/*; do [[ ${f##*/} == ps4-pkg-tool.NOTICE || ! -f $f ]] || { rule "${f##*/}"; cat "$f"; }; done
} > "$out/assets/THIRD_PARTY_LICENSES.txt"
# The default GPU driver (the owner's choice): StevenMXZ's Turnip_Gen8_V41_patched.zip, the release's own bytes (the checksum
# fetch_bundled_drivers.sh pins). The app installs and picks it by itself on an Adreno (gpu_driver=auto).
zip=$drivers/Turnip_Gen8_V41_patched.zip
[[ -f $zip ]] || { echo "No $zip (tools/android/fetch_bundled_drivers.sh)" >&2; exit 1; }
want=$(sed -n 's/^"Turnip_Gen8_V41_patched.zip \([0-9a-f]*\) .*/\1/p' tools/android/fetch_bundled_drivers.sh)
mkdir -p "$out/assets/drivers"; nc "$zip" "$out/assets/drivers/Turnip_Gen8_V41_patched.zip"
[[ $(sha256sum "$out/assets/drivers/Turnip_Gen8_V41_patched.zip" | cut -d' ' -f1) == "$want" ]] || { echo "$zip does not have the release's checksum" >&2; exit 1; }
{ rule "GPU driver in assets/drivers: Mesa Turnip (MIT) built by StevenMXZ, https://github.com/StevenMXZ/Adreno-Tools-Drivers tag v27-r4"
  cat "$drivers/GPL-3.0.txt"; } >> "$out/assets/THIRD_PARTY_LICENSES.txt"
if [[ -f $mako/model/weights.bin ]]; then
    mkdir -p "$out/assets/mako-fg/model"; cp "$mako/LICENSE" "$out/assets/mako-fg/"
    cp "$mako"/model/{weights.bin,transport.spv,ops.spv,mixture.spv} "$out/assets/mako-fg/model/"
    { rule "MAKO FG by Eugenio Segala: model files in assets/mako-fg, CC BY-NC 4.0 (non-commercial), https://huggingface.co/eugeniosegala/MAKO-FG"
      cat "$mako/LICENSE"; } >> "$out/assets/THIRD_PARTY_LICENSES.txt"
fi

# ---- The app ----
cp -R tools/mt/app/res/. "$out/res/"
mkdir -p "$out/res/drawable"
cp tools/android/frontend/res/drawable/{ic_cpu,ic_download}.xml "$out/res/drawable/"
cp tools/mt/app/AndroidManifest.xml "$out/AndroidManifest.xml"
if $beside; then
    cp -R tools/mt/app/res-test/. "$out/res/"
    python3 -I tools/mt/test_manifest.py "$out/AndroidManifest.xml" "$app_id" "${MT_APP_LABEL:-Metaphor Test}" "${MT_APP_VERSION:-}" "${MT_APP_VERSION_CODE:-}"
fi
find "$out/res" "$out/assets" -name '._*' -delete
"$llvm/bin/aarch64-linux-android28-clang" -fuse-ld=lld -std=c11 -O2 -g "-ffile-prefix-map=$HOME/=" "-ffile-prefix-map=$root/=" \
    "-ffile-prefix-map=$ndk/=ndk/" -Wall -Wextra -Werror -fPIC -shared -Wl,-soname,libbbpresent.so -Wl,-z,max-page-size=16384 \
    -Itools/android/present -Isrc tools/android/frontend/jni/bbpresent/{bbpresent,bbpause}.c -landroid -llog -lnativewindow -o "$out/lib/arm64-v8a/libbbpresent.so"
"$llvm/bin/llvm-strip" --strip-debug "$out/lib/arm64-v8a/libbbpresent.so"
shared=(FsUtil SafeWrite MiniJson Sfo NativeCpu AotBuild AotBuildService RecompAssets RuntimeInstaller RuntimeCleanup RebuildDialog
    PadBridge AudioBridge RumbleBridge BbPresent TouchControllerOverlay ButtonRemapDialog SettingsDialog CpuCores GraphicsRule FrameGenDialog MakoModel
    DriverManager AutoDriver BundledDrivers GpuFamily SaveBackup DocPath Dress)
sources=(); for c in "${shared[@]}"; do sources+=("$src/$c.java"); done
sources+=("$mt/Title.java" "$mt/MtDump.java" "$mt/MtPkg.java" "$mt/OldFolder.java" "$mt/CpuGroup.java" "$mt/Cheats.java" "$mt/DebugPage.java" "$mt/MtIme.java" "$mt/MtKeyboard.java" "$mt/MtAsk.java" "$mt/MtNotice.java" "$mt/PauseState.java" "$mt/GamePauser.java" "$mt/PauseLook.java" "$mt/GamePause.java" "$mt/HoldState.java" "$mt/MtHoldService.java" "$mt/MtUnpackService.java" "$mt/MtActivity.java" "$mt/ButtonNames.java")
sources+=("$mt/SaveStore.java" "$mt/SaveArchive.java" "$mt/SaveKeeper.java" "$mt/SaveGuard.java" "$mt/SaveSafStore.java" "$mt/SaveTree.java" "$mt/SaveSafTree.java" "$mt/SaveFolder.java" "$mt/SavesPage.java" "$mt/SaveScreen.java")
sources+=("$mt/UpdateProblem.java" "$mt/UpdateRules.java" "$mt/UpdateDownload.java" "$mt/UpdateNet.java" "$mt/UpdatePage.java" "$mt/Updates.java" "$mt/UpdateReceiver.java")
printf 'package com.ducvd89.metaphor;\n/** Made by tools/mt/build-apk.sh. */\nfinal class UpdateSource {\n    private UpdateSource() {}\n    static final String REPO="%s";\n    /** A test build that stands beside the other app (MT_APP_ID). */\n    static final boolean BESIDE=%s;\n}\n' "$update_repo" "$beside" > "$out/UpdateSource.java"
sources+=("$out/UpdateSource.java")
sources+=("$mt/GuideJson.java" "$mt/GuideMaker.java" "$mt/GuideBook.java" "$mt/GuideData.java" "$mt/GuidePages.java" "$mt/GuideScreen.java" "$mt/CanvasPainter.java" "$mt/GuideArt.java" "$mt/GuideOverlay.java" "$mt/GuideShow.java" "$mt/GuideStage.java" "$mt/GuideRate.java" "$mt/GuideSheets.java" "$mt/GameArchive.java" "$mt/GameBc7.java" "$mt/GameFonts.java")
sources+=("$mt/MtPage.java" "$mt/MtLook.java" "$mt/MtSheetView.java" "$mt/MtDress.java")
javac --release 8 -Xlint:-options -encoding utf-8 -classpath "$jar" -d "$out/classes" "${sources[@]}"
mapfile -t classes < <(find "$out/classes" -name '*.class' ! -name '._*')
"$bt/d8" --release --min-api 28 --lib "$jar" --output "$out/dex" "${classes[@]}"
"$bt/aapt" package -f -M "$out/AndroidManifest.xml" --debug-mode -S "$out/res" -A "$out/assets" -I "$jar" \
    -0 payload -0 zip -F "$out/unsigned.apk"
python3 -I - "$out" <<'PY'
import sys, zipfile
from pathlib import Path
out = Path(sys.argv[1])
with zipfile.ZipFile(out / 'unsigned.apk', 'a', compression=zipfile.ZIP_DEFLATED) as z:
    for p in sorted((out / 'dex').glob('[!.]*.dex')): z.write(p, p.name)
    for p in sorted((out / 'lib').rglob('[!.]*.so')): z.write(p, str(p.relative_to(out)))
PY
"$bt/zipalign" -f 4 "$out/unsigned.apk" "$out/aligned.apk"
key=${MT_KEYSTORE:-$final/test.keystore}
[[ -f $key ]] || keytool -genkeypair -keystore "$key" -storepass android -keypass android -alias test \
    -dname 'CN=Metaphor Android test build' -keyalg RSA -keysize 2048 -validity 10000
"$bt/apksigner" sign --ks "$key" --ks-pass pass:android --key-pass pass:android --out "$out/Metaphor-Android-debug.apk" "$out/aligned.apk"
"$bt/apksigner" verify "$out/Metaphor-Android-debug.apk"
"$bt/aapt" dump badging "$out/Metaphor-Android-debug.apk" | grep -q application-debuggable || { echo "The APK is not debuggable" >&2; exit 1; }
python3 -I tests/mt/check_apk.py "$out/Metaphor-Android-debug.apk" "$runtime"
nc "$out/Metaphor-Android-debug.apk" "$final/Metaphor-Android-debug.apk"
echo "APK: $final/Metaphor-Android-debug.apk (runtime: $runtime)"

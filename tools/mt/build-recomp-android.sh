#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds the Rebuild Tool of THIS repository (tools/recomp) for Android, on a Mac: the program the app runs on the phone to make libmtaot.so.
#   tools/mt/build-recomp-android.sh        (bash 4+; BB_JOBS, default 3)
# Downloads public sources over https (LLVM 23.1.3, zlib, zstd, mimalloc, FEX 2609.1) into out/recomp-android/deps and builds them with the NDK
# (the first run builds LLVM + LLD and takes long; later runs only rebuild the tool). Host llvm-tblgen: BB_HOST_LLVM (Homebrew llvm@23).
# Result: out/recomp-android/android/ (libbbrecomp.so, bundle/, licenses/, VERSION), which tools/mt/build-apk.sh puts into the APK.
set -euo pipefail
cd -- "$(dirname -- "$0")/../.."
root=$PWD
export BB_JOBS=${BB_JOBS:-3} COPYFILE_DISABLE=1
export BB_HOST_LLVM=${BB_HOST_LLVM:-/opt/homebrew/opt/llvm@23}
ndk=${BB_NDK:-$root/.local-deps/ndk29}
ndk=$(cd "$ndk" && pwd -P)
export BB_NDK=$ndk
work=$root/out/recomp-android
mkdir -p "$work"
# Sources and build folders need a file system of the Mac: on ExFAT macOS leaves "._name" files beside the sources, which CMake then compiles.
# Such a drive gets a sparse APFS image on it (never shown in the Finder), mounted only while this runs.
if [[ $(uname -s) == Darwin ]] && diskutil info "$(df -P "$work" | awk 'NR==2{print $1}')" | grep -qi exfat; then
    mnt=/Volumes/mt-recomp   # (a mount point on the ExFAT drive itself is refused)
    [[ -f $work/build.sparseimage ]] || hdiutil create -quiet -type SPARSE -size 40g -fs APFS -volname mt-recomp "$work/build.sparseimage"
    if ! mount | grep -qF " on $mnt "; then
        hdiutil attach -nobrowse "$work/build.sparseimage" >/dev/null
        mount | grep -qF " on $mnt " || { echo "The build image did not mount at $mnt" >&2; exit 1; }
        trap 'hdiutil detach -quiet "$mnt" || true' EXIT
    fi
    store=$mnt
else
    store=$work
fi
deps=$store/deps
recomp_out=$store/out
out=$store/android   # made here (strip writes through a mapping), then copied to $work/android and read back
LLVM_VER=23.1.3
[[ -x $BB_HOST_LLVM/bin/llvm-tblgen ]] || { echo "No llvm-tblgen in $BB_HOST_LLVM (BB_HOST_LLVM)" >&2; exit 1; }
# tools/recomp/out (FEX tree and build folders, where arm64/build.sh puts them) is a link into the same place.
mkdir -p "$recomp_out" "$deps/llvm/dl" "$deps/llvm/src" "$deps/deps/dl" "$deps/mimalloc"
[[ -L tools/recomp/out || ! -e tools/recomp/out ]] || { echo "tools/recomp/out is a folder: move it away (it becomes a link to $recomp_out)" >&2; exit 1; }
rm -f tools/recomp/out; ln -s "$recomp_out" tools/recomp/out
get() { [[ -f $1 ]] || { curl -fsSL -o "$1.part" "$2" && mv "$1.part" "$1"; }; }
src=$deps/llvm/src/llvm-project-$LLVM_VER.src
if [[ ! -f $src/.extracted ]]; then
    f=$deps/llvm/dl/llvm-project-$LLVM_VER.src.tar.xz
    get "$f" "https://github.com/llvm/llvm-project/releases/download/llvmorg-$LLVM_VER/llvm-project-$LLVM_VER.src.tar.xz"
    p=llvm-project-$LLVM_VER.src
    nice -n 10 tar -C "$deps/llvm/src" --exclude="$p/*/test" --exclude="$p/*/unittests" -xf "$f" \
        "$p/llvm" "$p/lld" "$p/cmake" "$p/third-party" "$p/libc" "$p/libunwind/include"
    touch "$src/.extracted"
fi
cp "$src/llvm/LICENSE.TXT" "$deps/llvm/LICENSE.TXT"
get "$deps/deps/dl/zlib-1.3.1.tar.xz" https://github.com/madler/zlib/releases/download/v1.3.1/zlib-1.3.1.tar.xz
get "$deps/deps/dl/zstd-1.5.7.tar.gz" https://github.com/facebook/zstd/releases/download/v1.5.7/zstd-1.5.7.tar.gz
if [[ ! -f $deps/mimalloc/mimalloc-3.6.0/src/static.c ]]; then
    get "$deps/mimalloc/mimalloc.tar.gz" https://github.com/microsoft/mimalloc/archive/refs/tags/v3.6.0.tar.gz
    tar -xf "$deps/mimalloc/mimalloc.tar.gz" -C "$deps/mimalloc"
fi
fex=$recomp_out/fex-src
[[ -f $fex/.bb-ready ]] || { BB_FEX_CACHE="$deps/FEX-git" bash tools/recomp/fetch-fex.sh "$root/tools/recomp/third_party/FEX" "$fex"; touch "$fex/.bb-ready"; }

BB_X86_DEPS=$deps bash tools/recomp/arm64/build.sh android

nbin=$ndk/toolchains/llvm/prebuilt/darwin-x86_64
[[ -d $nbin ]] || nbin=$ndk/toolchains/llvm/prebuilt/linux-x86_64
builtins=$(ls "$nbin"/lib/clang/*/lib/linux/libclang_rt.builtins-aarch64-android.a | head -n 1)
rm -rf "$out"; mkdir -p "$out/bundle" "$out/licenses"
"$nbin/bin/llvm-strip" -o "$out/libbbrecomp.so" tools/recomp/out/android-ndk/bb-recomp
chmod 755 "$out/libbbrecomp.so"
"$nbin/bin/clang" --target=aarch64-linux-android30 -O2 -fPIC -fvisibility=hidden -fno-stack-protector -ffp-contract=off \
    -c tools/recomp/helpers/bbr_x87_all.c -o "$out/bundle/helpers-aarch64.o"
"$nbin/bin/clang" --target=aarch64-linux-android30 -shared -nostdlib -Wl,-soname,libbbcpu.so -x c /dev/null -o "$out/bundle/libbbcpu-stub.so"
cp "$nbin/sysroot/usr/lib/aarch64-linux-android/30/libm.so" "$out/bundle/libm.so"
cp "$builtins" "$out/bundle/"
cp "$fex/LICENSE" "$out/licenses/FEX-MIT.txt"
cp "$deps/llvm/LICENSE.TXT" "$out/licenses/LLVM-Apache-2.0-with-LLVM-exception.txt"
cp "$deps/mimalloc/mimalloc-3.6.0/LICENSE" "$out/licenses/mimalloc-MIT.txt"
cp tools/recomp/helpers/NOTICE "$out/licenses/x87-helpers-NOTICE.txt"
cp tools/recomp/NOTICES "$out/licenses/NOTICES.txt"; cp tools/recomp/ADDITIONAL_TERMS.md "$out/licenses/ADDITIONAL_TERMS.md"
hash=$(git rev-parse --short=12 HEAD)
[[ -z $(git status --porcelain --untracked-files=no -- tools/recomp) ]] || hash=$hash-dirty
abi=$(sed -n 's/.*kBbrAbiVersion = \([0-9]*\);.*/\1/p' tools/recomp/src/version.h)
[[ $abi =~ ^[0-9]+$ ]] || { echo 'No kBbrAbiVersion in tools/recomp/src/version.h' >&2; exit 1; }
printf 'bb-recomp 1.3.0\ngit %s\nabi_version %s\nllvm %s\ntarget aarch64-linux-android30 (NDK, bionic, dynamic PIE), --target aarch64 only\n' \
    "$hash" "$abi" "$LLVM_VER" > "$out/VERSION"
needed=$("$nbin/bin/llvm-readelf" -d "$out/libbbrecomp.so" | sed -n 's/.*Shared library: \[\(.*\)\]/\1/p' | sort | tr '\n' ' ')
[[ $needed == "libc.so libdl.so libm.so " ]] || { echo "libbbrecomp.so needs unexpected libraries: $needed" >&2; exit 1; }
rm -rf "${work:?}/android"
python3 -I tools/mt/nccopy.py "$out" "$work/android"
echo "Built $work/android"

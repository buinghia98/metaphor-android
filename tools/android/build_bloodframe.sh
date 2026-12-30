#!/usr/bin/env bash
# Bloodframe, this port's frame generation engine for the Bionic game process (Lossless Scaling LSFG 3.1, from
# 2.0 the experimental MAKO-FG backend, and the experimental LSFG 4.0 one):
# libbloodframe.so. It lives in its own repository, https://github.com/ducvd89/bloodframe (MIT; it carries
# the history of GameNative's MIT lsfg-vk Android fork it is based on, lsfg-vk 1.0 by PancakeTAS), and is
# built here at a pinned commit with that repository's build-android.sh. Not a Vulkan layer: a single shared
# library with the small C API of bb_lsfg.h; libbbgpu dlopen()s it only when frame generation is on
# (gpu/shadps4/video_core/renderer_vulkan/vk_lsfg.cpp).
# Lossless Scaling's shaders come from the player's own Lossless.dll at run time, never the APK; the MAKO-FG
# model files are downloaded by the app when the player opts in (MakoModel.java), never the APK either.
# Output: out/bionic/lib/libbloodframe.so and out/bionic/licenses/bloodframe-*.LICENSE*, bloodframe-source.txt;
# build_bionic.sh runs this, build_release_runtime.py packages them.
# tools/android/lsfg/bb_lsfg.h is the game's copy of the C API header (libbbgpu is built before this runs); this script fails when it differs from the
# header of the pinned commit, so a pin bump must copy android/bb_lsfg.h over it.
# Prerequisite: tools/android/build_bionic_deps.sh (the NDK).
#
# A local source folder instead of the download: BB_BLOODFRAME_SRC=<folder of a Bloodframe checkout, with its
# thirdparty/pe-parse and thirdparty/volk filled>. The folder is only read: the pinned commit is exported from it into the
# output folder (a folder that is not a git checkout is copied as it is, with a warning) and built with CMake there.
# BB_BLOODFRAME_OUT: the output folder (default out/bionic). BB_NDK: the NDK. BB_JOBS: compile jobs.
# The Metaphor build (docs/mt/framegen.md) runs:
#   BB_BLOODFRAME_SRC=<folder> BB_BLOODFRAME_OUT=$PWD/out/bloodframe BB_JOBS=3 tools/android/build_bloodframe.sh
set -euo pipefail
cd -- "$(dirname -- "$0")/../.."
. tools/android/host.sh
BLOODFRAME_REPO=https://github.com/ducvd89/bloodframe.git
BLOODFRAME_COMMIT=2eff8c871a7dadc59dc42afd2ebaac9b6c4def79
root=$PWD/.local-deps/android
src=$root/src/bloodframe
ndk=${BB_NDK:-$root/sdk/ndk/29.0.14206865}
[[ -n ${BB_NDK:-} || -d $ndk ]] || ndk=$PWD/.local-deps/ndk29
api=${BB_ANDROID_API:-30}
J=${BB_JOBS:-$(host_jobs)}
out=${BB_BLOODFRAME_OUT:-$PWD/out/bionic}
build=$out/bloodframe-build
[[ -f $ndk/build/cmake/android.toolchain.cmake ]] || { echo "No NDK: $ndk (tools/android/build_bionic_deps.sh)" >&2; exit 1; }
# Bloodframe 2.0 compiles its MAKO-FG backend's shaders on the host (shell.nix has glslang).
command -v glslangValidator >/dev/null || [[ ! -x /opt/homebrew/bin/glslangValidator ]] || PATH=$PATH:/opt/homebrew/bin
command -v glslangValidator >/dev/null || { echo "No glslangValidator on PATH (Bloodframe 2.0 needs it; nix-shell provides it)" >&2; exit 1; }
local_src=${BB_BLOODFRAME_SRC:-}
if [[ -n $local_src ]]; then
    [[ -f $local_src/android/CMakeLists.txt ]] || { echo "BB_BLOODFRAME_SRC is not a Bloodframe source folder" >&2; exit 1; }
    for part in thirdparty/pe-parse/pe-parser-library thirdparty/volk/CMakeLists.txt thirdparty/dxbc/CMakeLists.txt; do
        [[ -e $local_src/$part ]] || { echo "BB_BLOODFRAME_SRC has no $part (git submodule update --init)" >&2; exit 1; }
    done
    src=$out/bloodframe-src
    rm -rf "$src"
    mkdir -p "$src"
    copy() { rsync -rlt --exclude=.git --exclude=.DS_Store --exclude='._*' "$@"; }
    # --no-optional-locks: nothing is written into the source folder.
    if git --no-optional-locks -C "$local_src" cat-file -e "$BLOODFRAME_COMMIT^{commit}" 2>/dev/null; then
        git --no-optional-locks -C "$local_src" archive "$BLOODFRAME_COMMIT" | tar -x -C "$src"
        for sub in thirdparty/pe-parse thirdparty/volk; do
            mkdir -p "$src/$sub"
            copy "$local_src/$sub/" "$src/$sub/"
        done
        source_note=$BLOODFRAME_COMMIT
    else
        echo "Warning: the local source has no commit $BLOODFRAME_COMMIT: building the folder as it is" >&2
        copy --exclude=/out --exclude=/build "$local_src/" "$src/"
        source_note=local
    fi
    find "$src" -name '._*' -delete
else
    if [[ ! -d $src/.git ]]; then
        mkdir -p "$root/src"
        git clone -q "$BLOODFRAME_REPO" "$src" ||
            { echo "Cannot clone $BLOODFRAME_REPO (network?)" >&2; exit 1; }
    fi
    # The pinned commit need not be on main (LSFG 4.0 is on the test branch): ask for it by its hash, else for every branch.
    git -C "$src" cat-file -e "$BLOODFRAME_COMMIT^{commit}" 2>/dev/null ||
        git -C "$src" fetch -q origin "$BLOODFRAME_COMMIT" 2>/dev/null ||
        git -C "$src" fetch -q origin '+refs/heads/*:refs/remotes/origin/*'
    # dxbc was a submodule before Bloodframe 50d1e31 vendored it (its upstream repository was deleted): a tree that
    # still has the submodule checked out blocks the checkout, and the commit brings the same files back.
    if [[ -e $src/thirdparty/dxbc/.git ]]; then
        git -C "$src" submodule deinit -q -f thirdparty/dxbc 2>/dev/null || true
        rm -rf "$src/thirdparty/dxbc"
    fi
    git -C "$src" -c advice.detachedHead=false checkout -q "$BLOODFRAME_COMMIT"
    [[ $(git -C "$src" rev-parse HEAD) == "$BLOODFRAME_COMMIT" ]] ||
        { echo "$src is not at $BLOODFRAME_COMMIT" >&2; exit 1; }
fi
cmp -s "$src/android/bb_lsfg.h" tools/android/lsfg/bb_lsfg.h ||
    { echo "tools/android/lsfg/bb_lsfg.h differs from $src/android/bb_lsfg.h (the pinned commit)" >&2; exit 1; }
# A build tree made from another source (an older layout) is not reused.
if [[ -f $build/CMakeCache.txt ]] && ! grep -qx "CMAKE_HOME_DIRECTORY:INTERNAL=$src" "$build/CMakeCache.txt"; then
    rm -rf "$build"
fi
if [[ -n $local_src ]]; then
    # build-android.sh needs a git checkout and Linux tools: the same steps with CMake alone.
    llvm=$(ndk_llvm "$ndk")
    mkdir -p "$out/lib" "$out/licenses"
    # --no-mmap-output-file: what lld writes through a mapping is lost on an ExFAT drive (the file is all zeros).
    if [[ ! -f $build/build.ninja ]]; then
        rm -rf "$build"
        run cmake -S "$src" -B "$build" -G Ninja -DBLOODFRAME=ON \
            -DCMAKE_TOOLCHAIN_FILE="$ndk/build/cmake/android.toolchain.cmake" -DANDROID_ABI=arm64-v8a \
            -DANDROID_PLATFORM=android-$api -DANDROID_STL=c++_shared -DCMAKE_BUILD_TYPE=Release \
            "-DCMAKE_C_FLAGS=-ffile-prefix-map=$src/=" "-DCMAKE_CXX_FLAGS=-ffile-prefix-map=$src/=" \
            -DCMAKE_SHARED_LINKER_FLAGS=-Wl,--no-mmap-output-file \
            > "$build.log" 2>&1 || { tail -30 "$build.log" >&2; rm -rf "$build"; exit 1; }
    fi
    run cmake --build "$build" -j "$J" --target bloodframe >> "$build.log" 2>&1 ||
        { grep -E "error|FAILED" "$build.log" | tail -40 >&2; exit 1; }
    built=$(find "$build" -name libbloodframe.so -print -quit)
    [[ -n $built ]] || { echo "libbloodframe.so was not built, see $build.log" >&2; exit 1; }
    # llvm-strip writes through a mapping too: on the internal disk, then copy.
    tmp=$(mktemp -d)
    trap 'rm -rf "$tmp"' EXIT
    "$llvm/bin/llvm-strip" --strip-debug -o "$tmp/libbloodframe.so" "$built"
    cp -f "$tmp/libbloodframe.so" "$out/lib/libbloodframe.so"
    [[ $(head -c 4 "$out/lib/libbloodframe.so" | od -An -tx1 | tr -d ' ') == 7f454c46 ]] ||
        { echo "Broken output: $out/lib/libbloodframe.so" >&2; exit 1; }
    cp "$src/LICENSE.md" "$out/licenses/bloodframe-lsfg-vk.LICENSE.md"
    cp "$src/thirdparty/dxbc/LICENSE.md" "$out/licenses/bloodframe-dxbc.LICENSE"
    cp "$src/thirdparty/pe-parse/LICENSE" "$out/licenses/bloodframe-pe-parse.LICENSE"
    cp "$src/thirdparty/volk/LICENSE.md" "$out/licenses/bloodframe-volk.LICENSE.md"
    printf 'Bloodframe %s: lsfg-vk 1.0 by PancakeTAS (MIT) via GameNative'"'"'s lsfg-vk-android by Ragnarok93 (MIT)\n' \
        "${source_note:0:12}" > "$out/licenses/bloodframe-source.txt"
    echo "Bloodframe ${source_note:0:12}: $out/lib/libbloodframe.so"
    exit 0
fi
script=$src/build-android.sh
if [[ $host_os == Darwin ]]; then
    # The pinned build-android.sh is written for Linux (nproc, GNU realpath -m, the NDK's linux-x86_64 toolchain): a
    # copy beside it (it runs from its own directory; untracked, rewritten each time) uses macOS's equivalents and
    # GNU realpath from Homebrew's coreutils (tools/android/macos/setup.sh installs it).
    command -v grealpath >/dev/null || { echo "No grealpath on PATH (brew install coreutils)" >&2; exit 1; }
    script=$src/build-android.macos.sh
    sed -e 's|\$(nproc)|$(sysctl -n hw.ncpu)|' -e 's|realpath -m|grealpath -m|g' \
        -e "s|toolchains/llvm/prebuilt/linux-x86_64|toolchains/llvm/prebuilt/darwin-x86_64|" \
        "$src/build-android.sh" > "$script"
    chmod +x "$script"
fi
run "$script" --ndk "$ndk" --api "$api" --out "$out" --build-dir "$build" --jobs "$J"

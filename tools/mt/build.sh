#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Build the game process for Metaphor (Android arm64) on an Apple Silicon Mac. See docs/mt/build.md.
#   tools/mt/build.sh [all|cpu|gpu|runtime|probe]     (default: all = probe, symbol check, out/device)
# MT_JOBS (3) compile jobs. BB_ANDROID_LTO=0: no ThinLTO (much faster link). MT_PREFIX: a dependency
# prefix that another worktree already made (read only). MT_PGO=generate|use: profile-guided build of libbbgpu
# with the profile in MT_PGO_DIR (default out/pgo; docs/mt/perf.md).
set -euo pipefail
cd -- "$(dirname -- "$0")/../.."
root=$PWD
what=${1:-all}
case $what in all|cpu|gpu|runtime|probe) ;; *) echo "usage: $0 [all|cpu|gpu|runtime|probe]" >&2; exit 2 ;; esac
export PATH=/opt/homebrew/bin:$PATH
export COPYFILE_DISABLE=1
jobs=${MT_JOBS:-3}
api=30
deps=$root/.local-deps
ndk=$deps/ndk29
bb=$deps/bb-android
headers=$deps/bb-root/usr
# The NDK's host toolchain folder: darwin-x86_64 on a Mac, linux-x86_64 on Linux.
prebuilt=$ndk/toolchains/llvm/prebuilt/darwin-x86_64
[[ -d $prebuilt ]] || prebuilt=$ndk/toolchains/llvm/prebuilt/linux-x86_64
llvm=$prebuilt/bin
for tool in cmake ninja glslang pkg-config rsync python3; do
    command -v "$tool" >/dev/null || { echo "Missing tool: $tool" >&2; exit 1; }
done
[[ -x $llvm/clang && -d $bb/bionic-prefix && -d $headers/share/cmake/magic_enum ]] \
    || { echo "Missing NDK or ready libraries under .local-deps" >&2; exit 1; }
[[ -e out ]] || { echo "No out/ folder (a link to the external drive)" >&2; exit 1; }

# The third-party prefix, copied: its .pc and .cmake files name the folder they were built in.
prefix=${MT_PREFIX:-$root/out/bionic-prefix}
if [[ ! -f $prefix/.mt-ready ]]; then
    [[ -z ${MT_PREFIX:-} ]] || { echo "MT_PREFIX is not a ready prefix: $prefix" >&2; exit 1; }
    echo "== copying the dependency prefix"
    mkdir -p "$prefix"
    rsync -rlt --exclude='._*' --exclude=.DS_Store "$bb/bionic-prefix/" "$prefix/"
    old=$(sed -n 's/^prefix=//p' "$prefix/lib/pkgconfig/libxxhash.pc")
    { grep -rIl --exclude='._*' -F "$old" "$prefix/lib/pkgconfig" "$prefix/lib/cmake" "$prefix/share" || true; } |
        while IFS= read -r file; do
            OLD=$old NEW=$prefix perl -pi -e 's/\Q$ENV{OLD}\E/$ENV{NEW}/g' "$file"
        done
    touch "$prefix/.mt-ready"
fi

# The submodules, and this port's changes to FSR-Vulkan (gpu/patches), applied once as build.sh does.
if [[ ! -f gpu/third_party/fsr-vulkan/CMakeLists.txt || ! -f gpu/third_party/imgui/imgui.h ||
      ! -f third_party/LibAtrac9/C/src/libatrac9.h ]]; then
    git submodule update --init gpu/third_party/fsr-vulkan gpu/third_party/imgui third_party/LibAtrac9
fi
for patch in gpu/patches/fsr-vulkan/*.patch; do
    git -C gpu/third_party/fsr-vulkan apply --reverse --check "$root/$patch" 2>/dev/null && continue
    echo "== applying $(basename "$patch")"
    git -C gpu/third_party/fsr-vulkan apply "$root/$patch"
done

build=$root/out/build
log=$root/out/mt-build.log
export PKG_CONFIG_PATH=$prefix/lib/pkgconfig:$prefix/share/pkgconfig
export PKG_CONFIG_LIBDIR=$PKG_CONFIG_PATH
lto=ON; [[ ${BB_ANDROID_LTO:-1} == 0 ]] && lto=OFF
map="-ffile-prefix-map=$root/="
pgo=${MT_PGO:-off}; pgo_dir=${MT_PGO_DIR:-$root/out/pgo}
# Left out: online play (BB_NET), DLSS, the MAKO model, texture packs, the PKG installer and bb-prepare. FSR 4 is
# never built for Android. FSR 3.1, GSR 2 and TAA are part of libbbgpu; libbloodframe.so (frame generation,
# loaded only when on) has its own script.
if ! cmake -S tools/mt -B "$build" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$ndk/build/cmake/android.toolchain.cmake" -DANDROID_ABI=arm64-v8a \
    -DANDROID_PLATFORM=android-$api -DANDROID_STL=c++_shared -DCMAKE_BUILD_TYPE=RelWithDebInfo \
    "-DCMAKE_C_FLAGS=$map" "-DCMAKE_CXX_FLAGS=$map" \
    "-DCMAKE_SHARED_LINKER_FLAGS=-Wl,--no-mmap-output-file -Wl,--thinlto-jobs=$jobs" \
    "-DCMAKE_EXE_LINKER_FLAGS=-Wl,--no-mmap-output-file" \
    "-DBB_PGO=$pgo" "-DBB_PGO_DIR=$pgo_dir" -DBB_LTO=$lto -DBB_NET=OFF \
    -DMT_PREFIX="$prefix" \
    "-DCMAKE_FIND_ROOT_PATH=$prefix;$headers" -DCMAKE_FIND_ROOT_PATH_MODE_PACKAGE=BOTH \
    -DCMAKE_FIND_ROOT_PATH_MODE_INCLUDE=BOTH "-DCMAKE_PREFIX_PATH=$prefix;$headers" \
    -Dmagic_enum_DIR="$headers/share/cmake/magic_enum" \
    -Dtsl-robin-map_DIR="$headers/share/cmake/tsl-robin-map" \
    -DVulkanMemoryAllocator_DIR="$headers/share/cmake/VulkanMemoryAllocator" \
    -DBoost_DIR="$headers/lib/cmake/Boost-1.92.0" \
    -Dboost_headers_DIR="$headers/lib/cmake/boost_headers-1.92.0" > "$log" 2>&1; then
    tail -30 "$log" >&2; exit 1
fi
case $what in
    cpu) target=bbcpu ;; gpu) target=bbgpu ;; runtime) target=bbruntime ;; *) target=bb-probe ;;
esac
echo "== building $target (log: out/mt-build.log)"
if ! nice -n 10 ninja -C "$build" -j "$jobs" "$target" > "$log" 2>&1; then
    { grep -E -A4 'error:|^FAILED|ninja: error' "$log" || tail -30 "$log"; } | head -60 >&2; exit 1
fi
# What lld writes through a mapping is lost on the external drive (ExFAT): such a file is all zeros.
elf_ok() { [[ $(head -c 4 "$1" | xxd -p) == 7f454c46 ]] && "$llvm/llvm-readelf" -h -S "$1" >/dev/null 2>&1; }
for file in "$build/libbbcpu.so" "$build/gpu/libbbgpu.so" "$build/bb-probe"; do
    [[ ! -f $file ]] || elf_ok "$file" || { echo "Broken output (delete it and build again): $file" >&2; exit 1; }
done
[[ $what == all ]] || { echo "Built $target"; exit 0; }

# The device folder. Libraries without debug data; the full ones stay in out/build for symbols.
data=$root/data
aot=${MT_AOT:-$data/out/libmtaot.so}
for file in "$aot" "$data/out/boot-linked.bin" "$data/game/sce_sys/param.sfo"; do
    [[ -f $file ]] || { echo "Missing: ${file#"$root"/}" >&2; exit 1; }
done
elf_ok "$aot" || { echo "The translated library is not a valid ELF file (link it with ld.lld --no-mmap-output-file): $aot" >&2; aot_bad=1; }
dev=$root/out/device
mkdir -p "$dev/bin" "$dev/lib" "$dev/data"
# llvm-strip writes through a mapping too: strip on the internal disk, then copy.
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
# stripped <built file> <place in the device folder>
stripped() { "$llvm/llvm-strip" --strip-debug -o "$tmp/file" "$1"; cp -f "$tmp/file" "$2"; elf_ok "$2"; }
stripped "$build/bb-probe" "$dev/bin/bb-probe"
stripped "$build/gpu/libbbgpu.so" "$dev/lib/libbbgpu.so"
stripped "$build/libbbcpu.so" "$dev/lib/libbbcpu.so"
cp -f "$prebuilt/sysroot/usr/lib/aarch64-linux-android/libc++_shared.so" "$dev/lib/"
if [[ -z ${aot_bad:-} ]]; then cp -f "$aot" "$dev/lib/libmtaot.so"; else rm -f "$dev/lib/libmtaot.so"; fi
rsync -rt "$data/out/boot-linked.bin" "$dev/data/"
python3 -B scripts/content_profile.py "$data/game" --out "$dev/data" >/dev/null
rm -f "$dev/data/content-profile.json"
# Executable, modules and param.sfo alone: the game folder when none is given to run-on-device.sh.
rsync -rtL --exclude='._*' "$data/game/" "$dev/game/"

# Frame generation (docs/mt/framegen.md): built from a local Bloodframe source folder (read only) when
# build_bloodframe.sh can do that; BB_BLOODFRAME_SO names a ready library instead.
bloodframe=${BB_BLOODFRAME_SO:-$root/out/bloodframe/lib/libbloodframe.so}
source=${BB_BLOODFRAME_SRC:-$bb/src/bloodframe}
if [[ -z ${BB_BLOODFRAME_SO:-} && -d $source ]] && grep -q BB_BLOODFRAME_SRC tools/android/build_bloodframe.sh; then
    echo "== building libbloodframe.so"
    BB_BLOODFRAME_SRC=$source BB_BLOODFRAME_OUT=$root/out/bloodframe BB_JOBS=$jobs BB_NDK=$ndk \
        "$BASH" tools/android/build_bloodframe.sh
fi
if [[ -f $bloodframe ]]; then
    stripped "$bloodframe" "$dev/lib/libbloodframe.so"; outputs_extra=("$dev/lib/libbloodframe.so")
else
    rm -f "$dev/lib/libbloodframe.so"; outputs_extra=()
    echo "No libbloodframe.so: without frame generation"
fi

# Every undefined symbol must come from the NDK, our libraries or (runtime_* of libbbgpu) bb-probe.
sysroot=$prebuilt/sysroot/usr/lib/aarch64-linux-android/$api
outputs=("$dev/bin/bb-probe" "$dev/lib/libbbgpu.so" "$dev/lib/libbbcpu.so")
provided=$root/out/provided-symbols.txt
{ "$llvm/llvm-nm" -D --defined-only "${outputs[@]}" "$dev/lib/libc++_shared.so" \
    "$sysroot"/{libc,libm,libdl,liblog,libandroid,libnativewindow,libz}.so 2>/dev/null |
    awk 'NF>=3 {print $3}' | sed 's/@.*//'; } | LC_ALL=C sort -u > "$provided"
fail=0
for file in "${outputs[@]}" ${outputs_extra[@]+"${outputs_extra[@]}"}; do
    missing=$("$llvm/llvm-nm" -D --undefined-only "$file" | awk '$1=="U" {print $2}' | sed 's/@.*//' |
        LC_ALL=C sort -u | LC_ALL=C comm -23 - "$provided")
    [[ -z $missing ]] || { echo "Unresolved in ${file##*/}:"; echo "$missing"; fail=1; }
done
(( fail == 0 )) || exit 1
[[ -z ${aot_bad:-} ]] || { echo "out/device is built except libmtaot.so" >&2; exit 3; }
echo "Built out/device"
du -sh "$dev" | cut -f1

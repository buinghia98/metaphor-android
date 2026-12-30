#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Linux host: the .local-deps paths that tools/mt/build.sh expects, as links (all ignored by git), and out/.
#   tools/mt/linux-links.sh <NDK r29> <deps folder>
# <deps folder> holds android/ (build_bionic_deps.sh writes there), root/usr (magic_enum 0.9.7, tsl-robin-map,
# VulkanMemoryAllocator, Boost 1.92.0 headers) and src/.
set -euo pipefail
[[ $# == 2 ]] || { echo "usage: $0 <ndk> <deps>" >&2; exit 2; }
ndk=$(realpath "$1") deps=$(realpath "$2")
cd -- "$(dirname -- "$0")/../.."
mkdir -p "$deps/android" "$deps/root" "$deps/src" .local-deps out
ln -sfn "$deps/android" .local-deps/android
ln -sfn android .local-deps/bb-android
ln -sfn "$deps/root" .local-deps/bb-root
ln -sfn "$deps/src" .local-deps/src
ln -sfn "$ndk" .local-deps/ndk29

#!/usr/bin/env bash
# tests/test_vs_position.cpp with the recompiler's decoder, on the host. Needs Homebrew's fmt.
set -euo pipefail
cd -- "$(dirname -- "$0")/.."
mkdir -p out/mac
brew=${HOMEBREW_PREFIX:-/opt/homebrew}
ps=gpu/shadps4
c++ -std=c++23 -O2 -w -DMAGIC_ENUM_NO_CHECK_OUT_OF_RANGE -Itools/shader_host/compat -Igpu/shim \
    -Igpu -I$ps -Igpu/third_party/gcn/include -isystem "$brew/include" \
    tests/test_vs_position.cpp $ps/video_core/renderer_vulkan/vk_vs_position.cpp \
    $ps/shader_recompiler/frontend/{decode,format,instruction}.cpp tools/shader_host/stubs.cpp \
    -L"$brew/lib" -lfmt -o out/mac/test_vs_position
out/mac/test_vs_position

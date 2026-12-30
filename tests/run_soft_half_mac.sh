#!/usr/bin/env bash
# BB_SOFT_HALF's math and shaders on the Mac (MoltenVK, offscreen). Needs glslang, Vulkan headers, loader
# and MoltenVK (Homebrew). Output goes to out/mac.
set -euo pipefail
cd -- "$(dirname -- "$0")/.."
mkdir -p out/mac/soft
brew=${HOMEBREW_PREFIX:-/opt/homebrew}
shaders=gpu/shadps4/video_core/host_shaders
compile() { glslang --target-env vulkan1.2 -o "out/mac/soft/$2" "$1" >/dev/null; }
compile "$shaders/fs_tri.vert" fs_tri.spv
compile "$shaders/soft_depth.frag" soft_depth.spv
compile "$shaders/soft_up.frag" soft_up.spv
compile tests/soft_half_quad.vert quad.vert.spv
compile tests/soft_half_quad.frag quad.frag.spv
c++ -std=c++20 -O1 -Wall -Igpu/shim -Igpu/shadps4 -I"$brew/include" tests/test_soft_half.cpp -o out/mac/soft/math-test
out/mac/soft/math-test
c++ -std=c++20 -O2 -Wall -Wextra -Wno-missing-field-initializers -I"$brew/include" \
    tests/test_soft_half_mac.cpp -L"$brew/lib" -lvulkan -o out/mac/soft/gpu-test
out/mac/soft/gpu-test out/mac/soft

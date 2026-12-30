#!/usr/bin/env bash
# The scene-upscale math, detector and shaders on the Mac (MoltenVK, offscreen). Needs glslang,
# Vulkan headers, loader and MoltenVK (Homebrew). Output goes to out/mac.
set -euo pipefail
cd -- "$(dirname -- "$0")/.."
mkdir -p out/mac
brew=${HOMEBREW_PREFIX:-/opt/homebrew}
for s in scene_motion taau scene_output scene_write gsr2_convert gsr2_upscale scene_sides scene_moved; do
    glslang --target-env vulkan1.2 -o "out/mac/$s.spv" "gpu/shadps4/video_core/host_shaders/$s.comp" >/dev/null
done
c++ -std=c++20 -O2 -Wall -Wextra -Igpu/shadps4 tests/test_scene_math.cpp -o out/mac/scene-math-test
out/mac/scene-math-test
c++ -std=c++20 -O2 -Wall -Wextra -Wno-missing-field-initializers -Igpu/shadps4 -I"$brew/include" \
    tests/test_taau_mac.cpp -L"$brew/lib" -lvulkan -o out/mac/taau-test
out/mac/taau-test out/mac

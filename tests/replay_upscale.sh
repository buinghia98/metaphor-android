#!/usr/bin/env bash
# A recording of the game's upscaler inputs (upscaler-record-<n>.bin, record_format.h) through GSR 2,
# TAAU and FSR 3.1 on the Mac: tests/replay_upscale.sh <file>. Keep recordings out of the repository.
# FSR 3.1 is built once into out/mac/fsr (needs cmake and ninja; BB_REPLAY_FSR=0 leaves it out).
set -euo pipefail
file=$(cd -- "$(dirname -- "$1")" && pwd)/$(basename -- "$1")
cd -- "$(dirname -- "$0")/.."
mkdir -p out/mac
brew=${HOMEBREW_PREFIX:-/opt/homebrew}
for s in scene_motion taau scene_output scene_write gsr2_convert gsr2_upscale scene_sides scene_moved; do
    glslang --target-env vulkan1.2 -o "out/mac/$s.spv" "gpu/shadps4/video_core/host_shaders/$s.comp" >/dev/null
done
fsr=()
if [ "${BB_REPLAY_FSR:-1}" = 1 ]; then
    cmake -S gpu/third_party/fsr-vulkan -B out/mac/fsr -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DFFX_VK_PORTABLE_BUILD_TESTS=OFF -DFFX_VK_PORTABLE_BUILD_PROBE=OFF >/dev/null
    cmake --build out/mac/fsr --target ffx_vulkan_portable -j 4 >/dev/null
    fsr=(-DWITH_FSR -Igpu/third_party/fsr-vulkan/include out/mac/fsr/libffx_vulkan_portable.a
         out/mac/fsr/libffx_vulkan_fsr3_host_1_1_4.a out/mac/fsr/libffx_vulkan_fsr3_vk_backend_1_1_4.a
         out/mac/fsr/libffx_vulkan_fsr3_host_1_1_4.a)
fi
c++ -std=c++20 -O2 -Wall -Wno-missing-field-initializers -Igpu/shadps4 -I"$brew/include" \
    tests/test_taau_mac.cpp ${fsr[@]+"${fsr[@]}"} -L"$brew/lib" -lvulkan -o out/mac/replay
out/mac/replay out/mac replay "$file"

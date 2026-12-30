#!/usr/bin/env bash
# The scene targets (vk_scene_resolution.cpp, with the runtime's clears and layouts) on the Mac:
# MoltenVK, offscreen. Needs a prior Android build for its generated headers (out/build) and
# Homebrew's boost, fmt, Vulkan loader and MoltenVK. Output goes to out/mac.
set -euo pipefail
cd -- "$(dirname -- "$0")/.."
mkdir -p out/mac/obj out/mac/xxhash
cp .local-deps/bb-android/bionic-prefix/include/xxhash.h out/mac/xxhash/
brew=${HOMEBREW_PREFIX:-/opt/homebrew}
g=gpu
v=$g/shadps4/video_core
flags=(-std=gnu++23 -O1 -w -include tests/mac/linux_compat.h -DIMGUI_IMPL_VULKAN_NO_PROTOTYPES -Itests/mac -I$g/shim -I$g/layer
    -I$g/games -I$g/cp -I$g/shadps4 -Iout/build/gpu/include -I$g/third_party/gcn/include
    -I$g/third_party/half/include -I$g/third_party/imgui -I$g -isystem .local-deps/bb-root/usr/include -isystem out/mac/xxhash
    -isystem "$brew/include" -Iout/mac)
# MoltenVK has no robustBufferAccess2: a copy of the instance that takes what is there, as for Mali.
sed -e 's/if (IsMali()) {/if (true) {/' \
    -e 's/ASSERT_MSG(robustness2_features.nullDescriptor,/ASSERT_MSG(true,/' \
    -e 's/\.nullDescriptor = true/.nullDescriptor = robustness2_features.nullDescriptor/' $v/renderer_vulkan/vk_instance.cpp > out/mac/vk_instance.cpp
# The facing test's shaders (test_scene_resolution.cpp).
printf '#version 450\nlayout(push_constant) uniform P { vec2 p[4]; };\nvoid main() { gl_Position = vec4(p[gl_VertexIndex], 0.0, 1.0); }\n' > out/mac/facing.vert
printf '#version 450\nlayout(location = 0) out vec4 c;\nvoid main() { c = vec4(1.0); }\n' > out/mac/facing.frag
"$brew/bin/glslc" -mfmt=num out/mac/facing.vert -o out/mac/facing_vert.inc
"$brew/bin/glslc" -mfmt=num out/mac/facing.frag -o out/mac/facing_frag.inc
objects=()
for f in tests/test_scene_resolution.cpp tests/test_gpu_runtime_stubs.cpp $g/shim/vk_driver_loader.cpp \
    out/mac/vk_instance.cpp \
    $v/renderer_vulkan/{vk_platform,vk_scheduler,vk_runtime,vk_scene_resolution}.cpp \
    $v/renderer_vulkan/{vk_resource_pool,vk_semaphore,vk_staging_buffer_pool,vk_shader_util}.cpp \
    $v/texture_cache/{image,image_view,image_info,blit_helper}.cpp \
    $v/renderer_vulkan/{vk_common,vk_breadcrumbs}.cpp $v/amdgpu/{tiling,pixel_format}.cpp \
    $g/shim/common/assert.cpp $g/shim/common/logging/log.cpp $g/shim/bbport_copy.cpp \
    $g/shim/{bbport_perf,bbport_gpu_floor,bbport_wait_trace,bbport_place}.cpp $g/shadps4/common/{thread,path_util}.cpp \
    $v/renderer_vulkan/{liverpool_to_vk,vk_barrier_tracker,vk_dlss,vk_gpu_profiler}.cpp \
    $v/buffer_cache/{buffer,vram_pressure}.cpp $v/texture_cache/host_compatibility.cpp $g/shadps4/common/number_utils.cpp; do
    o=out/mac/obj/$(basename "$f" .cpp).o
    objects+=("$o")
    c++ "${flags[@]}" -c "$f" -o "$o" &
    while [ "$(jobs -r | wc -l)" -ge 4 ]; do sleep 1; done
done
wait
# What the parts not built here would give.
cat > out/mac/scene_stubs.cpp <<'STUBS'
#include "bbport_guest_memory.h"
#include "video_core/buffer_cache/buffer.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/texture_cache/texture_cache.h"
namespace Libraries::Kernel {
int sceKernelIsNeoMode() { return 0; }
}
namespace BbGuestMemory {
bool LayerMemory() { return false; }
bool Uma() { return false; }
vk::ExternalMemoryHandleTypeFlagBits HandleType() { return {}; }
}
namespace VideoCore {
namespace Detail {
bool ComputeGuestInPlace() { return false; }
}
void DisableGuestInPlace() {}
void TextureCache::NoteVramShort() {}
}
STUBS
c++ "${flags[@]}" -c out/mac/scene_stubs.cpp -o out/mac/obj/scene_stubs.o
# The runtime's hashing, from the header alone (Homebrew may have no libxxhash).
printf '#define XXH_STATIC_LINKING_ONLY\n#define XXH_IMPLEMENTATION\n#include <xxhash.h>\n' > out/mac/xxhash.c
cc -O2 -Iout/mac/xxhash -c out/mac/xxhash.c -o out/mac/obj/xxhash.o
objects+=(out/mac/obj/xxhash.o)
objects+=(out/mac/obj/scene_stubs.o)
c++ "${objects[@]}" -L"$brew/lib" -Wl,-U,_runtime_restarting -lfmt -lvulkan -o out/mac/scene-resolution-test
BB_VULKAN_DRIVER=${BB_VULKAN_DRIVER:-$brew/lib/libMoltenVK.dylib} out/mac/scene-resolution-test

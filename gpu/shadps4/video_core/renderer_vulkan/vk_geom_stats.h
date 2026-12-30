// SPDX-License-Identifier: GPL-2.0-or-later
// bbport BB_GEOM_STATS=1 (diagnostics, Metaphor): what the geometry of a frame is made of, to
// decide what is worth culling or keeping: shadow draws outside the light's view or unchanged
// since the frame before, skinning dispatches whose result no draw reads, and each pass's depth
// state once. It reads and hashes every shadow vertex: the frame is slow while it is on.
#pragma once

#include <array>
#include <unordered_map>
#include <unordered_set>

#include "common/types.h"

namespace AmdGpu {
union Regs;
}
namespace Core {
class MemoryManager;
}
namespace VideoCore {
class BufferCache;
}
namespace Shader {
struct Info;
}

namespace Vulkan {

class GraphicsPipeline;

class GeomStats {
public:
    static bool On();
    static GeomStats& Get();

    void Draw(const AmdGpu::Regs& regs, const GraphicsPipeline& pipeline, bool is_indexed,
              u32 index_offset, u32 first_vertex, Core::MemoryManager& memory,
              VideoCore::BufferCache& buffer_cache);
    void Dispatch(const Shader::Info& cs, u32 groups);

private:
    void NewFrame();
    void Shadow(const AmdGpu::Regs& regs, const GraphicsPipeline& pipeline, bool is_indexed,
                u32 index_offset, u32 first_vertex, Core::MemoryManager& memory,
                VideoCore::BufferCache& buffer_cache);

    struct Totals {
        u64 draws = 0, indices = 0;
        void Add(u64 count) {
            ++draws;
            indices += count;
        }
    };
    struct Frame {
        Totals shadow, outside, depth_outside, gpu_written, unread, unchanged, instanced;
        Totals index16, index32;
        u64 cull_none = 0, cull_front = 0, cull_back = 0, cull_both = 0;
        u64 dispatches = 0, groups = 0, outputs_twice = 0;
    };
    Frame frame{};
    u32 frame_number = ~0u;
    u64 told_second = 0;
    std::unordered_set<u64> shadow_now, shadow_before;   ///< draw and vertex bytes, hashed
    std::unordered_set<VAddr> skinned, vertex_buffers;   ///< written by skinning, read by draws
    std::unordered_set<u64> states_told;
    std::array<float, 16> light{}, light_before{}; ///< the first shadow draw's second matrix
    bool light_seen = false, light_before_seen = false;
    float moved_texels = 0, turned = 0; ///< largest change since the last report
};

} // namespace Vulkan

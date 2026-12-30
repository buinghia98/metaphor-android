// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <array>
#include <vector>
#include <vulkan/vulkan.hpp>

#include "common/types.h"

namespace Vulkan {

class Instance;
class Scheduler;

/// bbport BB_OCCLUSION_STATS=1 (measuring only): how much of the G-buffer's work is hidden. A
/// query around every G-buffer draw: did any sample pass when it was drawn, and how often did its
/// vertex program run. Results are read some frames later and never waited for. A line every 5 s.
/// What a later draw covers counts as seen: the hidden share is a lower bound.
class OcclusionStats {
public:
    static bool On();
    /// `check`: the queries stand around draws that should cover nothing; the line then says how
    /// many did cover a sample (BB_SHADOW_CULL=verify).
    OcclusionStats(const Instance& instance, Scheduler& scheduler, const char* check = nullptr);
    ~OcclusionStats();

    /// Before a G-buffer draw of `indices` (times instances), recorded in the open pass.
    /// Returns what End takes; negative: not measured.
    int Begin(u64 indices, bool simpler);
    void End(int query);

private:
    static constexpr u32 Frames = 6, Queries = 2048;
    struct Draw {
        u64 indices;
        bool simpler;
    };
    struct Slot {
        vk::QueryPool samples, vertices;
        std::vector<Draw> draws;
        bool pending = false;
    };
    bool NextFrame();
    bool Read(Slot& slot);
    void Report();

    static constexpr std::array<u64, 4> Sizes{300, 1500, 6000, 30000};
    struct Sum {
        u64 draws, hidden, indices, hidden_indices;
    };

    const Instance& instance;
    Scheduler& scheduler;
    const char* const check;
    bool usable = false, statistics = false;
    std::array<Slot, Frames> slots{};
    u32 current = 0;
    u32 frame = ~0u;
    bool recording = false; ///< this frame's slot takes queries
    std::array<Sum, 5> by_size{};
    /// Vertex program runs and indices, the game's lists [0] and the simpler ones [1].
    std::array<u64, 2> runs{}, list_indices{};
    u64 frames_read = 0, frames_skipped = 0, over = 0;
};

} // namespace Vulkan

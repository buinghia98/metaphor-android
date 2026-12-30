// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>

#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_occlusion_stats.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "bbport_toggles.h"

namespace Vulkan {

bool OcclusionStats::On() {
    static const bool on = [] {
        const char* env = std::getenv("BB_OCCLUSION_STATS");
        return env && env[0] == '1';
    }();
    return on;
}

OcclusionStats::OcclusionStats(const Instance& instance_, Scheduler& scheduler_,
                               const char* check_)
    : instance{instance_}, scheduler{scheduler_}, check{check_} {
    if (!instance.IsHostQueryResetSupported()) {
        std::printf("OcclusionStats: no hostQueryReset, nothing measured\n");
        return;
    }
    const auto device = instance.GetDevice();
    statistics = instance.IsPipelineStatisticsSupported();
    for (Slot& slot : slots) {
        const auto [result, pool] = device.createQueryPool(
            {.queryType = vk::QueryType::eOcclusion, .queryCount = Queries});
        if (result != vk::Result::eSuccess) return;
        slot.samples = pool;
        device.resetQueryPool(pool, 0, Queries);
        if (statistics) {
            const auto [made, other] = device.createQueryPool(
                {.queryType = vk::QueryType::ePipelineStatistics,
                 .queryCount = Queries,
                 .pipelineStatistics =
                     vk::QueryPipelineStatisticFlagBits::eVertexShaderInvocations});
            if (made != vk::Result::eSuccess) return;
            slot.vertices = other;
            device.resetQueryPool(other, 0, Queries);
        }
    }
    usable = true;
}

OcclusionStats::~OcclusionStats() {
    const auto device = instance.GetDevice();
    for (const Slot& slot : slots) {
        if (slot.samples) device.destroyQueryPool(slot.samples);
        if (slot.vertices) device.destroyQueryPool(slot.vertices);
    }
}

bool OcclusionStats::Read(Slot& slot) {
    if (slot.draws.empty()) return true;
    const auto device = instance.GetDevice();
    const u32 count = u32(slot.draws.size());
    // Value and availability of each; no wait.
    std::vector<u64> samples(count * 2), vertices(count * 2);
    const auto flags =
        vk::QueryResultFlagBits::e64 | vk::QueryResultFlagBits::eWithAvailability;
    const auto read = [&](vk::QueryPool pool, std::vector<u64>& out) {
        const auto result = device.getQueryPoolResults(pool, 0, count, out.size() * 8,
                                                       out.data(), 16, flags);
        if (result != vk::Result::eSuccess && result != vk::Result::eNotReady) return false;
        for (u32 i = 0; i < count; ++i) {
            if (!out[2 * i + 1]) return false;
        }
        return true;
    };
    if (!read(slot.samples, samples) || (statistics && !read(slot.vertices, vertices))) {
        return false;
    }
    for (u32 i = 0; i < count; ++i) {
        const Draw& draw = slot.draws[i];
        const size_t size = std::ranges::upper_bound(Sizes, draw.indices) - Sizes.begin();
        Sum& sum = by_size[size];
        ++sum.draws;
        sum.indices += draw.indices;
        if (!samples[2 * i]) {
            ++sum.hidden;
            sum.hidden_indices += draw.indices;
        }
        if (statistics) {
            runs[draw.simpler] += vertices[2 * i];
            list_indices[draw.simpler] += draw.indices;
        }
    }
    ++frames_read;
    device.resetQueryPool(slot.samples, 0, count);
    if (statistics) device.resetQueryPool(slot.vertices, 0, count);
    slot.draws.clear();
    return true;
}

bool OcclusionStats::NextFrame() {
    current = (current + 1) % Frames;
    // The oldest frame's: not done yet means the chip still has the pool, so this frame is
    // not measured.
    if (!Read(slots[current])) {
        ++frames_skipped;
        current = (current + Frames - 1) % Frames;
        return false;
    }
    Report();
    return true;
}

int OcclusionStats::Begin(u64 indices, bool simpler) {
    // The game's own occlusion queries may not have another inside them.
    if (!usable || scheduler.HasCarriedScope()) return -1;
    if (const u32 now = BbStats::frame_number.load(std::memory_order_relaxed); now != frame) {
        frame = now;
        recording = NextFrame();
    }
    if (!recording) return -1;
    Slot& slot = slots[current];
    if (slot.draws.size() >= Queries) {
        ++over;
        return -1;
    }
    const u32 query = u32(slot.draws.size());
    slot.draws.push_back({indices, simpler});
    scheduler.Record([samples = slot.samples, vertices = slot.vertices,
                      query](vk::CommandBuffer cmdbuf) {
        cmdbuf.beginQuery(samples, query, {});
        if (vertices) cmdbuf.beginQuery(vertices, query, {});
    });
    return int(query);
}

void OcclusionStats::End(int query) {
    if (query < 0) return;
    const Slot& slot = slots[current];
    scheduler.Record([samples = slot.samples, vertices = slot.vertices,
                      at = u32(query)](vk::CommandBuffer cmdbuf) {
        if (vertices) cmdbuf.endQuery(vertices, at);
        cmdbuf.endQuery(samples, at);
    });
}

void OcclusionStats::Report() {
    static auto last = std::chrono::steady_clock::now();
    const auto now = std::chrono::steady_clock::now();
    if (now - last < std::chrono::seconds(5) || !frames_read) return;
    last = now;
    const double frames = double(frames_read);
    Sum all{};
    for (const Sum& s : by_size) {
        all.draws += s.draws;
        all.hidden += s.hidden;
        all.indices += s.indices;
        all.hidden_indices += s.hidden_indices;
    }
    if (check) {
        std::printf("%s: %llu draws checked in %.0f frames, %llu of them covered a sample (must "
                    "be 0), %llu over\n",
                    check, (unsigned long long)all.draws, frames,
                    (unsigned long long)(all.draws - all.hidden), (unsigned long long)over);
        by_size = {};
        runs = {};
        list_indices = {};
        frames_read = frames_skipped = over = 0;
        return;
    }
    const auto share = [](u64 part, u64 whole) { return whole ? 100.0 * part / whole : 0.0; };
    std::printf("OcclusionStats, a frame: %.0f G-buffer draws, %.2fM indices; no sample passed: "
                "%.1f%% of the draws, %.1f%% of the indices (%llu frames, %llu skipped, %llu "
                "draws over)\n",
                all.draws / frames, all.indices / frames / 1e6, share(all.hidden, all.draws),
                share(all.hidden_indices, all.indices), (unsigned long long)frames_read,
                (unsigned long long)frames_skipped, (unsigned long long)over);
    constexpr std::array<const char*, 5> names{"under 300", "300-1500", "1500-6000",
                                               "6000-30000", "30000 and more"};
    for (size_t i = 0; i < by_size.size(); ++i) {
        const Sum& s = by_size[i];
        std::printf("OcclusionStats draws of %s indices: %.1f, hidden %.1f (%.2fM of %.2fM "
                    "indices)\n",
                    names[i], s.draws / frames, s.hidden / frames,
                    s.hidden_indices / frames / 1e6, s.indices / frames / 1e6);
    }
    if (statistics) {
        const auto per = [&](int i) {
            return list_indices[i] ? 3.0 * runs[i] / list_indices[i] : 0.0;
        };
        std::printf("OcclusionStats vertex program runs a triangle: the game's lists %.3f (%.2fM "
                    "indices a frame), simpler lists %.3f (%.2fM)\n",
                    per(0), list_indices[0] / frames / 1e6, per(1),
                    list_indices[1] / frames / 1e6);
    }
    by_size = {};
    runs = {};
    list_indices = {};
    frames_read = frames_skipped = over = 0;
}

} // namespace Vulkan

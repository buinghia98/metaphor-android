// Host stand-in (tests/test_texture_reuse.cpp): only what the texture cache asks of the scheduler. No Vulkan.
#pragma once
#include <utility>
#include <vector>
#include "common/types.h"
#include "common/unique_function.h"
#include "video_core/renderer_vulkan/vk_common.h"
namespace Vulkan {
class Scheduler {
public:
    u64 tick = 1;
    std::vector<Common::UniqueFunction<void>> later;
    u64 CurrentTick() const { return tick; }
    bool IsFree(u64 t) const { return t < tick; }
    void EndRendering() {}
    void Finish() {}
    void DeferDestroy(Common::UniqueFunction<void>&& f) { later.push_back(std::move(f)); }
    void DeferPriorityOperation(Common::UniqueFunction<void>&& f) { later.push_back(std::move(f)); }
    void NextTick() { // the chip is done with everything
        ++tick;
        for (auto& f : std::exchange(later, {})) f();
    }
};
} // namespace Vulkan

// SPDX-License-Identifier: GPL-2.0-or-later
// bbport BB_NAN_SCAN=<trigger file> (diagnostics, docs/mt/nan.md): once the file appears, one
// frame is scanned. After every render pass and dispatch that wrote a float color image, a compute
// shader counts its NaN, Inf, negative and over-limit texels (BB_NAN_SCAN_LIMIT, 1000); one line
// per pass is logged when the GPU is done. BB_NAN_SCAN_DRAWS=1: a later frame cuts the passes
// that were bad after every draw and names the draws that change the counts.
// Off (the variable unset): no object, and the callers test one null pointer.
#pragma once

#include <atomic>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <tuple>
#include <vector>

#include <boost/container/static_vector.hpp>

#include "common/types.h"
#include "video_core/buffer_cache/buffer.h"
#include "video_core/renderer_vulkan/vk_common.h"

namespace Vulkan {

class Instance;
class Scheduler;

class NanScan {
public:
    /// A color image a pass or dispatch wrote.
    struct Target {
        vk::Image image;
        vk::Format format;
        vk::ImageLayout layout; ///< the one it is in when the pass or dispatch ends
        u32 level, layer;
        u32 width, height;
        VAddr address;
        bool cleared = false; ///< the pass clears it: nothing of before is left
        bool proxy = false;   ///< drawn into an upscaler proxy: not read
    };
    using Targets = boost::container::static_vector<Target, 8>;

    /// Null unless BB_NAN_SCAN is set.
    static std::unique_ptr<NanScan> Create(const Instance& instance, Scheduler& scheduler);
    static bool FloatFormat(vk::Format format);

    NanScan(const Instance& instance, Scheduler& scheduler, std::string trigger);
    ~NanScan();

    /// Before every draw: a frame begins with the first draw elsewhere after draws into a
    /// display buffer; the trigger file is looked for there.
    void OnDraw(bool display_target);
    [[nodiscard]] bool Scanning() const noexcept {
        return scanning;
    }
    /// Before the draw's pass begins (only while scanning; no pass may be open for `targets`
    /// read here: the caller has ended it when `new_pass`).
    void BeforePass(bool new_pass, u64 vs, u64 ps, const Targets& targets);
    /// After the draw is recorded. True: end the pass now (per-draw mode).
    [[nodiscard]] bool AfterDraw(u64 vs, u64 ps, const Targets& targets, bool new_pass);
    /// The scheduler ended a render pass.
    void OnPassEnd();
    /// After a dispatch is recorded, with the storage images it wrote.
    void OnDispatch(u64 cs, const Targets& targets);

private:
    struct Record {
        u32 order, slot, draws, draw_index;
        u64 vs, ps, cs;
        Target target;
        bool per_draw, baseline;
    };
    /// What makes a pass the same one in a later frame (its images may be other ones).
    using Key = std::tuple<u64, u64, vk::Format, u32, u32>;

    void NewFrame();
    void Scan(const Target& target, Record record);
    void Report(std::vector<Record> records, bool per_draw);

    static constexpr u32 MaxSlots = 4096;
    static constexpr u32 SlotStride = 256;

    const Instance& instance;
    Scheduler& scheduler;
    const std::string trigger;
    float limit = 1000.0f;
    bool draws_wanted = false;

    vk::UniqueDescriptorSetLayout set_layout;
    vk::UniquePipelineLayout pipeline_layout;
    vk::UniquePipeline pipeline;
    std::unique_ptr<VideoCore::Buffer> results;

    bool display_before = false;
    bool scanning = false;
    bool per_draw = false;
    u32 next_slot = 0;
    u32 order = 0;
    u32 dropped = 0;
    std::vector<Record> records;

    // The pass being drawn.
    bool pass_open = false;
    bool pass_split = false; ///< per-draw mode: ended by us, the next draw goes on with it
    u64 pass_vs = 0, pass_ps = 0, last_vs = 0, last_ps = 0;
    u32 pass_draws = 0;
    Targets pass_targets;

    std::atomic<bool> busy{false};          ///< results not read yet
    std::atomic<bool> draws_pending{false}; ///< bad passes seen: scan them per draw
    std::set<Key> bad;                      ///< written before draws_pending, read after
};

} // namespace Vulkan

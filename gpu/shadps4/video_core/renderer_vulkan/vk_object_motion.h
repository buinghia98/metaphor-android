// SPDX-License-Identifier: GPL-2.0-or-later
// bbport: object motion vectors for temporal upscaling (docs/ROADMAP.md, step 1).
//
// G-buffer shaders preserve clip positions for the exact indexed range of each draw.
// Matching includes vertex streams, index contents and base offsets. A missing match falls
// back to camera motion. See motion_history.h for CPU bookkeeping and its regression test.

#pragma once

#include <array>
#include <chrono>
#include "video_core/renderer_vulkan/motion_history.h"
#include "video_core/renderer_vulkan/motion_places.h"

#include "common/types.h"
#include "video_core/renderer_vulkan/vk_common.h"
#include "video_core/texture_cache/image.h"

namespace Vulkan {

class Instance;
class Scheduler;
struct RenderState;

class ObjectMotion {
public:
    ObjectMotion(const Instance& instance, Scheduler& scheduler);
    ~ObjectMotion();

    [[nodiscard]] bool Enabled() const noexcept {
        return enabled;
    }

    /// PORT-PAD3 graphics.state native_fg_words, BB_NATIVE_FG_WORDS: words in the scene get vectors and their own
    /// depth, for the frame generation after SGSR 1 (Shader::MotionVectors::Words). Any thread.
    [[nodiscard]] static bool WordsWanted() noexcept;

    using DrawInfo = Motion::Draw;
    u32 PrepareDraw(const DrawInfo& draw, Motion::Anchor anchor = {});
    /// Small skeletons: whether the bone palette changed (Motion::History::Moving).
    bool Moving(const Motion::History::GateKey& key, u64 palette, Motion::Anchor anchor = {}) {
        return history.Moving(key, palette, anchor);
    }
    /// PORT-PAD3, a title's draw, before its PrepareDraw: whether it moves by itself. `world`: its matrix local to world, null
    /// when that cannot be read; `skinned`: the chip wrote its vertices. By its place (motion_places.h), or by its turn
    /// among its equals (as before: BB_OBJECT_MOTION_PLACE=0, or while the file BB_OBJECT_MOTION_TURN_FILE names is there).
    bool TitleMoves(const Motion::History::GateKey& key, const Motion::Places::World* world, bool skinned,
                    Motion::Anchor anchor, u64 vertex_buffers);
    /// Index range and topology hash of an indexed draw, reused across frames.
    template <class Scan>
    Motion::IndexRangeCache::Result IndexRange(const Motion::IndexRangeCache::Key& key,
                                               Scan&& scan) {
        return index_ranges.Get(key, frame, scan);
    }

    /// Rendering of a motion pipeline: the motion attachment (render-target size).
    void Attach(RenderState& state, u32 width, u32 height);

    /// Start of a frame (display pass).
    void OnFrameStart();
    void InvalidateHistory() { history.NextFrame(); history.NextFrame(); }

    /// The motion image for the compose pass (layout General after this call) and whether it
    /// holds this frame's vectors at `width` x `height`.
    vk::ImageView PrepareRead(u32 width, u32 height, bool& valid);
    /// The image of the last PrepareRead (layout General), or null.
    [[nodiscard]] vk::ImageView View() const noexcept {
        return read_target && read_target->view ? *read_target->view : vk::ImageView{};
    }
    [[nodiscard]] vk::Image Image(u32 width, u32 height) const noexcept {
        const Target* target = Find(width, height);
        return target && target->written ? vk::Image(target->image) : vk::Image{};
    }

private:
    /// bbport: a motion image per render-target size. Scenes with G-buffer passes at two sizes
    /// (a reduced proxy and the full target) shared one image: every switch recreated it after
    /// a full GPU wait (Scheduler::Finish), twice a frame — ~70% of the draw recording thread's
    /// time and an idle GPU — and threw this frame's vectors away.
    struct Target {
        VideoCore::UniqueImage image;
        vk::UniqueImageView view;
        u32 width = 0, height = 0;
        bool written = false; ///< this frame's vectors are in the image
        vk::ImageLayout layout = vk::ImageLayout::eUndefined;
        u64 used_frame = 0;
    };
    static constexpr u32 MaxTargets = 4;

    [[nodiscard]] const Target* Find(u32 width, u32 height) const noexcept {
        for (const auto& target : targets) {
            if (target.image && target.width == width && target.height == height) {
                return &target;
            }
        }
        return nullptr;
    }
    /// The image of this size, created when missing (replacing the one used longest ago; it is
    /// destroyed once the GPU is done with it, without waiting).
    Target& GetTarget(u32 width, u32 height);

    const Instance& instance;
    Scheduler& scheduler;
    bool enabled = false;

    // Parameter ring (host visible): FrameSlots frames of ParamsPerFrame entries (two u32x4),
    // element 0 all zero (motion off).
    static constexpr u32 FrameSlots = 4;
    static constexpr u32 ParamsPerFrame = 8192;
    // Positions (device local): two halves (current/previous frame) of vec4; element 0 is reserved.
    static constexpr u32 PositionsPerFrame = 4u << 20;
    Motion::History history{PositionsPerFrame};
    Motion::IndexRangeCache index_ranges;
    Motion::Places places;
    bool by_place = true;   ///< this frame
    u64 object = 0;         ///< the draw's, for its PrepareDraw; 0: by its turn
    struct Turns {
        u64 rest{}, skinned{}, shared{}, unread{}, frames{}, cycles{};
    } turns; ///< since the last report; rest: things at rest that their turn would have given a vector; shared:
             ///< skinned draws with the matrix of an equal that has other vertex buffers (told apart by their turn)
    bool report = false;
    std::chrono::steady_clock::time_point frame_began{};
    void ReportPlaces();
    std::array<u64, FrameSlots> params_ticks{};
    vk::Buffer params_buffer{};
    VmaAllocation params_allocation{};
    u32* params_mapped{};
    vk::Buffer positions_buffer{};
    VmaAllocation positions_allocation{};

    u64 frame = 0;
    u32 params_used = 0;
    std::array<Target, MaxTargets> targets;
    const Target* read_target = nullptr; ///< of the last PrepareRead
};

} // namespace Vulkan

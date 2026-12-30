// SPDX-License-Identifier: GPL-2.0-or-later
// bbport BB_HIDDEN_CULL=1 (off; not for Bloodborne; docs/mt/perf.md): G-buffer draws, and the cluster runs of
// large ones, that lay behind the depth of an earlier frame, and still do, are left out.
//
// After the G-buffer the chip writes the nearest and farthest depth of each 8 x 8 block to memory the
// processor reads (hidden_reduce.comp), with that frame's camera. A thread of its own waits for the chip and
// builds the pyramid; the drawing thread takes the newest built one, waiting for nothing, and asks Judge()
// (vk_hidden_math.h) about each box seen from the PICTURE's camera, widened by what the eye's move and moving
// things could have uncovered. Outside the picture, after a jump of the eye, with an old or no picture:
// everything is drawn.
//
// The camera of a frame is taken from its draws: a proven position matrix is camera . world, with world at
// the head of the toolkit's transform constants; two different meshes must agree on it. A tested draw must
// be that camera times its world matrix (or a stretch of its own axes), else it is another view. A still
// mesh is remembered by its indices, vertices and world matrix: where it stands and its box are worked out
// once, and then only checked against the frame's matrix.
#pragma once

#include <array>
#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

#include <tsl/robin_map.h>

#include "common/types.h"
#include "video_core/renderer_vulkan/vk_cluster_math.h"
#include "video_core/renderer_vulkan/vk_common.h"
#include "video_core/renderer_vulkan/vk_geom_bounds.h"
#include "video_core/renderer_vulkan/vk_hidden_math.h"
#include "video_core/texture_cache/types.h"

namespace VideoCore {
class Buffer;
class TextureCache;
}

namespace Vulkan {

class Instance;
class Runtime;
class SceneTargets;
class Scheduler;

class HiddenCull {
public:
    static bool Enabled();
    /// Switched while the game runs (bbport_live.h), and whether it can be.
    static bool On();
    static bool Possible();
    HiddenCull(const Instance& instance, Scheduler& scheduler, Runtime& runtime,
               VideoCore::TextureCache& texture_cache, SceneTargets& scene_targets);
    ~HiddenCull();

    struct Draw {
        u64 indices = 0, vertices = 0;
        u32 count = 0, stride = 0;
        bool proven = false;          ///< `matrix` is the position's
        bool hull = false;            ///< an outline hull: front faces thrown away
        bool pushed = false;          ///< an outline hull pushed out by the program: its box is grown
        BbHidden::Matrix matrix{};    ///< its position matrix, when proven
        const float* world = nullptr; ///< 16 numbers at the head of the transform constants
        BbHidden::View view;
        VideoCore::ImageId depth{}; ///< of the G-buffer
        u64 target = 0;             ///< the depth image's uid
        bool testable = false;
        /// The box of what the indices name, asked only when it is not remembered; `stale` rises when
        /// the remembered one may be out of date.
        std::optional<BbGeom::Box> (*box)(void*, std::shared_ptr<const std::atomic<bool>>* stale) = nullptr;
        void* context = nullptr;
    };
    enum class Verdict { Draw, Leave };

    /// Draw recording thread, once a G-buffer draw.
    Verdict Test(const Draw& draw, u32 frame);
    /// BB_HIDDEN_CULL_RUNS=1: hides the runs of the draw last asked about (only after Test said Draw).
    [[nodiscard]] bool TestsRuns() const;
    void Runs(const BbCluster::Runs& runs, std::vector<uint8_t>& visible);
    void RunsLeftOut(u64 indices) {
        counters.run_indices += indices;
    }
    /// For the counters: the drawing thread's time on a draw, all of it.
    void Spent(double microseconds, double constants) {
        counters.all_us += microseconds;
        counters.constants_us += constants;
    }
    /// The G-buffer is done for now (another kind of draw, or a dispatch, follows): its depth's picture is
    /// recorded. Nothing when no G-buffer draw came since the last time.
    void GBufferDone();

private:
    static constexpr u32 Slots = 4;
    static constexpr u32 MostBlocks = 480 * 270; ///< 3840 x 2160
    struct Slot {
        BbHidden::Double camera{};
        BbHidden::View view;
        BbHidden::Lens lens;
        u64 target = 0, tick = 0, serial = 0;
        u32 frame = 0;
        std::atomic<u64> built{0}; ///< the serial the pyramid is of
        std::atomic<bool> busy{false};
        BbHidden::Pyramid pyramid; ///< the worker's until `built` reaches `serial`
    };
    struct Cached {
        BbHidden::Double stands{};
        BbGeom::Box box;
        std::shared_ptr<const std::atomic<bool>> stale;
        u32 boxed_frame = 0, seen = 0, decided = ~0u;
        BbHidden::Matrix matrix{}; ///< of the decision
        Verdict verdict = Verdict::Draw;
        bool has_stands = false, has_box = false;
    };
    struct Counters {
        u64 frames = 0, tested = 0, left = 0, left_indices = 0, run_indices = 0, pictures = 0, age = 0,
            newer = 0, looked = 0;
        u64 no_picture = 0, no_camera = 0, other_camera = 0, unproven = 0, no_box = 0, state = 0, jumped = 0;
        std::array<u64, 6> why{};
        double all_us = 0, constants_us = 0, test_us = 0, judge_us = 0, box_us = 0, widest = 0, moved = 0;
    };

    void NewFrame(u32 frame);
    /// The newest built picture for this frame's camera, if it is not the one in use.
    void TakePicture();
    void Work(std::stop_token stop);
    void CreatePipeline();
    void Report();

    const Instance& instance;
    Scheduler& scheduler;
    Runtime& runtime;
    VideoCore::TextureCache& texture_cache;
    SceneTargets& scene_targets;

    float moving = 15.0f, layer = 0.0f, jump = 100.0f;
    u32 recheck = 64;
    u32 frame = ~0u;

    // This frame's camera.
    struct Guess {
        BbHidden::Double camera;
        u64 indices = 0, target = 0;
        BbHidden::View view;
    };
    std::vector<Guess> guesses;
    bool confirmed = false;
    BbHidden::Double camera{}, inverse{};
    u64 target = 0;
    BbHidden::View view;
    BbHidden::Lens lens;
    VideoCore::ImageId depth{};
    bool pending = false;

    // The picture this frame tests against.
    Slot* picture = nullptr;
    u64 looked_at = 0; ///< `newest` when the pictures were last looked through
    std::atomic<u64> newest{0};
    BbHidden::Since since;

    tsl::robin_map<u64, Cached> cache; ///< by mesh, copy and hull; references die at an insert
    BbHidden::Double runs_matrix{};
    bool runs_valid = false;

    std::array<Slot, Slots> slots;
    u64 serial = 0;
    std::unique_ptr<VideoCore::Buffer> buffer;
    vk::UniqueDescriptorSetLayout set_layout;
    vk::UniquePipelineLayout pipeline_layout;
    vk::UniquePipeline pipeline;
    vk::UniqueImageView depth_view; ///< of the native depth image with uid `viewed`
    u64 viewed = 0;

    std::mutex mutex;
    std::condition_variable_any wake;
    std::vector<u32> queue; ///< slots to build
    std::atomic<u64> build_us{0}, built_count{0};

    Counters counters;
    std::jthread worker;
};

} // namespace Vulkan

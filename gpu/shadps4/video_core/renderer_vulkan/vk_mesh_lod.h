// SPDX-License-Identifier: GPL-2.0-or-later
// bbport BB_MESH_LOD: the draws of static meshes take a simpler index list of the same vertices
// (vk_mesh_simplify.h) where its error shows as less than half a texel (shadow map) or half a
// pixel (camera). A shadow draw chooses for itself. The camera's passes over a mesh test depth
// for equality or "not behind", so all draws of one mesh in a frame take one list, chosen from
// what every draw of it in the frame before allowed (BbMeshLod::MeshFrame): one that cannot
// say (unproven position, blending, depth bias, discard) keeps the mesh whole. BB_VIEW_CULL=1
// also leaves out draws whose box lies wholly outside the view.
//
// A list is only used while the mesh's memory is known to be as it was when the list was made:
// the pages of its vertices and indices are write-protected as the texture cache's are (every
// CPU write path ends in Rasterizer::InvalidateMemory, which tells Written()), a range the GPU
// is writing is never used, and unmapping drops it. A mesh written again and again is left alone.
//
// Lists are made once on an idle-priority thread and kept in <user>/meshlod by the hash of the
// positions and indices. Until a list is there the full mesh is drawn.
#pragma once

#include <array>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <vector>

#include "common/types.h"
#include "video_core/renderer_vulkan/vk_pass_probe.h"
#include "video_core/renderer_vulkan/vk_common.h"
#include "video_core/renderer_vulkan/vk_cluster_math.h"
#include "video_core/renderer_vulkan/vk_geom_bounds.h"
#include "video_core/renderer_vulkan/vk_mesh_lod_math.h"
#include "video_core/renderer_vulkan/vk_mesh_simplify.h"
#include "video_core/renderer_vulkan/vk_page_watch.h"

namespace Core {
class MemoryManager;
}
namespace VideoCore {
class Buffer;
class BufferCache;
class PageManager;
}

namespace Vulkan {

class Instance;

class MeshLod {
public:
    /// BB_MESH_LOD=shadow, gbuffer or all; BB_VIEW_CULL=1.
    static bool ShadowsOn();
    static bool CameraOn();
    static bool CullOn();
    static bool ClustersOn(); ///< BB_CLUSTER_CULL=1 (vk_cluster_math.h)
    static int DrawSort();    ///< BB_DRAW_SORT: 0 off, 1 proven, 2 unsafe
    static bool HiddenOn(); ///< BB_HIDDEN_CULL=1 (vk_hidden_cull.h)
    static bool ShadowCullOn(); ///< BB_SHADOW_CULL or BB_SHADOW_LOG: the boxes are wanted
    static bool On() {
        return ShadowsOn() || CameraOn() || CullOn() || ClustersOn() || DrawSort() == 1 || PassProbe::Enabled() || HiddenOn() || ShadowCullOn() || std::getenv("BB_GRAPHICS_STATE_FILE"); // (its live settings may ask)
    }

    MeshLod(const Instance& instance, VideoCore::PageManager& pages,
            VideoCore::BufferCache& buffers, Core::MemoryManager& memory);
    ~MeshLod();

    static constexpr u32 MaxStreams = 8;
    /// An attribute besides the position, from vertex 0 of the draw: what seams are told by.
    struct Stream {
        VAddr base = 0;
        u32 stride = 0, bytes = 0;
    };
    struct Draw {
        VAddr indices = 0;  ///< 16-bit triangle list
        u32 count = 0;
        VAddr vertices = 0; ///< of index 0: float x, y, z first; 0: not known
        u32 stride = 0;
        bool proven = false;     ///< `matrix` is the position's (BbVsPosition)
        BbGeom::Matrix matrix{};
        float half_width = 0, half_height = 0; ///< texels or pixels for one unit of clip x, y
        bool minus_w_near = false, depth_clip = false;
        std::array<Stream, MaxStreams> streams{};
        u32 stream_count = 0;
        bool builds = false; ///< carries every attribute the mesh's passes use
        /// Which copy of the mesh: a hash of its local-to-world matrix, the first of the
        /// transform constants every vertex program of the toolkit takes at s4.
        u64 copy = 0;
        /// What the position may be off `matrix * p` by, in object units (the outline hulls,
        /// vk_vs_position.h): the box grows by this; the lists and runs take the draw as unproven.
        std::array<float, 3> grow{};
        [[nodiscard]] bool Grown() const {
            return grow[0] > 0 || grow[1] > 0 || grow[2] > 0;
        }
        bool shadow = false; ///< a shadow map's draw
        /// The order of the mesh's triangles can show (blending, depth bias, no plain depth
        /// test, the primitive's number read).
        bool order_matters = false;
        /// The sign of the determinant the pipeline culls (BbCluster::Eye), 0: none known.
        float culled_turn = 0;
    };
    /// Draws with fewer indices are drawn whole (their proof and test would cost more).
    static constexpr u32 FewestClusterIndices = 3000;
    /// What can show of the draw: `ranges` of its own list, or with `sorted` of the mesh's list
    /// sorted by place (BB_CLUSTER_SORT), which then is bound instead. No ranges: as it is.
    struct Cut {
        const std::vector<BbCluster::Range>* ranges = nullptr;
        std::optional<std::pair<vk::Buffer, u64>> sorted;
        u32 outside = 0; ///< indices of runs outside the view, before ranges are joined
    };
    /// Valid until the next call. Draw recording thread only. `hide`: takes away further runs (BB_HIDDEN_CULL).
    Cut Clusters(const Draw& draw,
                 const std::function<void(const BbCluster::Runs&, std::vector<uint8_t>&)>& hide = {});
    struct List {
        vk::Buffer buffer;
        u64 offset;
        u32 count;
    };
    /// A shadow draw's list, or nothing. These three: draw recording thread only.
    std::optional<List> Shadow(const Draw& draw);
    /// A camera draw's: the frame's one list of its mesh. `whole`: this draw keeps the mesh
    /// whole; `follower` (an outline hull): takes the list and says nothing.
    std::optional<List> Camera(const Draw& draw, bool whole, bool follower);
    /// Every primitive of the draw lies outside one clip plane.
    bool Culled(const Draw& draw, bool camera);
    /// BB_DRAW_SORT: the box of what the draw's indices name, in the positions' own space, when
    /// it is known and current; asks for it otherwise.
    /// `stale`: set to a flag that rises when the box may have gone out of date (a write on the CPU
    /// near the mesh, or the mesh dropped): a caller may keep the box until then.
    using Stale = std::shared_ptr<const std::atomic<bool>>;
    std::optional<BbGeom::Box> Bounds(const Draw& draw, Stale* stale = nullptr);
    /// A draw of a mesh that cannot take a list, for the counters.
    void NotEligible(u32 count, bool camera) {
        Note(camera, Outcome::NotEligible, count);
    }
    /// For the counters: a camera program whose position is not proven, and why.
    void Unproven(u64 program, const char* why, u32 count);

    /// [address, address + size) is written, or goes away. Any thread.
    void Written(VAddr address, u64 size);

private:
    enum class Outcome : u32 {
        NotEligible, ///< primitive, format, constants
        TooSmall,
        Unreadable,  ///< unmapped, or the GPU is writing it (skinned meshes)
        GivenUp,     ///< failed before: asked again later
        Waiting,     ///< not copied yet (budget), or its lists are being made
        NothingWon,  ///< no shorter list within the errors asked for
        KeptWhole,   ///< blending, depth bias or discard
        TooCoarse,   ///< lists, but none fits this draw (camera: this frame's choice)
        Simpler,
        Culled,
        Count,
    };
    struct Key {
        VAddr indices, vertices;
        u32 count, stride;
        /// 0: shadow lists (positions alone), 1: camera lists (seams kept), 2: cluster boxes.
        u32 camera = 0;
        bool operator==(const Key&) const = default;
    };
    struct KeyHash {
        size_t operator()(const Key& k) const {
            return std::hash<u64>{}(k.indices * 0x9E3779B97F4A7C15ull ^ k.vertices ^
                                    (u64(k.count) << 32 | k.stride) + k.camera);
        }
    };
    struct Placed {
        float error;    ///< as judged (BbMeshLod::Judged)
        float measured; ///< worst distance
        float limit;    ///< nominal
        u64 offset;
        u32 count;
    };
    using Ranges = std::vector<std::pair<VAddr, u64>>; ///< whole pages
    struct Entry {
        u64 id = 0;
        u64 writes = 0;          ///< times its pages were written
        Ranges watched;          ///< the pages of the indices and of the vertices they name
        Ranges asked;            ///< their exact bytes: what the GPU is asked about
        bool watching = false;   ///< false after a write: the data is compared before the next use
        u64 hash = 0;            ///< of the indices, positions and attributes copied
        u32 rechecks = 0;
        u32 seen = 0; ///< frame of the last draw that asked (the worker makes these first)
        std::shared_ptr<std::atomic<bool>> stale; ///< given out with its box
        std::shared_ptr<const std::vector<uint16_t>> original; ///< Compact::original
        std::array<Stream, MaxStreams> streams{};
        u32 stream_count = 0;
        u32 points = 0;
        float degenerate = 0;
        BbGeom::Box box;
        bool boxed = false, ready = false;
        std::vector<Placed> levels;
        std::shared_ptr<const BbCluster::Runs> runs; ///< cluster entries
        std::shared_ptr<const std::vector<BbCluster::Cone>> cones;
        std::shared_ptr<const BbCluster::Runs> sorted_runs; ///< of the sorted list at `sorted_at`
        std::shared_ptr<const std::vector<BbCluster::Cone>> sorted_cones;
        u64 sorted_at = 0;
    };
    /// What was found for a matrix, kept while the same matrix comes again.
    struct Tested {
        u64 id = 0; ///< Entry::id
        BbGeom::Matrix matrix{};
        bool depth_clip = false, minus_w_near = false, sorted = false;
        float culled_turn = 0;
        u32 outside = 0, turned = 0; ///< indices; turned: facing away among the drawn
        std::vector<BbCluster::Range> ranges;
    };
    struct Recent {
        std::array<Tested, 4> at;
        u32 next = 0;
    };
    /// Why a mesh could not be taken, and when to ask again (the pause doubles each time).
    struct Retry {
        u32 times = 0, until = 0, count = 0;
        const char* why = "";
        VAddr address = 0; ///< what could not be read
        u64 size = 0;
    };
    /// One copy of a mesh: every pass over it takes one list a frame.
    struct Copy {
        BbMeshLod::MeshFrame state;
        std::optional<List> list; ///< of state.frame
        u32 seen = ~0u;           ///< frame of the last draw
        bool in_gbuffer = false;  ///< a G-buffer draw in that frame
    };
    struct CameraMesh {
        VAddr vertices = 0;
        std::unordered_map<u64, Copy> copies; ///< by Draw::copy
        /// What all copies together allow: the level of a copy that was not there a frame ago
        /// (new, or one that moves: its matrix is another each frame).
        BbMeshLod::MeshFrame all;
        u32 frame = ~0u;                      ///< frame of the last draw of any copy
        /// Some pass could not be told to its copy: every copy whole until then.
        u32 blocked_until = 0;
    };
    struct Job {
        Key key;
        u64 id;
        bool camera = false;
        float allowed = 0; ///< shadow lists: the draw's half texel
        std::vector<BbMeshLod::Position> points;
        std::vector<u64> look;
        std::vector<u16> indices; ///< by `points`
        std::shared_ptr<const std::vector<uint16_t>> original;
        std::vector<BbMeshLod::Level> levels; ///< the result
        std::shared_ptr<const BbCluster::Runs> sorted_runs;
        std::shared_ptr<const std::vector<BbCluster::Cone>> sorted_cones;
    };

public:
    /// For the growth line; draw recording thread only.
    struct Sizes {
        size_t meshes, given_up, camera_meshes, recent;
        u64 arena_used, arena_bytes;
        u32 resets;
    };
    Sizes GrowthSizes();
    /// All lists made again from the game's memory (vk_picture_check.h), unless the last ones still wait.
    void MakeAnew();

private:
    void Work();
    void TakeResults(); ///< under `mutex`
    /// The page manager counts watchers in a byte: many meshes share pages, so this class counts
    /// its own and adds one.
    void Watch(const Ranges& ranges, bool watch); ///< under `mutex`
    static void Outdate(Entry& entry);            ///< under `mutex`
    void NewFrame();
    void Start(const Key& key, const Draw& draw, u32 kind);
    void GiveUp(const Key& key, const char* why, VAddr address = 0, u64 size = 0); ///< under `mutex`
    bool GivenUp(const Key& key) const;           ///< under `mutex`
    /// After a write near a mesh: watched again, and kept only if its bytes are the same.
    bool Recheck(const Key& key, const Draw& draw);
    u64 Hash(const Key& key, const Draw& draw, const Entry& entry) const;
    void Note(bool camera, Outcome outcome, u32 count) {
        auto& sum = outcomes[camera][u32(outcome)];
        ++sum.first;
        sum.second += count;
    }
    void Report();
    /// Whether the GPU wrote there: by the page, or with mesh_exact by the bytes.
    bool GpuWrote(VAddr address, u64 size);
    bool exact = false;  ///< mesh_exact, taken at the start of each frame
    u64 spared = 0;      ///< meshes started that the page test would have given up

    const Instance& instance;
    VideoCore::PageManager& pages;
    VideoCore::BufferCache& buffer_cache;
    Core::MemoryManager& memory;

    std::mutex mutex; ///< the entries, the watches, the queues and `rewritten`
    std::unordered_map<Key, Entry, KeyHash> entries;
    BbPageWatch::Pages watched_pages;
    std::unordered_map<Key, Recent, KeyHash> recent; ///< draw recording thread only
    std::vector<uint8_t> visible;                    ///< scratch of the same
    std::vector<BbCluster::Range> hidden_ranges;     ///< of the last draw with runs hidden
    /// Which list the camera's passes of a mesh take, one frame like the other.
    struct Order {
        u32 frame = ~0u;
        bool sorted = false, matters = false;
    };
    std::unordered_map<u64, Order> orders; ///< by indices and count; draw recording thread only
    bool sort = false, cone = false;       ///< BB_CLUSTER_SORT, BB_CLUSTER_CONE
    u64 sorted_meshes = 0, order_kept = 0; ///< since the start; draws kept in order, 5 s
    std::array<u64, 2> turned{};           ///< indices facing away, shadow and camera
    std::array<u64, 2> left_out{};         ///< indices not drawn, shadow and camera
    u32 run_triangles = 128;                         ///< BB_CLUSTER_SIZE
    u32 gap_triangles = 1024;                        ///< BB_CLUSTER_GAP: gaps up to this are drawn
    /// Indices of shadow and camera draws tested, outside, and ranges drawn.
    std::array<std::array<u64, 3>, 2> clustered{};
    std::unordered_map<Key, Retry, KeyHash> rewritten; ///< meshes that failed
    std::unordered_map<u64, CameraMesh> camera_meshes; ///< by indices and count
    std::unordered_map<u64, std::tuple<const char*, u64, u64>> unproven; ///< why, draws, indices
    std::atomic<size_t> watching{0};                 ///< watched pages, read without the lock
    std::deque<std::unique_ptr<Job>> queue, done;
    std::condition_variable_any wake;
    u64 next_id = 1;
    u32 frame = ~0u;
    std::atomic<u32> current_frame{0}; ///< for the worker
    u64 copied_this_frame = 0;
    bool nominal = false; ///< BB_MESH_LOD_NOMINAL

    // BB_GEOM_STATS=1 or BB_MESH_LOD_LOG=1: once every five seconds (draw recording thread).
    bool log = false;
    /// Draws and indices, shadow and camera.
    std::array<std::array<std::pair<u64, u64>, u32(Outcome::Count)>, 2> outcomes{};
    std::vector<float> texel_sizes; ///< mesh units in one texel, of draws with lists
    u64 rechecked = 0, changed = 0;
    s64 reported_at = 0;

    /// The lists are appended and never freed one by one: what a mesh of an area left behind
    /// took stayed, and once the arena was full every later mesh was drawn whole. So when it
    /// is full, or the tables are far larger than a scene needs, all is forgotten and made again
    /// from what is drawn (a new arena: the frames in flight still read the old one).
    /// BB_MESH_LOD_RESET=0: as before.
    void Reset();
    std::unique_ptr<VideoCore::Buffer> arena; ///< the lists: written once until a Reset
    std::unique_ptr<VideoCore::Buffer> retired; ///< the arena of before, for the frames in flight
    u64 arena_used = 0;
    bool arena_full = false;
    u32 reset_frame = 0, resets = 0;
    std::filesystem::path folder;
    std::jthread worker;
};

} // namespace Vulkan

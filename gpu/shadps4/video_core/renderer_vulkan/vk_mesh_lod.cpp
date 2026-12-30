// SPDX-License-Identifier: GPL-2.0-or-later
#include <map>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fmt/format.h>
#include <sys/resource.h>
#include <unistd.h>
#include <xxhash.h>

#include "bbport_threads.h"
#include "bbport_toggles.h"
#include "common/path_util.h"
#include "core/memory.h"
#include "video_core/buffer_cache/bb_write_log.h"
#include "video_core/buffer_cache/buffer.h"
#include "video_core/buffer_cache/buffer_cache.h"
#include "video_core/page_manager.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_mesh_lod.h"
#include "video_core/renderer_vulkan/vk_hidden_cull.h"
#include "bbport_live.h"
#include "video_core/renderer_vulkan/vk_mesh_lod_math.h"

namespace Vulkan {

namespace {

constexpr u64 ArenaBytes = 48ull << 20;
constexpr size_t MaxTracked = 16384; ///< meshes, given-up ones and camera meshes: then a Reset
constexpr u32 ResetPause = 1800;     ///< frames at least between two, should a scene not fit
constexpr u32 RetiredFrames = 64;    ///< far more than the GPU can be behind
constexpr u64 CopyPerFrame = 4ull << 20; ///< bytes of meshes copied for the worker in a frame
constexpr u32 FewestIndices = 96 * 3;
constexpr u32 FileMagic = 0x444F4C42, FileVersion = 3;
constexpr u64 Page = 4096;

bool Nominal() {
    static const bool on = [] {
        const char* env = std::getenv("BB_MESH_LOD_NOMINAL");
        return env && env[0] == '1';
    }();
    // "Simpler distant models" chosen while the game runs is the judgement the start would take.
    return BbLive::simpler_models.load(std::memory_order_relaxed) == 1 || on;
}

/// BB_MESH_LOD_PIXELS: how far the camera's surface may show off (default 0.5 pixel; with the
/// nominal judgement 1).
float PixelLimit() {
    if (const int live = BbLive::distant_points.load(std::memory_order_relaxed); live > 0) {
        return float(live) / 100.0f;
    }
    static const float set = [] {
        const char* env = std::getenv("BB_MESH_LOD_PIXELS");
        return env ? std::strtof(env, nullptr) : 0.0f;
    }();
    return set > 0.0f ? set : Nominal() ? 1.0f : 0.5f;
}

/// BB_MESH_LOD_GUARD: with the nominal judgement, a level whose measured worst error would show
/// as more than this is not used (pixels; texels in the shadow map; default 4).
float Guard() {
    static const float guard = [] {
        const char* env = std::getenv("BB_MESH_LOD_GUARD");
        const float value = env ? std::strtof(env, nullptr) : 0.0f;
        return value > 0.0f ? value : 4.0f;
    }();
    return guard;
}

/// Camera lists: fixed errors in mesh units (the game's are centimetres), as in mt-engine.
constexpr std::array<float, 5> CameraLimits{0.5f, 1.5f, 5.0f, 15.0f, 45.0f};

/// BB_MESH_LOD_ERROR: texels of the shadow map (default 0.5).
float Limit() {
    if (const int live = BbLive::shadow_texels.load(std::memory_order_relaxed); live > 0) {
        return float(live) / 100.0f;
    }
    static const float limit = [] {
        const char* env = std::getenv("BB_MESH_LOD_ERROR");
        const float value = env ? std::strtof(env, nullptr) : 0.0f;
        return value > 0.0f ? value : 0.5f;
    }();
    return limit;
}

bool Load(const std::filesystem::path& path, size_t points,
          std::vector<BbMeshLod::Level>& levels) {
    std::FILE* file = std::fopen(path.c_str(), "rb");
    if (!file) return false;
    const auto read = [&](void* to, size_t size) { return std::fread(to, 1, size, file) == size; };
    u32 head[3]{};
    bool good = read(head, sizeof(head)) && head[0] == FileMagic && head[1] == FileVersion &&
                head[2] <= 8;
    for (u32 i = 0; good && i < head[2]; ++i) {
        BbMeshLod::Level level;
        u32 count = 0;
        good = read(&level.error, 4) && read(&level.limit, 4) && read(&count, 4) && count <= (1u << 24) && count % 3 == 0;
        if (good) {
            level.indices.resize(count);
            good = read(level.indices.data(), count * 2ull);
            for (const u16 index : level.indices) good &= index < points;
            levels.push_back(std::move(level));
        }
    }
    std::fclose(file);
    if (!good) levels.clear();
    return good;
}

void Save(const std::filesystem::path& path, const std::vector<BbMeshLod::Level>& levels) {
    const auto temporary = std::filesystem::path{path.string() + ".new"};
    std::FILE* file = std::fopen(temporary.c_str(), "wb");
    if (!file) return;
    const u32 head[3] = {FileMagic, FileVersion, u32(levels.size())};
    bool good = std::fwrite(head, 1, sizeof(head), file) == sizeof(head);
    for (const auto& level : levels) {
        const u32 count = u32(level.indices.size());
        good &= std::fwrite(&level.error, 1, 4, file) == 4 &&
                std::fwrite(&level.limit, 1, 4, file) == 4 && std::fwrite(&count, 1, 4, file) == 4 &&
                std::fwrite(level.indices.data(), 2, count, file) == count;
    }
    good &= std::fclose(file) == 0;
    std::error_code error;
    if (good) std::filesystem::rename(temporary, path, error);
    else std::filesystem::remove(temporary, error);
}

} // namespace

static bool Setting(const char* value) {
    const char* env = std::getenv("BB_MESH_LOD");
    return env && (std::strcmp(env, value) == 0 || std::strcmp(env, "all") == 0);
}

/// The folder of made lists has a file for every mesh ever seen (and for every shape a changing
/// one had): at the start the oldest go once it is over BB_MESH_LOD_DISK_MB (256; 0: no limit).
static void Prune(const std::filesystem::path& folder) {
    const char* env = std::getenv("BB_MESH_LOD_DISK_MB");
    const u64 limit = (env && *env ? std::strtoull(env, nullptr, 10) : 256) << 20;
    if (limit == 0) return;
    struct File {
        std::filesystem::file_time_type time;
        u64 size;
        std::filesystem::path path;
    };
    std::vector<File> files;
    u64 total = 0;
    std::error_code error;
    for (std::filesystem::directory_iterator it{folder, error}, end; !error && it != end;
         it.increment(error)) {
        std::error_code e;
        const u64 size = it->file_size(e);
        const auto time = it->last_write_time(e);
        if (e || it->path().extension() != ".lod") continue;
        files.push_back({time, size, it->path()});
        total += size;
    }
    if (total <= limit) return;
    std::ranges::sort(files, {}, &File::time);
    size_t removed = 0;
    for (const File& file : files) {
        if (total <= limit - limit / 4) break;
        std::error_code e;
        if (std::filesystem::remove(file.path, e)) {
            total -= file.size;
            ++removed;
        }
    }
    std::printf("Mesh LOD: %zu old list files removed, %llu MiB kept\n", removed,
                (unsigned long long)(total >> 20));
}

// The app's "Distant models" while the game runs: both at once (BB_MESH_LOD=all) or neither.
bool MeshLod::ShadowsOn() {
    static const bool on = Setting("shadow");
    const int live = BbLive::simpler_models.load(std::memory_order_relaxed);
    return live < 0 ? on : live == 1;
}

bool MeshLod::CameraOn() {
    static const bool on = Setting("gbuffer");
    const int live = BbLive::simpler_models.load(std::memory_order_relaxed);
    return live < 0 ? on : live == 1;
}

bool MeshLod::ClustersOn() {
    static const bool on = [] {
        // On unless switched off: nothing visible changes. (Not for Bloodborne: the rasterizer
        // makes no MeshLod there.)
        const char* env = std::getenv("BB_CLUSTER_CULL");
        return !env || env[0] != '0';
    }();
    return on;
}

bool MeshLod::ShadowCullOn() {
    if (const int live = BbLive::shadow_cull.load(std::memory_order_relaxed); live >= 0) {
        return live == 1;
    }
    static const bool on = [] {
        const char* cull = std::getenv("BB_SHADOW_CULL");
        const char* log = std::getenv("BB_SHADOW_LOG");
        return (cull && cull[0] && cull[0] != '0') || (log && log[0] == '1');
    }();
    return on;
}

bool MeshLod::CullOn() {
    static const bool on = [] {
        const char* env = std::getenv("BB_VIEW_CULL");
        return env && env[0] == '1';
    }();
    return on;
}

MeshLod::MeshLod(const Instance& instance_, VideoCore::PageManager& pages_,
                 VideoCore::BufferCache& buffers_, Core::MemoryManager& memory_)
    : instance{instance_}, pages{pages_}, buffer_cache{buffers_}, memory{memory_} {
    arena = std::make_unique<VideoCore::Buffer>(instance, 0, ArenaBytes,
                                                VideoCore::MemoryType::Stream, "bbport mesh lists");
    folder = Common::FS::GetUserPath(Common::FS::PathType::UserDir) / "meshlod";
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    Prune(folder);
    if (const char* size = std::getenv("BB_CLUSTER_SIZE")) {
        run_triangles = std::clamp<u32>(std::strtoul(size, nullptr, 10), 16, 4096);
    }
    const auto one = [](const char* name) {
        const char* value = std::getenv(name);
        return value && value[0] == '1';
    };
    sort = one("BB_CLUSTER_SORT");
    cone = one("BB_CLUSTER_CONE");
    if (const char* gap = std::getenv("BB_CLUSTER_GAP")) {
        gap_triangles = std::min<u32>(std::strtoul(gap, nullptr, 10), 1u << 20);
    }
    const char* env = std::getenv("BB_GEOM_STATS");
    const char* env_log = std::getenv("BB_MESH_LOD_LOG");
    log = (env && env[0] == '1') || (env_log && env_log[0] == '1');
    worker = std::jthread{[this](std::stop_token stop) {
        // Low, but not SCHED_IDLE: beside the game's busy threads that hardly ever runs, and
        // the lists of a scene were still being made minutes later.
        setpriority(PRIO_PROCESS, static_cast<id_t>(gettid()), 10);
        while (true) {
            std::unique_ptr<Job> job;
            {
                std::unique_lock lock{mutex};
                if (!wake.wait(lock, stop, [this] { return !queue.empty(); })) return;
                // Those the last frames drew first, the largest of them first.
                const u32 now = current_frame.load(std::memory_order_relaxed);
                const auto worth = [&](const std::unique_ptr<Job>& job) {
                    const auto it = entries.find(job->key);
                    const bool drawn = it != entries.end() && now - it->second.seen <= 2;
                    return std::pair{drawn, job->key.count};
                };
                auto best = queue.begin();
                auto most = worth(*best);
                for (auto it = queue.begin() + 1; it != queue.end(); ++it) {
                    if (const auto here = worth(*it); here > most) {
                        best = it;
                        most = here;
                    }
                }
                job = std::move(*best);
                queue.erase(best);
            }
            if (job->key.camera == 2) {
                // Cluster culling: the list sorted by place, with its boxes (memory only).
                const auto sorted =
                    BbCluster::Sort(job->points, job->indices, run_triangles);
                job->sorted_runs = std::make_shared<const BbCluster::Runs>(
                    BbCluster::Build(job->points, sorted, run_triangles));
                if (cone) {
                    job->sorted_cones = std::make_shared<const std::vector<BbCluster::Cone>>(
                        BbCluster::Cones(job->points, sorted, run_triangles * 3));
                }
                job->levels = {{0.0f, 0.0f, sorted}};
                std::scoped_lock lock{mutex};
                done.push_back(std::move(job));
                continue;
            }
            // One file for a mesh and the errors asked of it (shadows: in steps of two).
            const int step =
                job->camera ? 0 : int(std::floor(std::log2(job->allowed)));
            u64 hash = XXH3_64bits(job->points.data(), job->points.size() * 12);
            hash = XXH3_64bits_withSeed(job->indices.data(), job->indices.size() * 2, hash);
            hash = XXH3_64bits_withSeed(job->look.data(), job->look.size() * 8, hash);
            const auto path = folder / (job->camera ? fmt::format("{:016x}_c.lod", hash)
                                                    : fmt::format("{:016x}_{}.lod", hash, step));
            if (!Load(path, job->points.size(), job->levels)) {
                job->levels = job->camera
                                  ? BbMeshLod::Levels(job->points, job->indices, CameraLimits,
                                                      job->look)
                                  : BbMeshLod::Levels(job->points, job->indices,
                                                      std::ldexp(1.0f, step));
                Save(path, job->levels);
            }
            std::scoped_lock lock{mutex};
            done.push_back(std::move(job));
        }
    }};
    std::printf("Mesh LOD: shadows %d (%g texels), camera %d (%g pixels), judged by the %s (guard %g), "
                "view cull %d, lists in %s\n",
                int(ShadowsOn()), Limit(), int(CameraOn()), PixelLimit(),
                Nominal() ? "nominal limit" : "measured error", Guard(), int(CullOn()),
                folder.string().c_str());
}

MeshLod::~MeshLod() {
    worker.request_stop();
    wake.notify_all();
}

void MeshLod::Watch(const Ranges& ranges, bool watch) {
    watched_pages.Watch(ranges, watch, [this](u64 page, bool on) {
        if (on) {
            pages.UpdatePageWatchers<true>(page, Page);
        } else {
            pages.UpdatePageWatchers<false>(page, Page);
        }
    });
    watching.store(watched_pages.Size(), std::memory_order_release);
}

void MeshLod::Written(VAddr address, u64 size) {
    if (watching.load(std::memory_order_acquire) == 0 || size == 0) return;
    std::scoped_lock lock{mutex};
    // (A very large range is not asked page by page: every entry is looked at.)
    if (size <= (1u << 20) && !watched_pages.Watched(address, size)) return;
    // A few thousand meshes, and writes near them are rare: all are looked at. The lists stay:
    // the next use compares the bytes (Recheck).
    for (auto& [key, entry] : entries) {
        if (!entry.watching) continue;
        if (BbPageWatch::Touches(entry.watched, address, size)) {
            Watch(entry.watched, false);
            entry.watching = false;
            Outdate(entry);
            ++entry.writes;
        }
    }
}

// The bytes the lists stand for: the indices as they lie in the buffer, the positions they name
// and the attributes that told the seams.
static u64 HashOf(std::span<const uint16_t> indices, std::span<const BbMeshLod::Position> points,
                  std::span<const u64> look) {
    u64 hash = XXH3_64bits(indices.data(), indices.size() * 2);
    hash = XXH3_64bits_withSeed(points.data(), points.size() * 12, hash);
    return XXH3_64bits_withSeed(look.data(), look.size() * 8, hash);
}

/// One number for each vertex's attributes; empty without streams.
static std::vector<u64> Looks(std::span<const MeshLod::Stream> streams,
                              std::span<const uint16_t> original) {
    std::vector<u64> look;
    if (streams.empty()) return look;
    look.assign(original.size(), 0);
    for (const auto& stream : streams) {
        for (size_t i = 0; i < original.size(); ++i) {
            look[i] = XXH3_64bits_withSeed(
                reinterpret_cast<const void*>(stream.base + u64(original[i]) * stream.stride),
                stream.bytes, look[i]);
        }
    }
    return look;
}

static std::vector<BbMeshLod::Position> Positions(VAddr vertices, u32 stride,
                                                  std::span<const uint16_t> original) {
    std::vector<BbMeshLod::Position> points(original.size());
    for (size_t i = 0; i < original.size(); ++i) {
        std::memcpy(points[i].data(),
                    reinterpret_cast<const void*>(vertices + u64(original[i]) * stride), 12);
    }
    return points;
}

u64 MeshLod::Hash(const Key& key, const Draw& draw, const Entry& entry) const {
    const auto points = Positions(draw.vertices, draw.stride, *entry.original);
    const auto look = Looks({entry.streams.data(), entry.stream_count}, *entry.original);
    return HashOf({reinterpret_cast<const uint16_t*>(draw.indices), key.count}, points, look);
}

void MeshLod::GiveUp(const Key& key, const char* why, VAddr address, u64 size) {
    Retry& retry = rewritten[key];
    ++retry.times;
    retry.until = frame + (30u << std::min(retry.times, 8u));
    retry.count = key.count;
    retry.why = why;
    retry.address = address;
    retry.size = size;
}

bool MeshLod::GivenUp(const Key& key) const {
    const auto it = rewritten.find(key);
    return it != rewritten.end() && frame < it->second.until;
}

bool MeshLod::Recheck(const Key& key, const Draw& draw) {
    Entry copy;
    {
        std::scoped_lock lock{mutex};
        const auto it = entries.find(key);
        if (it == entries.end()) return false;
        Entry& entry = it->second;
        if (!entry.watching) {
            Watch(entry.watched, true);
            entry.watching = true;
        }
        copy.id = entry.id;
        copy.writes = entry.writes;
        copy.hash = entry.hash;
        copy.original = entry.original;
        copy.watched = entry.watched;
        copy.asked = entry.asked;
        copy.streams = entry.streams;
        copy.stream_count = entry.stream_count;
    }
    for (const auto& [address, size] : copy.watched) {
        if (!memory.IsValidGpuMapping(address, 0)) {
            return false;
        }
    }
    for (const auto& [address, size] : copy.asked) {
        if (GpuWrote(address, size)) {
            return false;
        }
    }
    const bool same = Hash(key, draw, copy) == copy.hash;
    copied_this_frame += u64(key.count) * 2 + copy.original->size() * 12;
    ++rechecked;
    std::scoped_lock lock{mutex};
    const auto it = entries.find(key);
    if (it == entries.end() || it->second.id != copy.id || it->second.writes != copy.writes) {
        return false;
    }
    // Changed, or written so often that comparing costs more than it wins.
    if (!same || ++it->second.rechecks > 256) {
        changed += !same;
        GiveUp(key, same ? "written too often" : "data changed");
        Watch(it->second.watched, false);
        Outdate(it->second);
        entries.erase(it);
        return false;
    }
    return true;
}

bool MeshLod::GpuWrote(VAddr address, u64 size) {
    return exact ? buffer_cache.GpuWroteBytes(address, size) : buffer_cache.IsRegionGpuModified(address, size);
}

// No lock of this class is held while the buffer cache is asked anything: a thread that holds its
// locks may be on its way into Written().
void MeshLod::Start(const Key& key, const Draw& draw, u32 kind) {
    const bool camera = kind == 1, clusters = kind == 2;
    bool by_page_only = false; // (mesh_exact: the pages say written, the bytes do not)
    const auto written = [&](VAddr address, u64 size) -> const char* {
        const char* why = buffer_cache.GpuModifiedWhy(address, size);
        if (why && exact && !buffer_cache.GpuWroteBytes(address, size)) {
            by_page_only = true;
            return nullptr;
        }
        return why;
    };
    const auto unusable = [&](const char* why, VAddr address = 0, u64 size = 0) {
        std::scoped_lock lock{mutex};
        GiveUp(key, why, address, size);
        Note(camera, Outcome::Unreadable, key.count);
    };
    const u64 index_bytes = u64(draw.count) * 2;
    if (!draw.indices || !draw.vertices || !memory.IsValidGpuMapping(draw.indices, 0) ||
        memory.ClampRangeSize(draw.indices, index_bytes) != index_bytes) {
        return unusable("indices not mapped");
    }
    if (const char* why = written(draw.indices, index_bytes)) {
        return unusable(why, draw.indices, index_bytes); // (the indices)
    }
    auto job = std::make_unique<Job>();
    job->key = key;
    job->camera = camera;
    const u32 streams = camera ? draw.stream_count : 0;
    // The mesh is what its indices name, not all of the pool below the highest one.
    auto compact = BbMeshLod::CompactIndices(
        {reinterpret_cast<const uint16_t*>(draw.indices), draw.count});
    job->indices = std::move(compact.indices);
    const auto original =
        std::make_shared<const std::vector<uint16_t>>(std::move(compact.original));
    job->original = original;
    // The bytes the lists will stand for, as exact ranges (the GPU is asked about these) and as
    // pages (watched).
    std::vector<std::pair<VAddr, u64>> used{{draw.indices, index_bytes}};
    std::vector<uint16_t> sorted = *original;
    std::ranges::sort(sorted);
    const auto add = [&](VAddr base, u32 stride, u32 bytes) {
        for (const uint16_t index : sorted) {
            const VAddr at = base + u64(index) * stride;
            auto& last = used.back();
            if (at >= last.first && at <= last.first + last.second + 64) {
                last.second = std::max<u64>(last.second, at + bytes - last.first);
            } else {
                used.emplace_back(at, bytes);
            }
        }
    };
    add(draw.vertices, draw.stride, 12);
    for (u32 i = 0; i < streams; ++i) {
        add(draw.streams[i].base, draw.streams[i].stride, draw.streams[i].bytes);
    }
    std::vector<VAddr> touched;
    for (const auto& [address, size] : used) {
        if (!memory.IsValidGpuMapping(address, 0) ||
            memory.ClampRangeSize(address, size) != size) {
            return unusable("vertices not mapped");
        }
        if (const char* why = written(address, size)) {
            return unusable(why, address, size); // (the vertices)
        }
        for (VAddr page = address & ~(Page - 1); page < address + size; page += Page) {
            touched.push_back(page);
        }
    }
    std::ranges::sort(touched);
    touched.erase(std::unique(touched.begin(), touched.end()), touched.end());
    Ranges ranges;
    for (const VAddr page : touched) {
        if (!ranges.empty() && ranges.back().first + ranges.back().second == page) {
            ranges.back().second += Page;
        } else {
            ranges.emplace_back(page, Page);
        }
    }
    {
        std::scoped_lock lock{mutex};
        // Watched before the copy: a write during it is noticed.
        Entry entry;
        entry.seen = frame;
        entry.id = job->id = next_id++;
        entry.watched = ranges;
        entry.watching = true;
        entry.original = original;
        entry.streams = draw.streams;
        entry.stream_count = streams;
        entry.asked = used;
        spared += by_page_only;
        Watch(entry.watched, true);
        entries.emplace(key, std::move(entry));
    }
    job->points = Positions(draw.vertices, draw.stride, *original);
    job->look = Looks({draw.streams.data(), streams}, *original);
    BbGeom::Box box{{INFINITY, INFINITY, INFINITY}, {-INFINITY, -INFINITY, -INFINITY}};
    bool finite = true;
    for (const auto& p : job->points) {
        for (int c = 0; c < 3; ++c) {
            finite &= std::isfinite(p[c]);
            box.low[c] = std::min(box.low[c], p[c]);
            box.high[c] = std::max(box.high[c], p[c]);
        }
    }
    // Of the copy itself, not of the memory read again: if the game wrote in between, the
    // entry is already marked and the comparison before its first use fails.
    std::vector<uint16_t> copied(job->indices.size());
    for (size_t i = 0; i < copied.size(); ++i) {
        copied[i] = (*original)[job->indices[i]];
    }
    const u64 hash = HashOf(copied, job->points, job->look);
    copied_this_frame += index_bytes + original->size() * 12;
    if (kind == 3) {
        std::scoped_lock lock{mutex};
        const auto it = entries.find(key);
        if (it == entries.end() || it->second.id != job->id || !finite) return;
        it->second.box = box;
        it->second.boxed = it->second.ready = true;
        it->second.hash = hash;
        it->second.points = u32(job->points.size());
        return;
    }
    if (clusters) {
        // One pass over the indices: done here, nothing to wait for.
        auto runs = std::make_shared<const BbCluster::Runs>(
            BbCluster::Build(job->points, job->indices, run_triangles));
        std::shared_ptr<const std::vector<BbCluster::Cone>> cones;
        if (cone) {
            cones = std::make_shared<const std::vector<BbCluster::Cone>>(
                BbCluster::Cones(job->points, job->indices, run_triangles * 3));
        }
        std::scoped_lock lock{mutex};
        const auto it = entries.find(key);
        if (it == entries.end() || it->second.id != job->id) return;
        Entry& entry = it->second;
        entry.runs = std::move(runs);
        entry.cones = std::move(cones);
        entry.box = box;
        entry.boxed = entry.ready = true;
        entry.hash = hash;
        entry.points = u32(job->points.size());
        if (sort) {
            queue.push_back(std::move(job));
            wake.notify_one();
        }
        return;
    }
    if (!camera) {
        // The error the shadow lists are made for: this draw's limit.
        job->allowed = Limit() / BbMeshLod::TexelsPerUnit(draw.matrix, box, draw.half_width,
                                                          draw.half_height);
    }
    const float degenerate = BbMeshLod::Degenerate(job->points, job->indices);
    std::scoped_lock lock{mutex};
    const auto it = entries.find(key);
    if (it == entries.end() || it->second.id != job->id) return;
    Entry& entry = it->second;
    const bool no_size = !camera && (!(job->allowed > 0) || !std::isfinite(job->allowed));
    if (!finite || no_size) {
        if (entry.watching) Watch(entry.watched, false);
        GiveUp(key, !finite ? "positions not finite" : "no texel size (behind the light)");
        Outdate(it->second);
        entries.erase(it);
        return;
    }
    entry.box = box;
    entry.boxed = true;
    entry.hash = hash;
    entry.points = u32(job->points.size());
    entry.degenerate = degenerate;
    queue.push_back(std::move(job));
    wake.notify_one();
}

void MeshLod::TakeResults() {
    while (!done.empty()) {
        const auto job = std::move(done.front());
        done.pop_front();
        const auto it = entries.find(job->key);
        if (it == entries.end() || it->second.id != job->id) continue;
        Entry& entry = it->second;
        const bool order = job->key.camera == 2;
        for (auto& level : job->levels) {
            const u64 size = level.indices.size() * 2;
            const u64 at = (arena_used + 3) & ~u64(3);
            if (at + size > ArenaBytes) {
                arena_full = true; // the rest is drawn whole until the next Reset
                break;
            }
            for (u16& index : level.indices) {
                index = (*job->original)[index]; // back to the vertex buffer's numbers
            }
            std::memcpy(arena->mapped_data.data() + at, level.indices.data(), size);
            arena->Flush(at, size);
            arena_used = at + size;
            if (order) {
                entry.sorted_at = at;
                entry.sorted_runs = job->sorted_runs;
                entry.sorted_cones = job->sorted_cones;
                ++sorted_meshes;
            } else {
                entry.levels.push_back(
                    {level.error, level.error, level.limit, at, u32(level.indices.size())});
            }
        }
        entry.ready = true;
    }
}

void MeshLod::NewFrame() {
    const u32 now = BbStats::frame_number.load(std::memory_order_relaxed);
    if (now == frame) return;
    frame = now;
    current_frame.store(now, std::memory_order_relaxed);
    copied_this_frame = 0;
    static const bool exact_started = [] {
        const char* env = std::getenv("BB_MESH_EXACT");
        return env && env[0] == '1';
    }();
    const int exact_live = BbLive::mesh_exact.load(std::memory_order_relaxed);
    if (const bool wanted = exact_live < 0 ? exact_started : exact_live != 0; wanted != exact) {
        exact = wanted;
        // What was given up for a GPU write is asked anew (its wait grows to minutes).
        std::scoped_lock lock{mutex};
        std::erase_if(rewritten, [](const auto& item) {
            return std::string_view{item.second.why}.starts_with("written by the GPU");
        });
    }
    if (retired && now - reset_frame > RetiredFrames) retired.reset();
    bool over;
    {
        std::scoped_lock lock{mutex};
        TakeResults();
        over = arena_full || entries.size() > MaxTracked || rewritten.size() > MaxTracked ||
               camera_meshes.size() > MaxTracked;
    }
    static const bool may_reset = [] {
        const char* env = std::getenv("BB_MESH_LOD_RESET");
        return !(env && env[0] == '0');
    }();
    if (over && may_reset && !retired && now - reset_frame >= ResetPause) {
        reset_frame = now;
        Reset();
    }
    if (log || BbLive::diagnose.load(std::memory_order_relaxed)) Report();
}

std::optional<MeshLod::List> MeshLod::Shadow(const Draw& draw) {
    NewFrame();
    if (draw.count < FewestIndices || draw.count % 3 != 0 || draw.stride < 12) {
        Note(false, Outcome::TooSmall, draw.count);
        return {};
    }
    const Key key{draw.indices, draw.vertices, draw.count, draw.stride};
    BbGeom::Box box;
    std::vector<Placed> levels;
    Ranges ranges;
    bool known = false, given_up = false, ready = false, stale = false;
    {
        std::scoped_lock lock{mutex};
        given_up = GivenUp(key);
        if (const auto it = entries.find(key); it != entries.end()) {
            known = true;
            ready = it->second.ready;
            stale = !it->second.watching;
            box = it->second.box;
            levels = it->second.levels;
            ranges = it->second.asked;
            it->second.seen = frame;
        }
    }
    for (Placed& level : levels) {
        level.error = BbMeshLod::Judged(level.measured, level.limit, Nominal(), Limit() / Guard());
    }
    if (!known) {
        if (given_up) {
            Note(false, Outcome::GivenUp, draw.count);
        } else if (copied_this_frame < CopyPerFrame) {
            Start(key, draw, 0);
        } else {
            Note(false, Outcome::Waiting, draw.count);
        }
        return {};
    }
    if (!ready || levels.empty()) {
        Note(false, ready ? Outcome::NothingWon : Outcome::Waiting, draw.count);
        return {};
    }
    const float texels =
        BbMeshLod::TexelsPerUnit(draw.matrix, box, draw.half_width, draw.half_height);
    if (log && texel_sizes.size() < 4096) texel_sizes.push_back(1.0f / texels);
    const int level = BbMeshLod::Choose(levels, texels, Limit());
    if (level < 0) {
        Note(false, Outcome::TooCoarse, draw.count);
        return {};
    }
    if (stale && (copied_this_frame >= CopyPerFrame || !Recheck(key, draw))) {
        Note(false, Outcome::Waiting, draw.count);
        return {};
    }
    // A GPU write on the way does not fault: asked at every use.
    for (const auto& [address, size] : ranges) {
        if (GpuWrote(address, size)) {
            Note(false, Outcome::Unreadable, draw.count);
            return {};
        }
    }
    Note(false, Outcome::Simpler, draw.count);
    return List{arena->Handle(), levels[level].offset, levels[level].count};
}

std::optional<MeshLod::List> MeshLod::Camera(const Draw& draw, bool whole, bool follower) {
    NewFrame();
    if (draw.count < FewestIndices || draw.count % 3 != 0) {
        Note(true, Outcome::TooSmall, draw.count);
        return {};
    }
    CameraMesh& mesh = camera_meshes[draw.indices * 0x9E3779B97F4A7C15ull ^ draw.count];
    if (!mesh.vertices) mesh.vertices = draw.vertices;
    if (!draw.vertices || mesh.vertices != draw.vertices || draw.stride < 12) {
        // The same indices over other vertices (another figure of the same make), or unknown
        // ones: no list here, and none for the mesh for a while.
        mesh.blocked_until = frame + 2;
        mesh.vertices = draw.vertices;
        Note(true, Outcome::NotEligible, draw.count);
        return {};
    }
    if (mesh.frame != frame) {
        // The frame that was: a copy some pass drew but the G-buffer did not, while the G-buffer
        // drew the mesh, means a pass was not told to its copy (other constants): then no two
        // passes may be trusted to agree, and every copy stays whole.
        bool gbuffer = false, stray = false;
        for (const auto& [id, copy] : mesh.copies) {
            if (copy.seen != mesh.frame) continue;
            gbuffer |= copy.in_gbuffer;
            stray |= !copy.in_gbuffer;
        }
        if (gbuffer && stray) mesh.blocked_until = frame + 600;
        std::erase_if(mesh.copies,
                      [&](const auto& item) { return item.second.seen + 2 < frame; });
        mesh.frame = frame;
    }
    const Key key{draw.indices, draw.vertices, draw.count, draw.stride, 1};
    BbGeom::Box box;
    std::vector<Placed> levels;
    Ranges ranges;
    bool known = false, given_up = false, ready = false, stale = false, boxed = false;
    {
        std::scoped_lock lock{mutex};
        given_up = GivenUp(key);
        if (const auto it = entries.find(key); it != entries.end()) {
            known = true;
            ready = it->second.ready;
            boxed = it->second.boxed;
            stale = !it->second.watching;
            box = it->second.box;
            levels = it->second.levels;
            ranges = it->second.asked;
            it->second.seen = frame;
        }
    }
    for (Placed& level : levels) {
        level.error =
            BbMeshLod::Judged(level.measured, level.limit, Nominal(), PixelLimit() / Guard());
    }
    Copy& copy = mesh.copies[draw.copy];
    if (copy.seen != frame) {
        copy.seen = frame;
        copy.in_gbuffer = false;
        // This frame's list, for every draw of the copy.
        copy.list.reset();
        const bool before = copy.state.frame + 1 == frame;
        const int own = copy.state.At(frame, levels);
        const int any = mesh.all.At(frame, levels);
        const int level = before ? own : any;
        if (level >= 0 && frame >= mesh.blocked_until &&
            (!stale || (copied_this_frame < CopyPerFrame && Recheck(key, draw)))) {
            bool safe = true;
            for (const auto& [address, size] : ranges) {
                safe &= !GpuWrote(address, size);
            }
            if (safe) copy.list = List{arena->Handle(), levels[level].offset, levels[level].count};
        }
    }
    copy.in_gbuffer |= draw.builds;
    // A draw whose box is wholly outside one plane shows nothing with any list (every list is
    // made of the box's own points): it asks for nothing.
    const bool unseen = draw.proven && boxed &&
                        BbGeom::OutsidePlanes(draw.matrix, box, draw.minus_w_near) != 0 &&
                        draw.depth_clip;
    if (!follower && !unseen) {
        const float allowed =
            whole || !draw.proven || !boxed
                ? 0.0f
                : BbMeshLod::Allowed(draw.matrix, box, draw.half_width, draw.half_height,
                                     draw.minus_w_near, PixelLimit());
        copy.state.Need(allowed);
        mesh.all.At(frame, levels);
        mesh.all.Need(allowed);
    }
    if (!known && !given_up && draw.builds && copied_this_frame < CopyPerFrame) {
        Start(key, draw, 1);
    }
    Note(true,
         copy.list        ? Outcome::Simpler
         : whole || frame < mesh.blocked_until ? Outcome::KeptWhole
         : given_up       ? Outcome::GivenUp
         : !ready         ? Outcome::Waiting
         : levels.empty() ? Outcome::NothingWon
                          : Outcome::TooCoarse,
         draw.count);
    return copy.list;
}

bool MeshLod::Culled(const Draw& draw, bool camera) {
    NewFrame();
    if (!draw.proven || !draw.vertices || draw.count % 3 != 0) return false;
    Key key{draw.indices, draw.vertices, draw.count, draw.stride, camera ? 1u : 0u};
    BbGeom::Box box;
    Ranges ranges;
    bool stale = false;
    {
        std::scoped_lock lock{mutex};
        const auto it = entries.find(key);
        if (it == entries.end() || !it->second.boxed) return false;
        stale = !it->second.watching;
        box = it->second.box;
        ranges = it->second.asked;
    }
    for (int c = 0; c < 3; ++c) {
        box.low[c] -= draw.grow[c];
        box.high[c] += draw.grow[c];
    }
    unsigned outside = BbGeom::OutsidePlanes(draw.matrix, box, draw.minus_w_near);
    if (!draw.depth_clip) outside &= ~unsigned(BbGeom::Near | BbGeom::Far);
    if (!outside) return false;
    if (stale && (copied_this_frame >= CopyPerFrame || !Recheck(key, draw))) return false;
    for (const auto& [address, size] : ranges) {
        if (GpuWrote(address, size)) return false;
    }
    Note(camera, Outcome::Culled, draw.count);
    return true;
}

int MeshLod::DrawSort() {
    static const int mode = [] {
        const char* env = std::getenv("BB_DRAW_SORT");
        if (!env) return 0;
        return std::string_view{env} == "1" ? 1 : std::string_view{env} == "unsafe" ? 2 : 0;
    }();
    return mode;
}

bool MeshLod::HiddenOn() {
    return HiddenCull::On();
}

void MeshLod::Reset() {
    auto fresh = std::make_unique<VideoCore::Buffer>(instance, 0, ArenaBytes,
                                                     VideoCore::MemoryType::Stream,
                                                     "bbport mesh lists");
    size_t meshes;
    {
        std::scoped_lock lock{mutex};
        meshes = entries.size();
        for (auto& [key, entry] : entries) {
            if (entry.watching) Watch(entry.watched, false);
            Outdate(entry);
        }
        entries.clear();
        rewritten.clear();
        queue.clear();
        done.clear();
    }
    std::printf("Mesh LOD: lists made anew (%zu meshes, %llu MiB of %llu in use%s)\n", meshes,
                (unsigned long long)(arena_used >> 20), (unsigned long long)(ArenaBytes >> 20),
                arena_full ? ", full" : "");
    camera_meshes.clear();
    recent.clear();
    orders.clear();
    unproven.clear();
    retired = std::move(arena);
    arena = std::move(fresh);
    arena_used = 0;
    arena_full = false;
    ++resets;
}

void MeshLod::MakeAnew() {
    if (retired) {
        std::printf("Mesh LOD: not made anew, the last lists still wait for the GPU\n");
        return;
    }
    reset_frame = BbStats::frame_number.load(std::memory_order_relaxed);
    Reset();
}

MeshLod::Sizes MeshLod::GrowthSizes() {
    std::scoped_lock lock{mutex};
    return {entries.size(), rewritten.size(), camera_meshes.size(), recent.size(),
            arena_used,     ArenaBytes,       resets};
}

void MeshLod::Outdate(Entry& entry) {
    if (entry.stale) {
        entry.stale->store(true, std::memory_order_release);
        entry.stale.reset();
    }
}

std::optional<BbGeom::Box> MeshLod::Bounds(const Draw& draw, Stale* stale_out) {
    NewFrame();
    if (!draw.proven || !draw.vertices || draw.stride < 12 || draw.count % 3 != 0) {
        return std::nullopt;
    }
    // The boxes the cluster culling has, else a box of its own (kind 3).
    Key key{draw.indices, draw.vertices, draw.count, draw.stride, 2};
    BbGeom::Box box;
    Ranges ranges;
    bool found = false, stale = false, known = false, given_up = false;
    {
        std::scoped_lock lock{mutex};
        for (const u32 kind : {2u, 3u}) {
            key.camera = kind;
            const auto it = entries.find(key);
            if (it == entries.end()) continue;
            known = true;
            if (!it->second.boxed) continue;
            found = true;
            stale = !it->second.watching;
            box = it->second.box;
            ranges = it->second.asked;
            if (stale_out) {
                // (A write between here and the caller's use raises it: asked under the same lock.)
                if (!it->second.stale) it->second.stale = std::make_shared<std::atomic<bool>>(false);
                *stale_out = it->second.stale;
            }
            break;
        }
        if (!found) given_up = GivenUp(key);
    }
    if (!found) {
        if (!known && !given_up && copied_this_frame < CopyPerFrame) Start(key, draw, 3);
        return std::nullopt;
    }
    if (stale && (copied_this_frame >= CopyPerFrame || !Recheck(key, draw))) return std::nullopt;
    for (const auto& [address, size] : ranges) {
        if (GpuWrote(address, size)) return std::nullopt;
    }
    for (int c = 0; c < 3; ++c) {
        box.low[c] -= draw.grow[c];
        box.high[c] += draw.grow[c];
    }
    return box;
}

MeshLod::Cut MeshLod::Clusters(
    const Draw& draw, const std::function<void(const BbCluster::Runs&, std::vector<uint8_t>&)>& hide) {
    NewFrame();
    // The camera's passes of a mesh take one list each frame: the sorted one only where no draw
    // of the frame before showed the order (a shadow map holds depths alone: any order).
    bool take_sorted = draw.shadow;
    if (!draw.shadow && sort) {
        Order& order = orders[draw.indices * 0x9E3779B97F4A7C15ull ^ draw.count];
        if (order.frame != frame) {
            order.sorted = order.frame + 1 == frame && !order.matters;
            order.matters = false;
            order.frame = frame;
        }
        order.matters |= draw.order_matters;
        take_sorted = order.sorted && !draw.order_matters;
        order_kept += draw.order_matters;
    }
    // (A grown box does not say where a run's triangles are: the hulls keep their list.)
    if (!draw.proven || draw.Grown() || !draw.vertices || draw.stride < 12 ||
        draw.count < FewestClusterIndices || draw.count % 3 != 0) {
        return {};
    }
    const Key key{draw.indices, draw.vertices, draw.count, draw.stride, 2};
    std::shared_ptr<const BbCluster::Runs> runs, sorted_runs;
    std::shared_ptr<const std::vector<BbCluster::Cone>> cones, sorted_cones;
    Ranges ranges;
    u64 id = 0, sorted_at = 0;
    bool known = false, given_up = false, stale = false;
    {
        std::scoped_lock lock{mutex};
        given_up = GivenUp(key);
        if (const auto it = entries.find(key); it != entries.end()) {
            const Entry& entry = it->second;
            known = true;
            runs = entry.runs;
            cones = entry.cones;
            sorted_runs = entry.sorted_runs;
            sorted_cones = entry.sorted_cones;
            sorted_at = entry.sorted_at;
            stale = !entry.watching;
            id = entry.id;
            ranges = entry.asked;
        }
    }
    if (!known) {
        if (!given_up && copied_this_frame < CopyPerFrame) Start(key, draw, 2);
        return {}; // the next draw of it has the boxes
    }
    if (!runs) return {};
    if (stale && (copied_this_frame >= CopyPerFrame || !Recheck(key, draw))) return {};
    // A GPU write on the way does not fault: asked at every use.
    for (const auto& [address, size] : ranges) {
        if (GpuWrote(address, size)) return {};
    }
    const bool sorted = take_sorted && sorted_runs;
    const BbCluster::Runs& used = sorted ? *sorted_runs : *runs;
    const auto* turns = (sorted ? sorted_cones : cones).get();
    Recent& seen = recent[key];
    const Tested* found = nullptr;
    for (const Tested& tested : seen.at) {
        if (tested.id == id && tested.sorted == sorted && tested.depth_clip == draw.depth_clip &&
            tested.minus_w_near == draw.minus_w_near && tested.culled_turn == draw.culled_turn &&
            std::memcmp(&tested.matrix, &draw.matrix, sizeof(draw.matrix)) == 0) {
            found = &tested;
            break;
        }
    }
    if (!found) {
        Tested& tested = seen.at[seen.next++ % seen.at.size()];
        tested.id = id;
        tested.sorted = sorted;
        tested.matrix = draw.matrix;
        tested.depth_clip = draw.depth_clip;
        tested.minus_w_near = draw.minus_w_near;
        tested.culled_turn = draw.culled_turn;
        BbCluster::Test(used,
                        BbCluster::MakePlanes(draw.matrix, draw.depth_clip, draw.minus_w_near),
                        visible);
        // Short gaps are drawn along: on the Adreno 740 one more range costs about 0.8 us, as much
        // as some 900 triangles outside the view (docs/mt/perf.md).
        tested.outside =
            BbCluster::Merge(used, visible, gap_triangles / run_triangles, tested.ranges);
        // BB_CLUSTER_CONE: only counted, to see whether leaving them out would be worth it.
        tested.turned = 0;
        if (turns && draw.culled_turn != 0) {
            const BbCluster::Eye eye = BbCluster::EyeOf(draw.matrix);
            for (u32 run = 0; run < used.count; ++run) {
                if (visible[run] &&
                    BbCluster::TurnedAway((*turns)[run], used, run, eye, draw.culled_turn)) {
                    tested.turned += std::min(used.indices - run * used.each, used.each);
                }
            }
        }
        found = &tested;
    }
    const std::vector<BbCluster::Range>* drawn_ranges = &found->ranges;
    if (hide) {
        // What the cover hides differs from frame to frame: never kept.
        BbCluster::Test(used, BbCluster::MakePlanes(draw.matrix, draw.depth_clip, draw.minus_w_near),
                        visible);
        hide(used, visible);
        BbCluster::Merge(used, visible, gap_triangles / run_triangles, hidden_ranges);
        drawn_ranges = &hidden_ranges;
    }
    const bool camera = !draw.shadow;
    clustered[camera][0] += draw.count;
    clustered[camera][1] += found->outside;
    clustered[camera][2] += drawn_ranges->size();
    u64 drawn = 0;
    for (const auto& range : *drawn_ranges) drawn += range.count;
    left_out[camera] += draw.count - drawn;
    turned[camera] += found->turned;
    Cut cut{drawn_ranges, {}, found->outside};
    if (sorted) cut.sorted = std::pair{arena->Handle(), sorted_at};
    return cut;
}

void MeshLod::Unproven(u64 program, const char* why, u32 count) {
    auto& [reason, draws, indices] = unproven[program];
    reason = why;
    ++draws;
    indices += count;
}

void MeshLod::Report() {
    const s64 now = std::chrono::steady_clock::now().time_since_epoch().count();
    if (now - reported_at < 5'000'000'000) return;
    reported_at = now;
    static constexpr const char* Names[] = {"not-eligible", "too-small",  "unreadable",
                                            "given-up",     "waiting",    "nothing-won",
                                            "kept-whole",   "too-coarse", "simpler",
                                            "culled"};
    for (u32 view = 0; view < 2; ++view) {
        std::printf("MeshLod %s outcomes (draws/indices, last 5 s):", view ? "camera" : "shadow");
        for (u32 i = 0; i < u32(Outcome::Count); ++i) {
            std::printf(" %s %llu/%.2fM", Names[i], (unsigned long long)outcomes[view][i].first,
                        outcomes[view][i].second / 1e6);
        }
        std::printf("\n");
    }
    outcomes = {};
    for (u32 view = 0; view < 2; ++view) {
        const auto& [tested, outside, ranges] = clustered[view];
        if (tested) {
            std::printf("MeshLod %s clusters: %.2fM indices tested, %.1f%% outside the view, "
                        "%.1f%% left out, %.1f%% of the drawn turned away, %llu ranges\n",
                        view ? "camera" : "shadow", tested / 1e6, 100.0 * outside / tested,
                        100.0 * left_out[view] / tested,
                        100.0 * turned[view] / std::max<u64>(tested - left_out[view], 1),
                        (unsigned long long)ranges);
        }
    }
    clustered = {};
    left_out = {};
    turned = {};
    if (sort) {
        std::printf("MeshLod sort: %llu meshes sorted, %llu draws whose order shows\n",
                    (unsigned long long)sorted_meshes, (unsigned long long)order_kept);
        order_kept = 0;
    }
    std::ranges::sort(texel_sizes);
    if (!texel_sizes.empty()) {
        std::printf("MeshLod shadow units a texel: min %.3g median %.3g max %.3g\n",
                    texel_sizes.front(), texel_sizes[texel_sizes.size() / 2], texel_sizes.back());
    }
    texel_sizes.clear();
    for (const auto& [program, what] : unproven) {
        const auto& [why, draws, indices] = what;
        std::printf("MeshLod unproven vs %016llx: %s, %llu draws, %.2fM indices\n",
                    (unsigned long long)program, why, (unsigned long long)draws, indices / 1e6);
    }
    unproven.clear();
    std::scoped_lock lock{mutex};
    u64 written = 0;
    for (const auto& [key, entry] : entries) written += entry.writes;
    std::printf("MeshLod: %zu meshes, %zu failed, %llu writes near them, %llu compared, %llu "
                "changed, lists %.1f MB\n",
                entries.size(), rewritten.size(), (unsigned long long)written,
                (unsigned long long)rechecked, (unsigned long long)changed, arena_used / 1e6);
    if (exact) {
        std::printf("MeshLod exact GPU writes: %llu meshes made that their pages alone would have given up\n",
                    (unsigned long long)spared);
    }
    // All that failed by why (for the GPU's writes: which test said so), then the heaviest.
    std::map<std::string_view, std::pair<u32, u64>> whys;
    for (const auto& [key, retry] : rewritten) {
        auto& [meshes, indices] = whys[retry.why];
        ++meshes;
        indices += retry.count;
    }
    for (const auto& [why, total] : whys) {
        std::printf("MeshLod given up: %.*s: %u meshes, %.2fM indices\n", int(why.size()),
                    why.data(), total.first, total.second / 1e6);
    }
    // BB_GPU_WRITE_LOG: who wrote what was given up for a GPU write, once or all the time.
    if (BbWriteLog::On()) {
        struct By {
            u32 ranges = 0, one_frame = 0, few = 0, many = 0;
            u64 bytes = 0;
        };
        std::map<std::pair<std::string_view, u64>, By> writers;
        u32 unseen = 0;
        for (const auto& [key, retry] : rewritten) {
            if (!retry.size || !std::string_view{retry.why}.starts_with("written by the GPU")) {
                continue;
            }
            const auto seen = BbWriteLog::Get().Over(retry.address, retry.size);
            if (!seen.writes) {
                ++unseen;
                continue;
            }
            By& by = writers[{seen.writer.kind, seen.writer.program}];
            ++by.ranges;
            by.bytes += retry.size;
            ++(seen.frames == 1 ? by.one_frame : seen.frames <= 10 ? by.few : by.many);
        }
        for (const auto& [writer, by] : writers) {
            std::printf("MeshLod GPU writes by %.*s %016llx: %u ranges (%.1f MB); written in one "
                        "frame %u, in 2-10 frames %u, in more %u\n",
                        int(writer.first.size()), writer.first.data(),
                        (unsigned long long)writer.second, by.ranges, by.bytes / 1e6, by.one_frame,
                        by.few, by.many);
        }
        if (unseen) std::printf("MeshLod GPU writes: %u ranges with no write logged\n", unseen);
    }
    std::vector<const Retry*> failed;
    for (const auto& [key, retry] : rewritten) failed.push_back(&retry);
    std::ranges::sort(failed, std::greater{}, [](const Retry* r) { return r->count; });
    for (size_t i = 0; i < std::min<size_t>(failed.size(), 10); ++i) {
        std::printf("MeshLod failed %zu: %u indices, %s, %u times\n", i, failed[i]->count,
                    failed[i]->why, failed[i]->times);
    }
    std::vector<const std::pair<const Key, Entry>*> heaviest;
    for (const auto& item : entries) heaviest.push_back(&item);
    std::ranges::sort(heaviest, std::greater{}, [](const auto* item) { return item->first.count; });
    for (size_t i = 0; i < std::min<size_t>(heaviest.size(), 10); ++i) {
        const auto& [key, entry] = *heaviest[i];
        // (One mesh may be here three times: its shadow lists, camera lists and boxes. Boxes have no levels.)
        static constexpr const char* Kinds[] = {"shadow", "camera", "cluster boxes", "box"};
        std::printf("MeshLod heavy %zu (%s): %u indices, %u points, %.1f%% degenerate, %s, levels:", i,
                    Kinds[key.camera & 3], key.count, entry.points, entry.degenerate * 100.0,
                    entry.ready ? "ready" : "being made");
        for (const Placed& level : entry.levels) {
            std::printf(" %u@%.3g", level.count, level.error);
        }
        std::printf("\n");
    }
}

} // namespace Vulkan

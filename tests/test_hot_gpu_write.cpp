// SPDX-License-Identifier: GPL-3.0-or-later
// The buffer cache's page tracker with a model of the game's memory and the GPU's copy: what the game writes into a
// hot page (left writable, no trap) reaches the copy before the GPU owns the page, and a readback of the GPU's range
// never puts older bytes over the game's.
#include "video_core/buffer_cache/memory_tracker.h"
#include <cstdio>
#include <memory>
#include <set>
#include <vector>

using namespace VideoCore;
std::uint64_t runtime_disabled_optimizations, runtime_experiment_bits; // no switch set

static std::set<VAddr> guarded; // write-protected pages
struct PageManager::Impl {};
PageManager::PageManager(Vulkan::Rasterizer*) {}
PageManager::~PageManager() = default;
template <bool track, bool is_read>
void PageManager::UpdatePageWatchersForRegion(VAddr base, RegionBits& mask) const {
    if (is_read) return;
    for (const auto& [from, to] : mask)
        for (size_t p = from; p < to; ++p) track ? (void)guarded.insert(base + p * 4096) : (void)guarded.erase(base + p * 4096);
}
template void PageManager::UpdatePageWatchersForRegion<true, false>(VAddr, RegionBits&) const;
template void PageManager::UpdatePageWatchersForRegion<false, false>(VAddr, RegionBits&) const;
template void PageManager::UpdatePageWatchersForRegion<true, true>(VAddr, RegionBits&) const;
template void PageManager::UpdatePageWatchersForRegion<false, true>(VAddr, RegionBits&) const;

static int failed = 0;
#define CHECK(x) ((x) ? 0 : (++failed, std::printf("line %d: %s\n", __LINE__, #x)))

constexpr VAddr Base = 0x10000000;
constexpr size_t Words = 64 * 1024; // 256 KiB: one fault window
struct Model {
    PageManager pages{nullptr};
    std::unique_ptr<MemoryTracker> tracker = std::make_unique<MemoryTracker>(pages);
    std::vector<u32> game = std::vector<u32>(Words), copy = std::vector<u32>(Words);
    std::vector<std::pair<size_t, size_t>> gpu_ranges;
    size_t late = ~size_t{0}; // a word the game writes just after the next upload was copied

    bool Guarded(size_t word) const { return guarded.contains(Base + word / 1024 * 4096); }
    void Write(size_t word, u32 value) { // the game's store, with the fault handler
        if (Guarded(word)) {
            const VAddr at = Base + word * 4;
            tracker->InvalidateRegion(at, 4, [&] {
                Download();
                tracker->MarkRegionAsCpuModified(at, 4);
            });
        }
        CHECK(!Guarded(word));
        game[word] = value;
    }
    void Download() {
        for (const auto& [from, to] : gpu_ranges) std::copy(&copy[from], &copy[to], &game[from]);
        gpu_ranges.clear();
        tracker->UnmarkRegionAsGpuModified(Base, Words * 4);
    }
    void Bind(size_t from, size_t to, bool written) {
        std::vector<std::pair<u64, u64>> ranges;
        bool blocked = false;
        tracker->ForEachUploadRange(
            Base + from * 4, (to - from) * 4, written, [&](u64 at, u64 size) { ranges.emplace_back(at, size); },
            [&] {
                for (const auto& [at, size] : ranges)
                    std::copy_n(&game[(at - Base) / 4], size / 4, &copy[(at - Base) / 4]);
                if (late != ~size_t{0}) {
                    if (Guarded(late)) blocked = true; // the writer waits in the fault handler
                    else game[late] = 77;
                }
            });
        if (written) gpu_ranges.emplace_back(from, to);
        if (blocked) Write(late, 77);
        late = ~size_t{0};
    }
    void MakeHot() { // the game writes it in every frame
        for (int frame = 0; frame < 6; ++frame) {
            ++BbStats::frame_number;
            ++BbStats::hot_epoch;
            Bind(0, Words, false);
            Write(0, frame);
        }
        Bind(0, Words, false);
        CHECK(BbStats::hot_pages.load() > 0 && !Guarded(0) && !Guarded(5000));
    }
};

int main() {
    { // written since the upload of this epoch, then the GPU writes other words of the page
        Model m;
        m.MakeHot();
        m.Write(5000, 42);
        m.Bind(4096, 6144, true);
        CHECK(m.Guarded(5000));
        CHECK(m.copy[5000] == 42); // the GPU sees it
        m.Write(4100, 1);          // makes the GPU's range come back
        CHECK(m.game[5000] == 42); // and the game keeps it
    }
    guarded.clear();
    BbStats::hot_pages = 0;
    { // written between the copy of the upload and the protection
        Model m;
        m.MakeHot();
        ++BbStats::hot_epoch;
        m.late = 5000;
        m.Bind(4096, 6144, true);
        m.Write(4100, 1);
        CHECK(m.game[5000] == 77);
        m.Bind(4096, 6144, false);
        CHECK(m.copy[5000] == 77);
    }
    guarded.clear();
    BbStats::hot_pages = 0;
    { // the pages the GPU does not write stay hot, and are uploaded again in the next epoch
        Model m;
        m.MakeHot();
        m.Bind(4096, 6144, true);
        CHECK(!m.Guarded(0) && !m.Guarded(8192));
        m.Write(8192, 9);
        ++BbStats::hot_epoch;
        m.Bind(8192, 9216, false);
        CHECK(m.copy[8192] == 9);
    }
    if (failed) return 1;
    std::puts("hot pages and GPU writes: ok");
}

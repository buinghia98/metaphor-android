// SPDX-License-Identifier: GPL-3.0-or-later
// The real texture cache (texture_cache.cpp, image_info.cpp, host_compatibility.cpp) over a model of the game's
// memory, of its write-protected pages and of what lies in each level of each image on the chip: memory is used
// again and again for other textures, and what a draw samples must be what the memory holds.
#include "bbport_title.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/buffer_cache/buffer_cache.h"
#include "video_core/page_manager.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_runtime.h"
#include "video_core/texture_cache/bb_button_legend.h"
#include "video_core/texture_cache/texture_cache.h"
#include <cstdio>
#include <cstring>
#include <map>
#include <random>
#include <sys/mman.h>
#include <xxhash.h>

using namespace VideoCore;
extern "C" std::uint64_t runtime_disabled_optimizations, runtime_experiment_bits;
std::uint64_t runtime_disabled_optimizations, runtime_experiment_bits; // no switch set
void assert_fail_impl() { std::printf("an ASSERT failed\n"); std::abort(); }
void unreachable_impl() { std::printf("unreachable\n"); std::abort(); }
bool Common::Log::ShouldLog(Common::Log::Level) { return false; }

// ---- the pages the cache protects
static std::map<u64, int> watchers;
struct PageManager::Impl {};
PageManager::PageManager(Vulkan::Rasterizer*) {}
PageManager::~PageManager() = default;
void PageManager::NoteImageFault(VAddr, u64, u32, u32, u32, u32) {}
bool PageManager::IsWriteProtected(VAddr a) const { return watchers.contains(a >> 12); }
bool PageManager::DeniesReads(VAddr) const { return false; }
template <bool track>
void PageManager::UpdatePageWatchers(VAddr addr, u64 size) const {
    for (u64 p = addr >> 12; p < (addr + size + 4095) >> 12; ++p)
        if (track) ++watchers[p];
        else if (--watchers.at(p) == 0) watchers.erase(p);
}
template void PageManager::UpdatePageWatchers<true>(VAddr, u64) const;
template void PageManager::UpdatePageWatchers<false>(VAddr, u64) const;

// ---- the chip: a number for what each level holds
static std::map<u64, std::vector<u64>> chip; // by image_uid
static u64 uploads = 0, copies_done = 0;
static u64 Hash(VAddr a, u64 n) { return XXH3_64bits(reinterpret_cast<const void*>(a), n); }
Common::IncrementalIdProvider<u64> Image::global_image_uid{};
UniqueImage::~UniqueImage() = default;
Image::Image(const Vulkan::Instance&, Vulkan::Runtime& r, Common::SlotVector<ImageView>& v, const ImageInfo& i)
    : guest_begin{i.guest_address}, guest_end{i.guest_address + i.guest_size}, info{i}, guest_info{i}, runtime{&r},
      slot_image_views{&v} {
    image_uid = global_image_uid.Next();
    mip_hashes.resize(info.resources.levels);
    backing = &backing_images.emplace_back();
    chip[image_uid].assign(info.resources.levels, 0);
}
Image::~Image() { chip.erase(image_uid); }
ImageView::~ImageView() = default;
ImageView::ImageView(const Vulkan::Instance&, const ImageViewInfo& i, const Image&) : info{i} {}
ImageView& Image::FindView(const ImageViewInfo& i, bool) {
    if (backing->image_view_ids.empty())
        backing->image_view_ids.push_back(slot_image_views->insert(runtime->GetInstance(), i, *this));
    return (*slot_image_views)[backing->image_view_ids[0]];
}
void Vulkan::Runtime::UploadImage(Image* dst, const Buffer*, std::span<const vk::BufferImageCopy> copies) {
    ++uploads;
    for (const auto& c : copies) {
        const u32 m = c.imageSubresource.mipLevel;
        chip[dst->image_uid][m] = Hash(dst->info.guest_address + c.bufferOffset, dst->info.mips_layout[m].size);
    }
    dst->flags &= ~ImageFlagBits::Dirty;
}
static void Copied(Image* src, Image* dst) { // the end of each copy in vk_runtime.cpp
    ++copies_done;
    dst->flags |= src->flags & ImageFlagBits::GpuModified;
    dst->flags &= ~ImageFlagBits::Dirty;
}
void Vulkan::Runtime::CopyImage(Image* src, Image* dst) {
    const auto &from = chip[src->image_uid]; auto& to = chip[dst->image_uid];
    for (size_t m = 0; m < std::min(from.size(), to.size()); ++m) to[m] = from[m];
    Copied(src, dst);
}
void Vulkan::Runtime::CopyMip(Image* src, Image* dst, u32 mip, u32) {
    chip[dst->image_uid][mip] = chip[src->image_uid][0];
    Copied(src, dst);
}
std::pair<const Buffer*, u64> BufferCache::ObtainBufferForImage(VAddr, u32) { return {nullptr, 0}; }
bool BufferCache::IsRegionGpuModified(VAddr, size_t) { return false; }
std::pair<const Buffer*, u64> TileManager::DetileImage(const Buffer* b, u64 o, const ImageInfo&, u32) { return {b, o}; }
TileManager::TileManager(const Vulkan::Instance& i, Vulkan::Scheduler& s, Vulkan::Runtime& r, StreamBuffer& b)
    : instance{i}, scheduler{s}, runtime{r}, stream_buffer{b} {}
TileManager::~TileManager() = default;
BlitHelper::BlitHelper(const Vulkan::Instance& i, Vulkan::Scheduler& s) : instance{i}, scheduler{s} {}
BlitHelper::~BlitHelper() = default;
Sampler::~Sampler() = default;
BbLegend::Style BbLegend::Current() { return Style::PlayStation; }
bool BbLegend::Live() { return false; }
bool BbTexHome::Enabled() { return false; }
extern "C" const TitleProfile* runtime_title(void) { static const TitleProfile t{}; return &t; }

// ---- the model
static int failed = 0;
#define CHECK(x) ((x) ? 0 : (++failed, std::printf("line %d: %s\n", __LINE__, #x)))
template <class T> T& Hollow() { // an object the cache only passes on
    alignas(64) static unsigned char bytes[sizeof(T)];
    return *reinterpret_cast<T*>(bytes);
}
struct Model {
    static constexpr u64 Size = 64 << 20;
    VAddr memory;
    Vulkan::Scheduler scheduler;
    PageManager pages{nullptr};
    TextureCache cache{Hollow<Vulkan::Instance>(), scheduler, Hollow<Vulkan::Runtime>(), nullptr,
                       Hollow<BufferCache>(), pages};
    u64 faults = 0, next = 1;

    Model() {
        void* m = mmap(reinterpret_cast<void*>(0x2000000000), Size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
        memory = reinterpret_cast<VAddr>(m);
        if (m == MAP_FAILED || (memory >> 40) != 0) { std::printf("no memory below 1 TiB\n"); std::exit(1); }
    }
    ~Model() { scheduler.NextTick(); watchers.clear(); munmap(reinterpret_cast<void*>(memory), Size); }
    // What the game's stores do: a protected page traps once, then the page is written.
    void Write(VAddr at, u64 size, u64 what) {
        for (u64 done = 0; done < size;) {
            const VAddr a = at + done;
            const u64 n = std::min<u64>(size - done, 4096 - (a & 4095));
            if (watchers.contains(a >> 12)) { ++faults; cache.InvalidateMemory(a, 8); }
            CHECK(!watchers.contains(a >> 12));
            for (u64 i = 0; i < n; ++i) reinterpret_cast<u8*>(a)[i] = u8((what * 0x9E3779B97F4A7C15ull) >> ((a + i) % 57));
            done += n;
        }
    }
    static TextureCache::ImageDesc Texture(VAddr at, u32 side, u32 levels, vk::Format format = vk::Format::eBc7SrgbBlock,
                                           u32 layers = 1) {
        TextureCache::ImageDesc d;
        d.info.pixel_format = format;
        d.info.props.is_block = format == vk::Format::eBc7SrgbBlock || format == vk::Format::eBc7UnormBlock ||
                                format == vk::Format::eBc3UnormBlock;
        d.info.num_bits = d.info.props.is_block ? 128 : 32;
        d.info.type = AmdGpu::ImageType::Color2D;
        d.info.size = {side, side, 1};
        d.info.pitch = side;
        d.info.resources = {levels, layers};
        d.info.guest_address = at;
        d.info.UpdateSize();
        return d;
    }
    // A draw that samples it: the image, brought up to date.
    Image& Bind(TextureCache::ImageDesc d) {
        ++scheduler.tick;
        const ImageId id = cache.FindImage(d);
        cache.FindTexture(id, d);
        return cache.GetImage(id);
    }
    bool Right(const Image& image, const ImageInfo& asked) const {
        for (u32 m = 0; m < asked.resources.levels; ++m)
            if (chip[image.image_uid][m] != Hash(asked.guest_address + asked.mips_layout[m].offset, asked.mips_layout[m].size)) return false;
        return true;
    }
    bool Sample(const TextureCache::ImageDesc& d) { return Right(Bind(d), d.info); }
    void Load(const TextureCache::ImageDesc& d) { Write(d.info.guest_address, d.info.guest_size, ++next); }
    Image& Draw(TextureCache::ImageDesc d, u64 picture) { // the chip draws into it
        ++scheduler.tick;
        d.type = TextureCache::BindingType::RenderTarget;
        const ImageId id = cache.FindImage(d);
        cache.FindRenderTarget(id, d);
        Image& image = cache.GetImage(id);
        chip[image.image_uid][0] = picture;
        return image;
    }
};

static void SameSizeMoreLevels() { // the door of 0.9.7
    Model m;
    const auto face = Model::Texture(m.memory, 512, 1), door = Model::Texture(m.memory, 512, 10);
    m.Load(face); CHECK(m.Sample(face));
    m.Load(door); CHECK(m.Sample(door)); // the face's picture was copied over the door's
    for (int i = 0; i < 100; ++i) CHECK(m.Sample(door));
}
static void OldTextureAtALevel() {
    Model m;
    const auto door = Model::Texture(m.memory, 512, 10);
    const auto face = Model::Texture(m.memory, 512, 1), small = Model::Texture(m.memory + door.info.mips_layout[1].offset, 256, 1);
    m.Load(face); m.Load(small); CHECK(m.Sample(face)); CHECK(m.Sample(small));
    m.Load(door); CHECK(m.Sample(door)); // the small one's picture went into level 1
}
static void DirtyMarkLost() {
    Model m;
    const auto all = Model::Texture(m.memory, 1024, 11), fewer = Model::Texture(m.memory, 1024, 10);
    const auto small = Model::Texture(m.memory + all.info.mips_layout[1].offset, 512, 1);
    m.Load(all); CHECK(m.Sample(small)); CHECK(m.Sample(all));
    m.Load(fewer); CHECK(m.Sample(fewer)); // the copy of a level marked the whole old image as up to date
}
static void SmallOneBesideOthers() { // only looked at by a hash: all of it counts
    Model m;
    auto small = Model::Texture(m.memory + 256, 8, 1, vk::Format::eR8G8B8A8Unorm);
    m.Write(m.memory, 4096, 1); CHECK(m.Sample(small));
    for (int i = 0; i < 4; ++i) {
        m.Write(m.memory, 16, 10 + i); // its neighbour in the page: from here on the page is open
        m.Write(small.info.guest_address + small.info.guest_size - 64, 64, 20 + i);
        CHECK(m.Sample(small));
    }
}
static void FirstAndLastPageGivenUp() {
    Model m;
    const auto t = Model::Texture(m.memory + 2048, 128, 1);
    const VAddr end = t.info.guest_address + t.info.guest_size;
    m.Load(t); CHECK(m.Sample(t));
    m.Write(m.memory, 16, 3); m.Write(t.info.guest_address, 1024, 4); CHECK(m.Sample(t));
    m.Write(end, 16, 5); m.Write(end - 1024, 1024, 6); CHECK(m.Sample(t));
}
static TextureCache::ImageDesc Target(VAddr at, u32 side, u32 layers) {
    return Model::Texture(at, side, 1, vk::Format::eR8G8B8A8Unorm, layers);
}
static void WhatTheChipDrewStays() { // the same place with two layers: the drawing comes along
    Model m;
    m.Load(Target(m.memory, 256, 2));
    m.Draw(Target(m.memory, 256, 1), 4711);
    CHECK(chip[m.Bind(Target(m.memory, 256, 2)).image_uid][0] == 4711);
}
static void DrawnWithANeighbour() { // ... also when the game wrote beside it, in a page it shares
    Model m;
    m.Load(Target(m.memory + 256, 8, 2));
    m.Draw(Target(m.memory + 256, 8, 1), 4712);
    m.Write(m.memory, 16, 9);
    CHECK(chip[m.Bind(Target(m.memory + 256, 8, 2)).image_uid][0] == 4712);
}
static void DrawnThenLoadedOver() { // ... but memory loaded over it since is what counts
    Model m;
    m.Load(Target(m.memory, 256, 1));
    m.Draw(Target(m.memory, 256, 1), 4713);
    m.Load(Target(m.memory, 256, 2));
    CHECK(m.Sample(Target(m.memory, 256, 2)));
}
static void TheChipCopiesOverTextures() { // a copy on the chip over a range with two textures in it
    Model m;
    const auto a = Model::Texture(m.memory, 128, 1), b = Model::Texture(m.memory + a.info.guest_size, 128, 1);
    m.Load(a); m.Load(b); CHECK(m.Sample(a)); CHECK(m.Sample(b));
    const u64 size = a.info.guest_size * 2;
    m.cache.InvalidateMemoryFromGPU(m.memory, size);
    m.cache.GpuCopiedOver(m.memory, size);
    std::memset(reinterpret_cast<void*>(m.memory), 77, size); // no fault: the chip wrote it
    CHECK(m.Sample(a)); CHECK(m.Sample(b));
}
static void TheCheckRepairs() { // whatever way a picture gets old: here memory changed without a fault
    Model m;
    std::vector<TextureCache::ImageDesc> all;
    for (u32 i = 0; i < 40; ++i) all.push_back(Model::Texture(m.memory + i * 0x60000, 512, 1 + i % 10));
    for (const auto& d : all) m.Load(d), CHECK(m.Sample(d));
    const auto drawn = Target(m.memory + 40 * 0x60000, 256, 1);
    m.Load(drawn); m.Draw(drawn, 4714);
    const auto frames = [&](int n) {
        while (n--) { BbStats::frame_number.fetch_add(1); m.cache.CheckPictures(); }
    };
    frames(200);
    CHECK(BbStats::textures_compared.load() > 100);
    CHECK(BbStats::textures_old.load() == 0); // nothing is repaired without need
    for (const u32 i : {3u, 17u, 39u}) std::memset(reinterpret_cast<void*>(all[i].info.guest_address), 5 + i, all[i].info.guest_size);
    std::memset(reinterpret_cast<void*>(drawn.info.guest_address), 1, 4096);
    CHECK(!m.Sample(all[17]));
    frames(60);
    CHECK(BbStats::textures_old.load() == 3);
    for (const auto& d : all) CHECK(m.Sample(d));
    CHECK(chip[m.Bind(drawn).image_uid][0] == 4714); // the chip's own is left alone
    frames(200);
    CHECK(BbStats::textures_old.load() == 3);
}
static void ManyTimesAgain(unsigned seed) {
    Model m;
    std::mt19937 random(seed);
    const auto any = [&](u32 n) { return u32(random() % n); };
    constexpr vk::Format formats[] = {vk::Format::eBc7SrgbBlock, vk::Format::eBc7UnormBlock, vk::Format::eBc3UnormBlock, vk::Format::eR8G8B8A8Unorm};
    std::map<VAddr, TextureCache::ImageDesc> live;
    u64 wrong = 0, sampled = 0;
    for (int step = 0; step < 6000; ++step) {
        const VAddr at = m.memory + any(12) * 0x60000 + (any(3) == 0 ? 256 * any(16) : 0);
        const u32 bits = 5 + any(5), side = 1u << bits; // 32 to 512
        const auto d = Model::Texture(at, side, 1 + any(bits), formats[any(4)]);
        for (auto it = live.begin(); it != live.end();) { // what the game freed for it
            const auto& o = it->second.info;
            it = o.guest_address < at + d.info.guest_size && at < o.guest_address + o.guest_size ? live.erase(it) : std::next(it);
        }
        m.Load(d);
        live[at] = d;
        for (int i = 0; i < 6; ++i) {
            auto it = live.begin(); std::advance(it, any(u32(live.size())));
            if (any(4) == 0) { // a part of it is changed
                const auto& o = it->second.info;
                const u64 from = any(o.guest_size), n = 1 + any(u32(std::min<u64>(o.guest_size - from, 5000)));
                m.Write(o.guest_address + from, n, ++m.next);
            }
            ++sampled; wrong += !m.Sample(it->second);
        }
        if (any(20) == 0) m.scheduler.tick += 40;
        if (any(3) == 0) m.scheduler.NextTick();
    }
    std::printf("seed %u: %llu draws, %llu with an old picture (%llu uploads, %llu copies, %llu faults)\n", seed,
                (unsigned long long)sampled, (unsigned long long)wrong, (unsigned long long)uploads,
                (unsigned long long)copies_done, (unsigned long long)m.faults);
    CHECK(wrong == 0);
}

int main() {
    SameSizeMoreLevels();
    OldTextureAtALevel();
    DirtyMarkLost();
    SmallOneBesideOthers();
    FirstAndLastPageGivenUp();
    WhatTheChipDrewStays();
    DrawnWithANeighbour();
    DrawnThenLoadedOver();
    TheChipCopiesOverTextures();
    TheCheckRepairs();
    for (unsigned seed = 1; seed <= 4; ++seed) ManyTimesAgain(seed);
    std::printf(failed ? "%d checks failed\n" : "textures over used memory: all right\n", failed);
    return failed != 0;
}

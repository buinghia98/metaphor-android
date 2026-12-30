// SPDX-License-Identifier: GPL-2.0-or-later
#include "video_core/renderer_vulkan/vk_picture_check.h"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <thread>

#include <pthread.h>
#include <sys/resource.h>
#include <unistd.h>

#include "bbport_toggles.h"
#include "video_core/buffer_cache/buffer_cache.h"
#include "video_core/renderer_vulkan/vk_mesh_lod.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/texture_cache/texture_cache.h"

extern "C" {
#include "../../../../src/runtime_heap_check.h"
#include "../../../../src/runtime_memory_search.h"
}

namespace Vulkan {

namespace {
constexpr u32 MostReports = 24, MostSearches = 3;

u32 Frame() {
    return BbStats::frame_number.load(std::memory_order_relaxed);
}

/// Where in the game's memory the wrong number lies, on a thread of its own.
void Search(u32 frame, u32 number, float length) {
    std::thread([frame, number, length] {
        pthread_setname_np(pthread_self(), "bb:PicSearch");
        setpriority(PRIO_PROCESS, static_cast<id_t>(gettid()), 10); // this thread only
        const std::array<u32, 2> wanted{number, std::bit_cast<u32>(length)};
        std::array<RuntimeMemoryHit, 48> hits;
        const size_t found = runtime_memory_search(wanted.data(), 2, 2, hits.data(), hits.size());
        std::printf("Picture check (frame %u): %.9g or the length %.9g lies at %zu places in the game's memory\n",
                    frame, std::bit_cast<float>(number), length, found);
        for (size_t i = 0; i < std::min(found, hits.size()); ++i) {
            const auto& hit = hits[i];
            std::printf("  %#llx (%s):", (unsigned long long)hit.address, hit.which ? "length" : "number");
            for (const u32 word : hit.around) std::printf(" %.6g", std::bit_cast<float>(word));
            std::printf("\n");
            if (runtime_heap_check_on && hit.address) runtime_heap_check_history(hit.address, hit.address + 4);
        }
        std::fflush(stdout);
    }).detach();
}
} // namespace

PictureCheck::PictureCheck(VideoCore::BufferCache& buffers_, VideoCore::TextureCache& textures_)
    : buffers{buffers_}, textures{textures_} {}

void PictureCheck::Seen(VAddr indices, u32 count, VAddr constants,
                        const BbAxisWatch::Matrix& world) {
    static const bool on = [] {
        const char* env = std::getenv("BB_PICTURE_WATCH");
        return !(env && env[0] == '0');
    }();
    if (!on || reports >= MostReports) {
        return;
    }
    const u32 frame = Frame();
    const auto change = watch.See(indices * 0x9E3779B97F4A7C15ull ^ count, frame, world);
    if (!change) {
        return;
    }
    ++reports;
    std::printf("Picture check (frame %u): a mesh grew along %c from %.6g to %.6g: indices %#llx x %u, "
                "constants %#llx, matrix",
                frame, 'x' + change->axis, change->before, change->now, (unsigned long long)indices, count,
                (unsigned long long)constants);
    for (u32 i = 0; i < 12; ++i) std::printf(" %.6g", std::bit_cast<float>(world[i]));
    std::printf("\n");
    std::fflush(stdout);
    if (searches < MostSearches) {
        ++searches;
        compare = true;
        Search(frame, change->largest, change->now);
    }
}

void PictureCheck::Order(const std::string& words, MeshLod* lists) {
    const auto has = [&](const char* word) { return words.find(word) != std::string::npos; };
    std::printf("Picture check (frame %u): asked for \"%.40s\"\n", Frame(), words.c_str());
    compare |= has("compare");
    if (has("buffers")) {
        std::printf("Picture check: every buffer copy is made again (%llu MiB of the game's memory)\n",
                    (unsigned long long)(buffers.UploadAllAgain() >> 20));
    }
    if (has("textures")) {
        std::printf("Picture check: %zu textures are uploaded again at their next use\n", textures.UploadAllAgain());
    }
    if (has("lists") && lists) {
        lists->MakeAnew();
    }
    std::fflush(stdout);
}

void PictureCheck::Poll(MeshLod* lists) {
    static const char* file = std::getenv("BB_PICTURE_CHECK");
    const u32 frame = Frame();
    if (collecting_from != 0) {
        if (frame < collecting_from + 2) return; // one whole frame at least
        collecting_from = 0;
        buffers.CompareCopies();
        return;
    }
    if (const auto now = std::chrono::steady_clock::now(); file && now - looked > std::chrono::milliseconds(500)) {
        looked = now;
        if (access(file, F_OK) == 0) {
            std::ifstream in{file};
            std::string words{std::istreambuf_iterator<char>{in}, {}};
            in.close();
            std::erase_if(words, [](char c) { return static_cast<unsigned char>(c) < 32; });
            unlink(file);
            Order(words, lists);
        }
    }
    if (compare) {
        compare = false;
        collecting_from = frame ? frame : 1;
        buffers.NoteCopies();
    }
}

} // namespace Vulkan

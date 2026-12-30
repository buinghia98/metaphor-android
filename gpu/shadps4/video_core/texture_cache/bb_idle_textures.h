// SPDX-License-Identifier: GPL-2.0-or-later
// bbport BB_TEX_IDLE_MB: textures not used for a while go long before the collector's budget is near
// (docs/mt/memory.md "Idle textures"; tests/test_idle_textures.cpp). This is the choice only, free of
// Vulkan: whether to remove now, how much at most, and after what idle time; texture_cache.cpp walks
// its LRU list from the longest unused and removes what the game can give it again.
//
// It cannot go round for ever. What the frames use is touched every frame and is never idle. What is
// used again only after a while and was removed in between "comes back"; where much comes back, the
// idle time doubles (30, 60, 120, 240 s) until it no longer does, and falls a step after ten quiet minutes.
#pragma once

#include <algorithm>
#include <cstdint>
#include <unordered_map>

namespace BbIdle {

struct Policy {
    static constexpr std::uint64_t MiB = 1ull << 20;
    static constexpr std::uint32_t MaxIdle = 240, ReturnSeconds = 60;
    static constexpr std::uint32_t PerFrame = 4;             ///< removed in one frame at most
    static constexpr std::uint64_t BytesPerFrame = 32 * MiB; ///< and about this much
    static constexpr std::uint64_t FrameNs = 16'000'000;

    std::uint64_t limit = 3584 * MiB; ///< of the device memory really in use (InUse); 0: off
    std::uint32_t base_idle = 30;     ///< seconds

    std::uint64_t removed = 0, removed_bytes = 0, returned = 0; ///< since the start

    /// What is really in use: the driver's number less the room left free inside the allocator's blocks, which it goes
    /// on counting when images are freed, and less what was removed and only waits for the chip to be done with it.
    static std::uint64_t InUse(std::uint64_t device, std::uint64_t blocks, std::uint64_t allocated,
                               std::uint64_t waiting) {
        const std::uint64_t gone_already = (blocks > allocated ? blocks - allocated : 0) + waiting;
        return device > gone_already ? device - gone_already : 0;
    }

    std::uint32_t Idle() const {
        return idle ? idle : base_idle;
    }

    struct Allowance {
        std::uint32_t images = 0;
        std::uint64_t bytes = 0; ///< guest bytes to remove at most (the last image may go over)
    };
    /// What may be removed now (the collector runs several times a frame).
    Allowance Now(std::uint64_t used, std::uint64_t now_ns) {
        Judge(now_ns);
        if (limit == 0 || used <= limit) return {};
        if (now_ns - frame_start >= FrameNs) {
            frame_start = now_ns;
            frame_images = 0;
            frame_bytes = 0;
        }
        if (frame_images >= PerFrame || frame_bytes >= BytesPerFrame) return {};
        // To the mark and no further.
        return {PerFrame - frame_images, std::min(BytesPerFrame - frame_bytes, used - limit)};
    }

    void Removed(std::uint64_t key, std::uint64_t bytes, std::uint64_t now_ns) {
        ++removed;
        removed_bytes += bytes;
        ++window_removed;
        ++frame_images;
        frame_bytes += bytes;
        gone[key] = now_ns;
    }

    /// An image was made. `key`: its memory in the game and its size.
    void Made(std::uint64_t key, std::uint64_t now_ns) {
        const auto it = gone.find(key);
        if (it == gone.end()) return;
        if (now_ns - it->second <= ReturnSeconds * 1'000'000'000ull) {
            ++returned;
            ++window_returned;
        }
        gone.erase(it);
    }

    static std::uint64_t Key(std::uint64_t address, std::uint64_t bytes) {
        return address * 0x9E3779B97F4A7C15ull ^ bytes;
    }

private:
    /// Once a minute: the idle time by what came back.
    void Judge(std::uint64_t now_ns) {
        constexpr std::uint64_t Minute = 60'000'000'000ull;
        if (window_start == 0) window_start = now_ns;
        if (now_ns - window_start < Minute) return;
        if (window_returned > 8 && window_returned * 4 > window_removed) {
            idle = std::min(MaxIdle, Idle() * 2);
            quiet = 0;
        } else if (window_removed != 0 && window_returned * 16 <= window_removed && ++quiet >= 10) {
            // Ten minutes of removing with next to nothing coming back: a step down again.
            idle = std::max(base_idle, Idle() / 2);
            quiet = 0;
        }
        window_start = now_ns;
        window_removed = window_returned = 0;
        for (auto it = gone.begin(); it != gone.end();) {
            it = now_ns - it->second > ReturnSeconds * 1'000'000'000ull ? gone.erase(it) : std::next(it);
        }
    }

    std::uint32_t idle = 0; ///< 0: base_idle
    std::uint32_t quiet = 0;
    std::uint64_t window_start = 0, window_removed = 0, window_returned = 0;
    std::uint64_t frame_start = 0, frame_bytes = 0;
    std::uint32_t frame_images = 0;
    std::unordered_map<std::uint64_t, std::uint64_t> gone; ///< removed lately: when
};

} // namespace BbIdle

// SPDX-License-Identifier: GPL-2.0-or-later
// bbport: the game's SMAA (SMAA 1x: edges, weights, blend) takes the size of its pictures from constants in its
// buffers (1/1920, 1/1080 and the like; its programs hold no size of their own). When the whole frame is drawn smaller
// (bbport_output.h) those passes get a copy of their constants with the drawn size in their place, so that every sample
// lands where SMAA means it to. The area and search textures stay. (tests/test_real_output.cpp)
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

#include "video_core/renderer_vulkan/scene_resolution.h"

namespace BbSmaaSize {

/// Whether the program is one of the game's SMAA passes (vertex and pixel programs of the three).
inline bool Program(std::uint64_t hash) {
    for (const std::uint64_t h : {0x45380b05ull, 0x45f5aeb7ull, 0xf7bea545ull, 0x53e99bf6ull, 0x61ee62c6ull,
                                  0xacd4a402ull}) {
        if (hash == h) return true;
    }
    return false;
}

/// Constants at most this large are looked at.
constexpr std::size_t MaxBytes = 4096;

/// Writes the drawn size over the full size in `words`; returns how many were written over. A part in 100,000 is allowed:
/// the game may have rounded 1/1920 another way (its screen constants hold 1920, 1080, 1/1920, 1/1080: a frame capture).
inline unsigned Patch(std::uint32_t* words, std::size_t count, Vulkan::SceneResolution::Size drawn) {
    const float w = float(drawn.width), h = float(drawn.height);
    const float from[4] = {1.0f / 1920.0f, 1.0f / 1080.0f, 1920.0f, 1080.0f};
    const float to[4] = {1.0f / w, 1.0f / h, w, h};
    unsigned written = 0;
    for (std::size_t i = 0; i < count; ++i) {
        float value;
        std::memcpy(&value, &words[i], 4);
        for (int k = 0; k < 4; ++k) {
            if (value > from[k] * 0.99999f && value < from[k] * 1.00001f) {
                std::memcpy(&words[i], &to[k], 4);
                ++written;
                break;
            }
        }
    }
    return written;
}

/// PORT-PAD3 bbport_live.h smaa_small (0 never, 1 always, else before SGSR 1): whether SMAA drawn at a size below the full
/// one reads its edges from the picture of that size. `whole`: the whole frame is drawn small, not the scene alone.
constexpr bool ReadsSmall(int where, bool sgsr, bool whole) {
    return where == 1 || (where != 0 && sgsr && !whole);
}

} // namespace BbSmaaSize

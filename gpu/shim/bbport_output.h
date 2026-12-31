// SPDX-License-Identifier: GPL-2.0-or-later
// bbport: the size the game is really drawn at, from the size of the final picture (titles other than Bloodborne;
// docs/mt/upscale.md "Output resolution"). The game's targets are 1920x1080 whatever is chosen; below that they are
// drawn as smaller proxies (vk_scene_resolution.h). At 1080p and above nothing changes. (tests/test_real_output.cpp)
#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib>

#include "../../src/screen_shape.h"
#include "bbport_live.h"
#include "video_core/renderer_vulkan/scene_resolution.h"

namespace BbOutput {

/// The final picture's size now (width<<32 | height; 0: not known), kept by the window.
inline std::atomic<unsigned long long> window{0};

inline void Set(std::uint32_t width, std::uint32_t height) {
    window.store(static_cast<unsigned long long>(width) << 32 | height, std::memory_order_relaxed);
}

/// The screen's shape as a multiple of 16:9 (screen_shape.h), as the game was started with it (1: 16:9, or the
/// change is off: BB_SCREEN_SHAPE=0). Set once by the window, before anything is drawn.
inline std::atomic<float> started_shape{1.0f};

inline void Start(std::uint32_t width, std::uint32_t height, bool metaphor) {
    const char* off = std::getenv("BB_SCREEN_SHAPE");
    started_shape.store(metaphor && !(off && off[0] == '0') ? bb_shape_k(width, height) : 1.0f,
                        std::memory_order_relaxed);
}

/// The shape now: graphics.state screen_shape=0 shows 16:9 (with bars) while the game runs.
inline float Shape() {
    return BbLive::screen_shape.load(std::memory_order_relaxed) == 0
               ? 1.0f
               : started_shape.load(std::memory_order_relaxed);
}

/// The size of the game's picture for a final picture of width x height: 16:9 inside it, even, never above 1920x1080.
/// `shaped`: the picture holds the screen's shape (stretched when shown), so each side is its own, at most the game's.
inline Vulkan::SceneResolution::Size Drawn(std::uint32_t width, std::uint32_t height, bool shaped = false) {
    if (width == 0 || height == 0) return {};
    if (shaped) {
        const std::uint32_t w = std::min(width, 1920u) & ~1u, h = std::min(height, 1080u) & ~1u;
        if (w == 1920 && h == 1080) return {};
        return {std::max(2u, w), std::max(2u, h)};
    }
    const std::uint32_t h = std::min(height, width * 9 / 16);
    if (h >= 1080) return {};
    return {std::max(2u, (h * 16 / 9) & ~1u), std::max(2u, h & ~1u)};
}

inline Vulkan::SceneResolution::Size Drawn() {
    const unsigned long long w = window.load(std::memory_order_relaxed);
    return Drawn(std::uint32_t(w >> 32), std::uint32_t(w), Shape() != 1.0f);
}

/// Whether a pass is drawn at the reduced size. `whole`: no upscaler is at work and the output is below 1080p, so the
/// whole frame is, not only from the scene's start to its end (the display buffers too: the presenter shows their
/// reduced proxy, so that the picture is not stretched to 1080p and shrunk again).
inline bool Reduce(bool scaling, bool whole, bool scene_started, std::uint32_t samples) {
    return scaling && samples == 1 && (whole || scene_started);
}

/// PORT-PAD3 Native FG without an upscaler also below 1080p. Not until its picture before the tint has the drawn size
/// (vk_native_fg.cpp EnsureLayers): it would find no picture to generate from.
inline constexpr bool WatchBelow1080 = false;

/// What a title's upscaler does with the next frame.
struct Plan {
    bool active = false; ///< jitter, motion vectors, and a resolve at the scene's end
    bool taa = false;    ///< temporal anti-aliasing: the resolve's output is the size the scene is drawn at
    Vulkan::SceneResolution::Size size;  ///< the scene's
    bool after = false;  ///< what follows the scene has a proxy size of its own (`drawn`)
    bool whole = false;  ///< the whole frame is drawn at `size`, below 1080p
    /// PORT-PAD3 Nothing of the picture is changed, but the scene's end is found and its depth and motion are taken, for
    /// Native FG. Never together with `active`.
    bool watch = false;
};

/// `upscaler`: one is chosen; `taa`: the Anti-aliasing row says TAA (it counts only without an upscaler); `certain`:
/// the title's passes are recognised; `percent`: a render size by hand (0: the preset's); `frames`: Native FG is on.
inline Plan FramePlan(bool upscaler, bool taa, bool certain, int preset, int percent,
                      Vulkan::SceneResolution::Size drawn, bool frames = false) {
    Plan p;
    p.taa = !upscaler && taa && certain;
    const bool upscale = upscaler && certain;
    p.active = upscale || p.taa;
    p.size = Vulkan::SceneResolution::ForPreset(upscale ? preset : 0, drawn);
    if (upscale && percent > 0) {
        p.size = {(drawn.width * std::uint32_t(percent) / 100) & ~1u,
                  (drawn.height * std::uint32_t(percent) / 100) & ~1u};
    }
    p.after = upscale;
    p.whole = !upscale && drawn != Vulkan::SceneResolution::Size{};
    p.watch = frames && !upscaler && !p.taa && certain && (WatchBelow1080 || !p.whole);
    return p;
}

} // namespace BbOutput

// SPDX-License-Identifier: GPL-2.0-or-later
// Metaphor: ReFantazio (PS4), Atlus' GFD engine, as a TitleScene.
//
// Known without running the game, from the shaders in the program and the loose preset file
// (names and numbers only), all to be confirmed on the device with BB_SCENE_LOG=1:
//  - the scene is drawn into 1920x1080 targets: 3 or more color targets (color, ids, normal) with
//    one depth target;
//  - the camera is in the vertex shaders' view-projection block or the pixel shaders' system block
//    (scene_math.h);
//  - the scene ends at the tone mapping pass, one of two pixel shaders of the program (their
//    hashes, as the GPU library computes them, are below; BB_SCENE_END_PS adds one);
//  - after it come the game's SMAA, color correction and the HUD.
#pragma once

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <unordered_map>
#include <unordered_set>
#include "video_core/renderer_vulkan/upscale/title_scene.h"

namespace Vulkan::Scene {

class MetaphorScene final : public TitleScene {
public:
    static constexpr uint64_t ToneMapA = 0x3a77ceec, ToneMapB = 0x848f33bd;
    /// SMAA 1x of the program: edges, weights, neighbourhood blend (not jittered: it runs after
    /// the scene end).
    static constexpr std::array<uint64_t, 3> SmaaPixel = {0x45f5aeb7, 0x53e99bf6, 0xacd4a402};
    static constexpr uint32_t Width = 1920, Height = 1080;
    /// Frames in a row with everything found before the upscaler acts.
    static constexpr uint32_t ConfirmFrames = 8;
    /// Frames without it before it stops (a single odd frame keeps the history).
    static constexpr uint32_t LoseFrames = 2;

    MetaphorScene() {
        if (const char* env = std::getenv("BB_SCENE_END_PS")) {
            extra_end = std::strtoull(env, nullptr, 16);
        }
        const char* env = std::getenv("BB_SCENE_LOG");
        log = env && env[0] == '1';
    }

    const char* Name() const override { return "Metaphor"; }

    void OnDraw(const Draw& d) override {
        if (d.color_targets >= 3 && d.depth_id && d.width == Width && d.height == Height &&
            d.Geometry()) {
            ++depth_votes[d.depth_id];
            if (d.depth_id == scene_depth) {
                frame.depth_mapping = d.depth_mapping;
                frame.x_sign = d.viewport_x_sign;
                frame.y_sign = d.viewport_y_sign;
                saw_scene = true;
            }
        }
        if (d.depth_id && d.depth_id == scene_depth && d.color_id && !ended) {
            frame.color_id = d.color_id;
        }
        if (log && ended && smaa_draws == 0 && IsSmaa(d.ps_hash)) ++smaa_draws;
        // Candidates for the scene's end, to confirm the hashes: full-screen passes after the
        // scene that draw no depth.
        if (log && saw_scene && !ended && !d.Geometry() && !d.depth_id &&
            d.width == Width && d.height == Height && seen_fullscreen.insert(d.ps_hash).second) {
            std::printf("Scene log: full-screen pass after scene draws: ps %llx format %u\n",
                        (unsigned long long)d.ps_hash, d.color_format);
        }
    }

    void OnConstants(const float* data, size_t bytes, const Draw& d) override {
        if (camera_found || !scene_depth || d.depth_id != scene_depth || d.color_targets < 3) {
            return;
        }
        Camera camera;
        const size_t floats = bytes / sizeof(float);
        // To confirm or correct the layouts: each size seen once, numbers only.
        if (log && seen_blocks.insert(bytes).second) {
            std::printf("Scene log: constant block of %zu bytes:", bytes);
            for (size_t i = 0; i < std::min<size_t>(floats, 64); ++i) {
                std::printf("%s %.6g", i % 16 == 0 ? "\n " : "", double(data[i]));
            }
            std::printf("\n");
        }
        const bool system = bytes >= 272 && bytes <= 320 &&
                            CameraFromSystemBlock(data, floats, camera);
        if (system || (bytes >= 208 && bytes <= 256 && CameraFromViewProjBlock(data, floats, camera))) {
            frame.camera = camera;
            camera_found = true;
            camera_from_system = system;
        }
    }

    bool IsSceneEnd(const Draw& d) override {
        if (ended || !saw_scene || d.Geometry()) return false;
        if (d.ps_hash != ToneMapA && d.ps_hash != ToneMapB &&
            (extra_end == 0 || d.ps_hash != extra_end)) {
            return false;
        }
        ended = true;
        return true;
    }

    bool Jitters(const Draw& d) const override {
        return !ended && d.depth_id && d.depth_id == scene_depth && d.Geometry();
    }

    bool IsBlendedScene(const Draw& d) const override {
        return !ended && saw_scene && d.depth_id == scene_depth && d.blend && !d.depth_write &&
               d.Geometry();
    }

    const FrameInfo& Frame() const override { return frame; }

    bool Certain() const override { return certain; }

    void EndFrame() override {
        const bool complete = saw_scene && camera_found && ended;
        if (complete) {
            missed = 0;
            if (found < ConfirmFrames) ++found;
        } else if (++missed >= LoseFrames) {
            found = 0;
        }
        const bool now = found >= ConfirmFrames;
        if (now != certain) {
            certain = now;
            std::printf("Scene: %s %s (depth %s, camera %s, end %s)\n", Name(),
                        certain ? "recognised, upscaler may run" : "lost, frame left as drawn",
                        saw_scene ? "yes" : "no", camera_found ? "yes" : "no",
                        ended ? "yes" : "no");
        }
        if (log && ++frames % 120 == 0) {
            const DepthRange range = RangeOf(frame.camera.proj, frame.depth_mapping);
            std::printf("Scene log: depth id %llu (%u votes), camera %s from %s block, near %g "
                        "far %g%s reversed %d, y sign %g, color id %llu, end %d, smaa after end %u, "
                        "fov %g\n",
                        (unsigned long long)scene_depth, last_votes, camera_found ? "yes" : "NO",
                        camera_from_system ? "system" : "view-projection", range.near_plane,
                        range.far_plane, range.infinite ? " (infinite)" : "", int(range.reversed),
                        frame.y_sign, (unsigned long long)frame.color_id, int(ended), smaa_draws,
                        frame.camera.valid
                            ? 2.0f * std::atan(1.0f / std::abs(frame.camera.proj[5])) * 57.29578f
                            : 0.0f);
        }
        // The next frame's scene depth: the target most geometry draws of this one used.
        uint64_t best = 0;
        uint32_t votes = 0;
        for (const auto& [id, count] : depth_votes) {
            if (count > votes) {
                best = id;
                votes = count;
            }
        }
        if (best != scene_depth) {
            found = 0; // a new target: confirm it again
        }
        scene_depth = best;
        frame.depth_id = best;
        last_votes = votes;
        depth_votes.clear();
        saw_scene = camera_found = ended = false;
        smaa_draws = 0;
    }

private:
    static bool IsSmaa(uint64_t hash) {
        return hash == SmaaPixel[0] || hash == SmaaPixel[1] || hash == SmaaPixel[2];
    }

    FrameInfo frame;
    std::unordered_map<uint64_t, uint32_t> depth_votes;
    std::unordered_set<uint64_t> seen_fullscreen;
    std::unordered_set<size_t> seen_blocks;
    uint64_t scene_depth = 0, extra_end = 0, frames = 0;
    uint32_t found = 0, missed = 0, last_votes = 0, smaa_draws = 0;
    bool saw_scene = false, camera_found = false, camera_from_system = false, ended = false;
    bool certain = false, log = false;
};

} // namespace Vulkan::Scene

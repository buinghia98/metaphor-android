// SPDX-License-Identifier: GPL-2.0-or-later
// gpu/shim/bbport_output.h: the game is drawn at the output's size below 1080p, and the upscaler's render size is a
// share of that size.
#undef NDEBUG
#include <cassert>
#include <cstdio>

#include <cstring>

#include "bbport_output.h"
#include "bbport_smaa_size.h"
#include "video_core/renderer_vulkan/bb_effects.h"

using Size = Vulkan::SceneResolution::Size;
using Vulkan::SceneResolution::ForPreset;

int main() {
    // 1080p and above, and before anything is known: as ever.
    assert((BbOutput::Drawn() == Size{1920, 1080}));
    for (auto [w, h] : {std::pair{1920u, 1080u}, {2560u, 1440u}, {3840u, 2160u}, {1920u, 1200u}}) {
        assert((BbOutput::Drawn(w, h) == Size{}));
    }
    assert((BbOutput::Drawn(1280, 720) == Size{1280, 720}));
    assert((BbOutput::Drawn(640, 360) == Size{640, 360}));
    assert((BbOutput::Drawn(1600, 900) == Size{1600, 900}));
    assert((BbOutput::Drawn(1280, 800) == Size{1280, 720}));  // 16:9 inside a taller picture
    assert((BbOutput::Drawn(1000, 1080) == Size{998, 562})); // and inside a narrower one, even numbers
    BbOutput::Set(1280, 720);
    assert((BbOutput::Drawn() == Size{1280, 720}));
    // The upscaler's presets are shares of that: 720p + Performance draws 640x360.
    assert((ForPreset(3, BbOutput::Drawn()) == Size{640, 360}));
    assert((ForPreset(0, BbOutput::Drawn()) == Size{1280, 720}));
    BbOutput::Set(1920, 1080);
    assert((ForPreset(3, BbOutput::Drawn()) == Size{960, 540}));

    // Which passes: without an upscaler the whole frame; with one, the scene only.
    using BbOutput::Reduce;
    assert(Reduce(true, true, false, 1) && Reduce(true, true, true, 1));
    assert(Reduce(true, false, true, 1) && !Reduce(true, false, false, 1));
    assert(!Reduce(false, true, true, 1) && !Reduce(true, true, true, 4));
    // SMAA's constants follow the drawn size; other numbers stay.
    {
        float c[6] = {1.0f / 1920.0f, 1.0f / 1080.0f, 1920.0f, 1080.0f, 0.1f, 16.0f};
        std::uint32_t w[6];
        std::memcpy(w, c, sizeof(c));
        assert(BbSmaaSize::Patch(w, 6, {1280, 720}) == 4);
        std::memcpy(c, w, sizeof(c));
        assert(c[0] == 1.0f / 1280.0f && c[1] == 1.0f / 720.0f && c[2] == 1280.0f && c[3] == 720.0f);
        assert(c[4] == 0.1f && c[5] == 16.0f);
        float near[3] = {0.000520833f, 0.000925926f, 0.00052f}; // rounded as a capture prints them; and not it
        std::memcpy(w, near, sizeof(near));
        assert(BbSmaaSize::Patch(w, 3, {1280, 720}) == 2);
        using BbSmaaSize::ReadsSmall; // where the edges are read from: smaa_small
        assert(!ReadsSmall(0, true, false) && ReadsSmall(1, false, false) && ReadsSmall(1, false, true));
        assert(ReadsSmall(2, true, false) && !ReadsSmall(2, false, false) && !ReadsSmall(2, true, true));
        assert(BbSmaaSize::Program(0x53e99bf6) && BbSmaaSize::Program(0x61ee62c6) && !BbSmaaSize::Program(0x3a77ceec));
    }
    // Anti-aliasing with the upscaler off is the player's row alone; with one on, the Effects setting's.
    {
        namespace Fx = Vulkan::Effects;
        for (int level : {Fx::Full, Fx::Reduced, Fx::Low}) {
            assert(!Fx::LeaveOutSmaa(level, false, true, true) && Fx::LeaveOutSmaa(level, false, true, false));
        }
        assert(Fx::LeaveOutSmaa(Fx::Low, false, false, true) && !Fx::LeaveOutSmaa(Fx::Full, true, false, false));
    }
    // TAA: only without an upscaler; the scene drawn at the output's size and resolved there.
    {
        namespace Fx = Vulkan::Effects;
        using BbOutput::FramePlan;
        for (const Size drawn : {Size{}, Size{1280, 720}}) {
            const bool small = drawn != Size{};
            // Off and SMAA: what it was before TAA (no work, the output's size, the whole frame if below 1080p).
            const auto off = FramePlan(false, false, true, 3, 0, drawn);
            assert(!off.active && !off.taa && off.size == drawn && !off.after && off.whole == small);
            const auto taa = FramePlan(false, true, true, 3, 0, drawn);
            assert(taa.active && taa.taa && taa.size == drawn && !taa.after && taa.whole == small);
            const auto unsure = FramePlan(false, true, false, 3, 0, drawn);
            assert(!unsure.active && !unsure.taa);
            // With an upscaler the row has no effect.
            const auto up = FramePlan(true, true, true, 3, 0, drawn);
            const auto same = FramePlan(true, false, true, 3, 0, drawn);
            assert(up.active && !up.taa && up.after && !up.whole && up.size == ForPreset(3, drawn) && up.size == same.size);
        }
        assert((FramePlan(true, false, true, 0, 50, {1280, 720}).size == Size{640, 360}));
        // Native FG without an upscaler: the scene is watched, and all else is as without it.
        for (const Size drawn : {Size{}, Size{1600, 900}, Size{1280, 720}}) {
            for (int bits = 0; bits < 8; ++bits) {
                const bool upscaler = bits & 1, taa = bits & 2, certain = bits & 4;
                const auto with = FramePlan(upscaler, taa, certain, 2, 0, drawn, true), without = FramePlan(upscaler, taa, certain, 2, 0, drawn);
                assert(!without.watch && !(with.watch && with.active));
                assert(with.watch == (!upscaler && !taa && certain && (BbOutput::WatchBelow1080 || drawn == Size{})));
                assert(with.active == without.active && with.taa == without.taa && with.size == without.size &&
                       with.after == without.after && with.whole == without.whole);
            }
        }
        // The row's two keys: `aa` wins when it names one, else smaa=0/1 of an older file.
        assert(Fx::ParseAa("off") == Fx::AaOff && Fx::ParseAa("smaa") == Fx::AaSmaa && Fx::ParseAa("taa") == Fx::AaTaa);
        assert(Fx::ParseAa("") == -1 && Fx::ParseAa("fxaa") == -1);
        assert(Fx::AaMode() == Fx::AaSmaa && Fx::SmaaWanted());
        Fx::aa = 0;
        assert(Fx::AaMode() == Fx::AaOff && !Fx::SmaaWanted());
        Fx::chosen = Fx::AaTaa;
        assert(Fx::AaMode() == Fx::AaTaa && !Fx::SmaaWanted());
        Fx::aa = 1;
        assert(Fx::AaMode() == Fx::AaTaa);
        // Where TAA cannot work, the game's SMAA stays.
        assert(Fx::SmaaNow() && !Fx::LeaveOutSmaa(Fx::Full, false, true, Fx::SmaaNow()));
        Fx::taa_running = true;
        assert(!Fx::SmaaNow() && Fx::LeaveOutSmaa(Fx::Full, false, true, Fx::SmaaNow()));
        Fx::taa_running = false;
        Fx::chosen = Fx::AaOff;
        assert(!Fx::SmaaNow());
        Fx::chosen = -1;
        assert(Fx::AaMode() == Fx::AaSmaa);
        Fx::aa = -1;
    }
    std::puts("PASS: real output");
}

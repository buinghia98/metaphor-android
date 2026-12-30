// SPDX-License-Identifier: GPL-2.0-or-later
// A depth pre-pass and the color passes that test against it are drawn at one size (title_scene.h
// SceneSpan::Prepass). The passes of one frame, in the order a capture of the game showed them, go
// through the game's recognition (metaphor_scene.h) and the span; then the arithmetic of what the
// sizes mean for the color passes' depth test.
#undef NDEBUG
#include <cassert>
#include <cmath>
#include <cstdio>

#include "video_core/renderer_vulkan/upscale/metaphor_scene.h"

using namespace Vulkan::Scene;

namespace {
constexpr uint64_t SceneDepth = 7, ShadowDepth = 9, OtherDepth = 11;

Draw Pass(uint32_t targets, uint64_t depth, uint32_t elements, bool write, uint32_t width = 1920,
          uint32_t height = 1080, uint64_t ps = 0) {
    Draw d;
    d.color_targets = targets;
    d.depth_id = depth;
    d.elements = elements;
    d.depth_write = write;
    d.width = width;
    d.height = height;
    d.ps_hash = ps;
    return d;
}

struct Seen {
    bool reduced, jittered;
};

/// One frame as TitleUpscaler::OnDraw and RasterScaling see it (an upscaler on, a preset below
/// native).
struct Frame {
    MetaphorScene scene;
    SceneSpan span;
    bool done = false;
    bool prepass_on = true;

    Seen Do(const Draw& d) {
        span.Draw(d.color_targets, d.depth_id != 0, d.width, d.height, 1920, 1080);
        scene.OnDraw(d);
        if (prepass_on) span.Prepass(d, scene.Frame().depth_id, 1920, 1080, done);
        if (!done && d.ps_hash && scene.IsSceneEnd(d)) {
            done = true;
            span.SceneEnd();
        }
        return {!done && !span.ended, !done && scene.Jitters(d)};
    }
    void Start() {
        scene.EndFrame();
        done = false;
    }
};

struct Result {
    Seen shadow, fill, prepass, mask, gbuffer, color, menu;
};

Result Play(Frame& f) {
    Result r;
    f.Start();
    r.shadow = f.Do(Pass(0, ShadowDepth, 485994, true, 2048, 2048));
    r.fill = f.Do(Pass(0, SceneDepth, 3, true));      // a clear
    r.prepass = f.Do(Pass(0, SceneDepth, 485994, true));
    r.mask = f.Do(Pass(1, SceneDepth, 4, false));
    r.gbuffer = f.Do(Pass(3, SceneDepth, 87222, true));
    r.color = f.Do(Pass(3, SceneDepth, 43092, false));
    f.Do(Pass(1, 0, 4, false, 1920, 1080, MetaphorScene::ToneMapA)); // the scene's end
    r.menu = f.Do(Pass(0, SceneDepth, 3000, true)); // depth geometry after it: stays closed
    return r;
}

/// The share of a surface's points that pass "not behind" in a color pass drawn at render_w x
/// render_h. Its depth is x * slope + y * slope in native pixels; `native` depth is taken down to
/// the render size by the nearest texel (SceneTargets::Copy).
double Passing(unsigned render_w, unsigned render_h, bool native, double slope) {
    const double sx = 1920.0 / render_w, sy = 1080.0 / render_h;
    unsigned long passed = 0;
    for (unsigned y = 0; y < render_h; ++y) {
        for (unsigned x = 0; x < render_w; ++x) {
            const double own = slope * ((x + 0.5) * sx + (y + 0.5) * sy);
            const double stored =
                native ? slope * (std::floor((x + 0.5) * sx) + 0.5 + std::floor((y + 0.5) * sy) + 0.5)
                       : own;
            passed += own <= stored;
        }
    }
    return double(passed) / (double(render_w) * render_h);
}
} // namespace

int main() {
    for (const bool fix : {false, true}) {
        Frame f;
        f.prepass_on = fix;
        const Result first = Play(f); // no scene depth known yet
        assert(!first.prepass.jittered);
        Play(f); // the first frame whose end is recognised
        const Result r = Play(f);
        assert(!r.shadow.jittered && r.gbuffer.reduced && r.color.reduced && !r.menu.reduced);
        // The present code: jittered like the color passes, but at the native size.
        assert(r.prepass.jittered && r.color.jittered);
        assert(r.prepass.reduced == fix && r.mask.reduced == fix && r.fill.reduced == false);
        const Result again = Play(f);
        assert(again.prepass.reduced == fix);
    }
    // What is not a pre-pass of this scene.
    const Draw prepass = Pass(0, SceneDepth, 485994, true);
    assert(SceneSpan::PrepassDraw(prepass, SceneDepth, 1920, 1080));
    assert(!SceneSpan::PrepassDraw(prepass, 0, 1920, 1080));          // no scene depth known
    assert(!SceneSpan::PrepassDraw(prepass, OtherDepth, 1920, 1080)); // the scene's depth changed
    assert(!SceneSpan::PrepassDraw(Pass(0, SceneDepth, 3, true), SceneDepth, 1920, 1080));
    assert(!SceneSpan::PrepassDraw(Pass(0, SceneDepth, 600, false), SceneDepth, 1920, 1080));
    assert(!SceneSpan::PrepassDraw(Pass(1, SceneDepth, 600, true), SceneDepth, 1920, 1080));
    assert(!SceneSpan::PrepassDraw(Pass(0, SceneDepth, 600, true, 2048, 2048), SceneDepth, 1920, 1080));

    for (const auto [w, h] : {std::pair{1280u, 720u}, std::pair{960u, 540u}}) {
        const double toward = Passing(w, h, true, 1.0), away = Passing(w, h, true, -1.0);
        std::printf("pre-pass at the native size, color at %ux%u: %.0f %% and %.0f %% pass\n", w, h,
                    100 * toward, 100 * away);
        if (w == 1280) {
            assert(toward > 0.5 && toward < 0.9 && away > 0.5 && away < 0.9); // dots
        } else {
            assert((toward == 0.0 && away == 1.0) || (toward == 1.0 && away == 0.0)); // whole faces
        }
        assert(Passing(w, h, false, 1.0) == 1.0 && Passing(w, h, false, -1.0) == 1.0);
    }
    std::puts("PASS: scene pre-pass");
    return 0;
}

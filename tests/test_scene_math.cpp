// SPDX-License-Identifier: GPL-2.0-or-later
// Camera detection, reprojection, depth range and the Metaphor detector (upscale/*.h), no GPU:
//   c++ -std=c++20 -Igpu/shadps4 tests/test_scene_math.cpp -o out/scene-math-test && out/scene-math-test
#undef NDEBUG
#include "video_core/renderer_vulkan/upscale/title_scene.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>
#include "video_core/renderer_vulkan/upscale/metaphor_scene.h"

using namespace Vulkan::Scene;

static Mat4 View(float yaw, float x, float y, float z) {
    const float c = std::cos(yaw), s = std::sin(yaw);
    Mat4 world{c, 0, s, x, 0, 1, 0, y, -s, 0, c, z, 0, 0, 0, 1}, view;
    assert(Inverse(world, view));
    return view;
}
// Right handed (view looks along -z, w = -z); reversed: near -> 1.
static Mat4 Proj(float n, float f, bool reversed, float sx = 1.0f, float sy = 1.7f) {
    const float a = reversed ? n / (f - n) : f / (n - f);
    const float b = reversed ? f * n / (f - n) : f * n / (n - f);
    return {sx, 0, 0, 0, 0, sy, 0, 0, 0, 0, a, b, 0, 0, -1, 0};
}
static void Put(std::vector<float>& d, size_t at, Mat4 m, bool transposed) {
    if (transposed) m = Transpose(m);
    std::memcpy(d.data() + at, m.data(), sizeof(m));
}

int main() {
    { // Scene::SceneSpan: native size from the scene's end to the next scene, however often a
      // frame boundary is guessed in between.
        Vulkan::Scene::SceneSpan span;
        span.SceneEnd();
        span.Draw(1, true, 1920, 1080, 1920, 1080);  // the interface, with the scene depth
        span.Draw(3, true, 960, 540, 1920, 1080);    // a small picture of its own
        span.Draw(3, false, 1920, 1080, 1920, 1080); // no depth
        assert(span.ended);
        span.Draw(4, true, 1920, 1080, 1920, 1080);  // the next G-buffer
        assert(!span.ended);
    }

    const Mat4 view = View(0.3f, 10, 2, -5), proj = Proj(0.5f, 500.0f, false);
    Mat4 inv_view, inv_proj;
    assert(Inverse(view, inv_view) && Inverse(proj, inv_proj));
    for (const bool transposed : {false, true}) {
        // Pixel system block.
        std::vector<float> sys(72, 0.0f);
        sys[0] = 1920, sys[1] = 1080, sys[2] = 1.0f / 1920, sys[3] = 1.0f / 1080;
        Put(sys, 4, view, transposed), Put(sys, 20, inv_view, transposed);
        Put(sys, 36, proj, transposed), Put(sys, 52, inv_proj, transposed);
        Camera c;
        assert(CameraFromSystemBlock(sys.data(), sys.size(), c));
        assert(Near(c.view, view, 1e-6f) && Near(c.proj, proj, 1e-6f));
        sys[2] *= 1.5f;
        assert(!CameraFromSystemBlock(sys.data(), sys.size(), c));
        // Vertex view-projection block.
        std::vector<float> vp(52, 0.0f);
        Put(vp, 0, Mul(proj, view), transposed), Put(vp, 16, view, transposed);
        Put(vp, 32, inv_view, transposed);
        vp[48] = inv_view[3], vp[49] = inv_view[7], vp[50] = inv_view[11];
        assert(CameraFromViewProjBlock(vp.data(), vp.size(), c));
        assert(Near(c.view, view, 1e-5f) && Near(c.proj, proj, 2e-3f));
        vp[48] += 100.0f; // not this camera's eye
        assert(!CameraFromViewProjBlock(vp.data(), vp.size(), c));
    }
    // A sun's orthographic shadow camera is not one.
    {
        std::vector<float> vp(52, 0.0f);
        const Mat4 ortho{0.01f, 0, 0, 0, 0, 0.01f, 0, 0, 0, 0, -0.001f, 0, 0, 0, 0, 1};
        Put(vp, 0, Mul(ortho, view), false), Put(vp, 16, view, false), Put(vp, 32, inv_view, false);
        vp[48] = inv_view[3], vp[49] = inv_view[7], vp[50] = inv_view[11];
        Camera c;
        assert(!CameraFromViewProjBlock(vp.data(), vp.size(), c));
    }
    // Depth range, both directions.
    for (const bool reversed : {false, true}) {
        const DepthRange r = RangeOf(Proj(0.5f, 500.0f, reversed), {1.0f, 0.0f, 0.0f});
        assert(r.reversed == reversed);
        assert(std::abs(r.near_plane - 0.5f) < 1e-3f && std::abs(r.far_plane - 500.0f) < 1.0f);
    }
    // Reprojection: a world point's previous clip position from its current one.
    {
        const Camera now{view, proj, true}, before{View(0.25f, 9, 2, -5), proj, true};
        Mat4 r;
        assert(Reprojection(now, before, r));
        const std::array<float, 4> world{12, 1, -40, 1};
        auto clip = Transform(Mul(proj, view), world);
        const float w = clip[3];
        for (float& v : clip) v /= w;
        const auto got = Transform(r, clip);
        const auto want = Transform(Mul(proj, before.view), world);
        for (int i = 0; i < 4; ++i) assert(std::abs(got[i] * w - want[i]) < 1e-2f);
        assert(!CameraCut(now, before, 200.0f, 45.0f));
        assert(CameraCut(now, Camera{View(2.0f, 10, 2, -5), proj, true}, 200.0f, 45.0f));
    }
    assert(JitterPhases(1920, 1920) == 8 && JitterPhases(960, 1920) == 32);

    // The detector: nothing happens until scene, camera and scene end are seen for some frames.
    MetaphorScene scene;
    std::vector<float> sys(72, 0.0f);
    sys[0] = 1920, sys[1] = 1080, sys[2] = 1.0f / 1920, sys[3] = 1.0f / 1080;
    Put(sys, 4, view, false), Put(sys, 20, inv_view, false), Put(sys, 36, proj, false),
        Put(sys, 52, inv_proj, false);
    Draw geometry;
    geometry.color_targets = 3, geometry.depth_id = 7, geometry.color_id = 3;
    geometry.width = 1920, geometry.height = 1080, geometry.elements = 300;
    Draw shadow = geometry;
    shadow.depth_id = 9, shadow.color_targets = 0, shadow.color_id = 0, shadow.width = 2048;
    Draw tone;
    tone.ps_hash = MetaphorScene::ToneMapA, tone.color_targets = 1, tone.color_id = 11;
    tone.width = 1920, tone.height = 1080, tone.elements = 3;
    auto frame = [&](bool with_end, bool with_camera) {
        for (int i = 0; i < 4; ++i) scene.OnDraw(shadow);
        for (int i = 0; i < 3; ++i) {
            scene.OnDraw(geometry);
            if (with_camera) scene.OnConstants(sys.data(), 72 * 4, geometry);
        }
        const bool jitters = scene.Jitters(geometry);
        scene.OnDraw(tone);
        const bool end = with_end && scene.IsSceneEnd(tone);
        if (end) assert(!scene.Jitters(geometry));
        scene.EndFrame();
        return jitters && (end || !with_end);
    };
    for (int i = 0; i < 40; ++i) frame(false, true);
    assert(!scene.Certain()); // no scene end: never
    for (uint32_t i = 0; i < MetaphorScene::ConfirmFrames + 1; ++i) frame(true, true);
    assert(scene.Certain() && scene.Frame().depth_id == 7);
    assert(frame(true, true));
    frame(true, false); // one odd frame keeps it
    assert(scene.Certain());
    frame(false, false), frame(false, false);
    assert(!scene.Certain());
    std::puts("scene math and detector: ok");
}

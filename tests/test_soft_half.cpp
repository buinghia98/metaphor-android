// SPDX-License-Identifier: GPL-2.0-or-later
// BB_SOFT_HALF without a device (vk_soft_half_math.h): the blend states taken, the screen area of triangles,
// which runs pay.
// c++ -std=c++20 -O1 -Igpu/shim -Igpu/shadps4 -I$(brew --prefix)/include tests/test_soft_half.cpp -o /tmp/t && /tmp/t
#undef NDEBUG
#include <cassert>
#include <cstdio>

#include "video_core/renderer_vulkan/vk_soft_half_math.h"

using namespace SoftHalfMath;
using Blend = AmdGpu::BlendControl;
using F = Blend::BlendFactor;

static Blend State(F source, F keep, F alpha_source, F alpha_keep, bool separate = true) {
    Blend b{};
    b.enable = 1;
    b.color_src_factor = source;
    b.color_dst_factor = keep;
    b.separate_alpha_blend = separate;
    b.alpha_src_factor = alpha_source;
    b.alpha_dst_factor = alpha_keep;
    return b;
}

int main() {
    // What the game's smoke uses, its additive kind, premultiplied over.
    assert(BlendAllowed(State(F::SrcAlpha, F::OneMinusSrcAlpha, F::Zero, F::OneMinusSrcAlpha)));
    assert(BlendAllowed(State(F::SrcAlpha, F::One, F::Zero, F::One)));
    assert(BlendAllowed(State(F::One, F::OneMinusSrcAlpha, F::Zero, F::OneMinusSrcAlpha)));
    // Alpha not following the colour, alpha blended with the colour's factors, other modes.
    assert(!BlendAllowed(State(F::SrcAlpha, F::One, F::Zero, F::OneMinusSrcAlpha)));
    assert(!BlendAllowed(State(F::SrcAlpha, F::OneMinusSrcAlpha, F::Zero, F::OneMinusSrcAlpha, false)));
    assert(!BlendAllowed(State(F::SrcAlpha, F::OneMinusSrcAlpha, F::One, F::OneMinusSrcAlpha)));
    assert(!BlendAllowed(State(F::OneMinusDstColor, F::One, F::Zero, F::One)));
    auto min = State(F::SrcAlpha, F::One, F::Zero, F::One);
    min.color_func = Blend::BlendFunc::Min;
    assert(!BlendAllowed(min));
    auto off = State(F::SrcAlpha, F::One, F::Zero, F::One);
    off.enable = 0;
    assert(!BlendAllowed(off));

    Box box;
    // A triangle over the whole view: the view's area, 4.
    assert(std::fabs(ViewArea({-1, -1, 0, 1}, {3, -1, 0, 1}, {-1, 3, 0, 1}, box) - 4.0f) < 1e-4f);
    assert(box.x0 == -1 && box.y0 == -1 && box.x1 == 1 && box.y1 == 1);
    // A quarter of it, with a w of 2.
    Box small;
    assert(std::fabs(ViewArea({0, 0, 0, 2}, {2, 0, 0, 2}, {0, 2, 0, 2}, small) - 0.5f) < 1e-5f);
    // Outside, behind the camera, and across it.
    Box none;
    assert(ViewArea({5, 0, 0, 1}, {6, 0, 0, 1}, {5, 1, 0, 1}, none) == 0 && none.Empty());
    assert(ViewArea({0, 0, 0, -1}, {1, 0, 0, -1}, {0, 1, 0, -1}, none) == 0);
    const float crossing = ViewArea({-0.5f, -0.5f, 0, 1}, {0.5f, -0.5f, 0, 1}, {0, 0.9f, 0, -1}, none);
    assert(crossing > 0 && crossing <= 4.0f && std::isfinite(crossing));

    // The first frame takes nothing; then the runs whose counterpart covered enough.
    RunGate gate;
    const auto frame = [&](float first, float second, bool take_first, bool take_second) {
        assert(gate.Begin(4) == take_first);
        gate.Add(first);
        gate.End();
        gate.Add(100); // no run open: not counted
        assert(gate.Begin(4) == take_second);
        gate.Add(second);
        gate.End();
    };
    frame(10, 1, false, false);
    assert(gate.NewFrame(4) == 1);
    frame(2, 1, true, false);
    assert(gate.NewFrame(4) == 2);
    frame(10, 10, false, false);
    gate.NewFrame(4);
    frame(10, 10, true, true);
    std::puts("soft half: ok");
}

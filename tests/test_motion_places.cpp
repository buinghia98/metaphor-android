// SPDX-License-Identifier: GPL-2.0-or-later
// PORT-PAD3: equal meshes told apart by their place (no game, Vulkan device or window).
#undef NDEBUG
#include <bit>
#include <cassert>
#include <cstdio>
#include <limits>
#include "video_core/renderer_vulkan/motion_places.h"

using namespace Vulkan::Motion;

static Places::World At(float x, float z = 0, float turn = 1) {
    Places::World w{};
    w[0] = std::bit_cast<uint32_t>(turn);
    w[3] = std::bit_cast<uint32_t>(x);
    w[11] = std::bit_cast<uint32_t>(z);
    return w;
}

int main() {
    const Places::Key pole{.shader = 1, .indices = 2, .index_count = 300, .instances = 1};
    Places places;
    const auto a = places.Find(pole, At(0)), b = places.Find(pole, At(500)), c = places.Find(pole, At(1000));
    assert(!a.known && !b.known && a.object && a.object != b.object && b.object != c.object);

    // The first one leaves the view: the others stay who they are and at rest. By their turn both would "move" 500.
    places.NextFrame();
    auto b1 = places.Find(pole, At(500)), c1 = places.Find(pole, At(1000));
    assert(b1.rest && c1.rest && b1.object == b.object && c1.object == c.object);

    // It comes back, first in turn: new, not its neighbour; and drawn in another order nothing changes.
    places.NextFrame();
    const auto a2 = places.Find(pole, At(0)), c2 = places.Find(pole, At(1000)), b2 = places.Find(pole, At(500));
    assert(!a2.known && !a2.rest && a2.object != b.object && b2.object == b.object && c2.object == c.object);
    assert(b2.rest && c2.rest && places.stats.refused == 1);

    // Two walkers of one mesh, 60 apart, 8 a frame; one more comes in between turns and before them.
    const Places::Key walker{.shader = 9, .indices = 7, .index_count = 900, .instances = 1};
    places.NextFrame();
    const auto w1 = places.Find(walker, At(0, 100)), w2 = places.Find(walker, At(60, 100));
    for (int i = 1; i < 20; ++i) {
        places.NextFrame();
        if (i > 9) places.Find(walker, At(-300.0f, 100));
        const auto n2 = places.Find(walker, At(60 + 8.0f * i, 100)), n1 = places.Find(walker, At(8.0f * i, 100));
        assert(n1.object == w1.object && n2.object == w2.object && !n1.rest && n1.known && n2.known);
    }
    // One stops, one turns on the spot.
    places.NextFrame();
    assert(places.Find(walker, At(8.0f * 19, 100)).rest);
    const auto turned = places.Find(walker, At(60 + 8.0f * 19, 100, 0.5f));
    assert(turned.known && !turned.rest && turned.object == w2.object);

    // Something fast (100 a frame) once it is known to be; a long frame doubles its step.
    const Places::Key cart{.shader = 3, .indices = 4, .index_count = 60, .instances = 1};
    float x = 0, step = 30;
    uint64_t object = places.Find(cart, At(x)).object;
    for (; step < 100; step *= 1.4f) {
        places.NextFrame();
        const auto n = places.Find(cart, At(x += step));
        assert(n.known && n.object == object);
    }
    places.NextFrame();
    assert(places.Find(cart, At(x + 2 * step)).object == object);

    // Another mesh is another thing; a frame left out forgets; a broken matrix is new.
    places.NextFrame();
    assert(!places.Find({.shader = 3, .indices = 5, .index_count = 60, .instances = 1}, At(x)).known);
    places.NextFrame();
    places.NextFrame();
    assert(!places.Find(cart, At(x)).known);
    places.NextFrame();
    const auto broken = places.Find(cart, At(std::numeric_limits<float>::quiet_NaN()));
    assert(!broken.known && !broken.rest);
    std::puts("Motion places: PASS (rest, leaving, coming, order, walkers, speed)");
}

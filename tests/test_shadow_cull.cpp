// SPDX-License-Identifier: GPL-2.0-or-later
// BB_SHADOW_CULL's tests (vk_shadow_cull.h): c++ -std=c++20 -O2 -Igpu/shadps4 tests/test_shadow_cull.cpp
#include <cstdio>
#include <cstdlib>

#include "video_core/renderer_vulkan/vk_shadow_cull.h"

static int failures = 0;
#define CHECK(x) \
    do { if (!(x)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #x); ++failures; } } while (0)

int main() {
    using namespace BbShadow;
    // A light looking along z: a map 200 units wide, depths 0 to 1000.
    const BbGeom::Matrix light{{{0.01f, 0, 0, 0}, {0, 0.01f, 0, 0}, {0, 0, 0.001f, 0}, {0, 0, 0, 1}}};
    const auto box = [](float x, float y, float z) {
        return BbGeom::Box{{x - 1, y - 1, z - 1}, {x + 1, y + 1, z + 1}};
    };
    CHECK(!Beside(light, box(0, 0, 500), false));
    CHECK(Beside(light, box(103, 0, 500), false) && Beside(light, box(-103, 0, 500), false));
    CHECK(Beside(light, box(0, 103, 500), false) && Beside(light, box(0, -103, 500), false));
    CHECK(!Beside(light, box(101, 0, 500), false)); // touches the edge
    CHECK(!Beside(light, box(0, 0, -50), false) && !Beside(light, box(0, 0, 2000), false)); // depth never
    CHECK(!Beside(light, BbGeom::Box{{-500, -500, 0}, {500, 500, 1}}, false)); // larger than the map
    CHECK(!Beside(light, box(NAN, 0, 0), false));

    // Random boxes: whatever is left out has no point inside the sides.
    for (int i = 0; i < 20000; ++i) {
        const auto r = [] { return (std::rand() % 4001 - 2000) * 0.1f; };
        const BbGeom::Box b = box(r(), r(), r());
        if (!Beside(light, b, false)) continue;
        const bool x_out = b.low[0] > 100 || b.high[0] < -100, y_out = b.low[1] > 100 || b.high[1] < -100;
        CHECK(x_out || y_out);
    }

    // clip c = m[4c] + m[4c+1..3] . world
    BbGeom::Constants m{};
    m[1] = 0.001f, m[6] = 0.001f, m[0] = 0.25f;
    CHECK(std::fabs(Side(m) - 2000) < 1);
    auto moved = m;
    moved[0] += 1.0f / 1024; // one texel of a 2048 map
    Step step = Between(m, moved, 2048);
    CHECK(std::fabs(step.texels - 1) < 1e-3f && !step.turned);
    moved[2] = 0.00002f;
    CHECK(Between(m, moved, 2048).turned);
    CHECK(Between(m, m, 2048).texels == 0 && !Between(m, m, 2048).turned);

    std::printf(failures ? "shadow cull: %d FAILURES\n" : "shadow cull: PASS\n", failures);
    return failures != 0;
}

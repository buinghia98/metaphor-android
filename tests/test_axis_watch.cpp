// SPDX-License-Identifier: GPL-3.0-or-later
// vk_picture_check's watch over the meshes' transforms: a height many times the usual is reported once, with the number
// to look for; turning, moving, new meshes and small changes are not.
#include "video_core/renderer_vulkan/bb_axis_watch.h"
#include <cstdio>

using namespace BbAxisWatch;
static int failed = 0;
#define CHECK(x) ((x) ? 0 : (++failed, std::printf("line %d: %s\n", __LINE__, #x)))

static Matrix World(float x, float y, float z, float turn, float place) {
    const float c = std::cos(turn), s = std::sin(turn);
    const float m[16] = {x * c, 0, z * s, place, 0, y, 0, place, -x * s, 0, z * c, place, 0, 0, 0, 1};
    Matrix bits;
    for (int i = 0; i < 16; ++i) bits[i] = std::bit_cast<std::uint32_t>(m[i]);
    return bits;
}

int main() {
    const auto axes = Axes(World(2, 3, 4, 0.7f, 1000));
    CHECK(std::fabs(axes[0] - 2) < 1e-5f && std::fabs(axes[1] - 3) < 1e-5f && std::fabs(axes[2] - 4) < 1e-5f);
    Watch watch;
    std::uint32_t frame = 0;
    for (; frame < 100; ++frame) {
        CHECK(!watch.See(1, frame, World(1, 1, 1, frame * 0.1f, frame * 50.0f)));
        CHECK(!watch.See(1, frame, World(1, 2, 1, 0, 0))); // a second copy, twice as high
    }
    const auto change = watch.See(1, ++frame, World(1, 200, 1, 0.3f, 0));
    CHECK(change && change->axis == 1 && change->before == 2 && change->now == 200);
    CHECK(change && std::bit_cast<float>(change->largest) == 200);
    CHECK(!watch.See(1, ++frame, World(1, 200, 1, 0.3f, 0))); // told once
    CHECK(!watch.See(2, ++frame, World(1, 500, 1, 0, 0)));    // new: not judged
    for (int i = 0; i < 100; ++i) CHECK(!watch.See(3, ++frame, World(1, 0, 1, 0, 0))); // flat on purpose
    CHECK(!watch.See(3, ++frame, World(1, 1, 1, 0, 0)));
    for (int i = 0; i < 100; ++i) CHECK(!watch.See(4, ++frame, World(1, 1, 1, 0, 0)));
    CHECK(watch.See(4, ++frame, World(1, NAN, 1, 0, 0)).has_value());
    if (failed) return 1;
    std::puts("axis watch: ok");
}

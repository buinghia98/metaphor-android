// The off-view proof for whole draws (vk_geom_bounds.h), on the host:
//   c++ -std=c++20 -Igpu/shadps4 tests/test_geom_bounds.cpp -o out/test_geom_bounds && out/test_geom_bounds
#include <cstdio>

#include "video_core/renderer_vulkan/vk_geom_bounds.h"

using namespace BbGeom;

static int failed = 0;
#define CHECK(x) ((x) ? 0 : (++failed, std::printf("line %d: %s\n", __LINE__, #x)))

int main() {
    // A maps (x, y, z) to the world unchanged in the program's order (wx at 12, wy 8, wz 4,
    // ww 0); B takes clip x, y, z, w from wx, wy, wz, ww (each row reversed).
    Constants a{}, b{};
    a[12] = 1; a[9] = 1; a[6] = 1; a[3] = 1;
    b[3] = 1; b[6] = 1; b[9] = 1; b[12] = 1;
    const Matrix m = ShadowMatrix(a, b);
    const Clip c = Transform(m, {0.25f, -0.5f, 0.75f});
    CHECK(c[0] == 0.25f && c[1] == -0.5f && c[2] == 0.75f && c[3] == 1.0f);
    const auto out = [&](float x0, float y0, float z0, float x1, float y1, float z1) {
        return OutsidePlanes(m, {{x0, y0, z0}, {x1, y1, z1}}, false);
    };
    CHECK(out(-0.5f, -0.5f, 0.2f, 0.5f, 0.5f, 0.8f) == 0);
    CHECK(out(1.5f, 0, 0.5f, 2, 0, 0.5f) == Right);
    CHECK(out(-3, 0, 0.5f, -2, 0, 0.5f) == Left);
    CHECK(out(0, 2, 0.5f, 0, 3, 0.5f) == Top);
    CHECK(out(0.5f, 0, 0.5f, 2, 0, 0.5f) == 0);    // across the edge
    CHECK(out(-2, 0, 0.5f, 2, 0, 0.5f) == 0);      // both sides, covering the view
    CHECK(out(1.00001f, 0, 0.5f, 2, 0, 0.5f) == 0); // within the margin
    CHECK(out(0, 0, 2, 0, 0, 3) == Far);
    CHECK(out(0, 0, -3, 0, 0, -2) == Near);
    CHECK(out(1.5f, 0, 0.5f, __builtin_nanf(""), 0, 0.5f) == 0);
    std::printf("geom bounds: %s\n", failed ? "FAILED" : "ok");
    return failed != 0;
}

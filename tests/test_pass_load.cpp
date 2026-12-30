// The proofs behind loading less on a tiled GPU (vk_pass_load.h), on the host:
//   c++ -std=c++20 -Igpu/shim -Igpu/shadps4 tests/test_pass_load.cpp -o out/test_pass_load && out/test_pass_load
#include <cstdio>
#include <vector>

#include "video_core/renderer_vulkan/vk_pass_load.h"

extern "C" const TitleProfile* runtime_title(void) {
    static const TitleProfile title{};
    return &title;
}

using namespace BbPassLoad;

static int failed = 0;
#define CHECK(x) ((x) ? 0 : (++failed, std::printf("line %d: %s\n", __LINE__, #x)))

static bool Covers(Shape shape, std::vector<Point> p) {
    return CoversTarget(shape, p, 1920, 1080);
}

int main() {
    const Point a{0, 0}, b{1920, 0}, c{0, 1080}, d{1920, 1080};
    CHECK(Covers(Shape::RectList, {a, b, c}));
    CHECK(Covers(Shape::RectList, {d, b, c}));
    CHECK(!Covers(Shape::RectList, {a, a, d}));
    CHECK(!Covers(Shape::RectList, {a, {960, 0}, c}));
    CHECK(Covers(Shape::TriangleStrip, {a, b, c, d}));
    CHECK(Covers(Shape::TriangleStrip, {b, a, d, c}));
    CHECK(!Covers(Shape::TriangleStrip, {a, b, d, c})); // shared edge is a side: a hole
    CHECK(Covers(Shape::Ring, {a, b, d, c}));
    CHECK(!Covers(Shape::Ring, {a, b, c, d}));
    CHECK(!Covers(Shape::TriangleStrip, {a, b, c, {1900, 1080}}));
    CHECK(!Covers(Shape::TriangleStrip, {{1, 0}, b, {1, 1080}, d}));
    CHECK(Covers(Shape::TriangleStrip, {{-1, -1}, {1921, -1}, {-1, 1081}, {1921, 1081}}));
    CHECK(Covers(Shape::TriangleList, {a, {3840, 0}, {0, 2160}}));
    CHECK(Covers(Shape::TriangleStrip, {a, {0, 2160}, {3840, 0}}));
    CHECK(!Covers(Shape::TriangleList, {a, b, c}));
    CHECK(!Covers(Shape::TriangleList, {a, {3000, 0}, {0, 1700}}));

    // Which way a strip or a triangle winds (framebuffer coordinates, y down): a to b to c is clockwise.
    CHECK(FacingKept(std::vector<Point>{a, b, c}, false, true, false));   // clockwise fronts, backs culled: kept
    CHECK(!FacingKept(std::vector<Point>{a, b, c}, true, false, false));  // the same, fronts culled
    CHECK(!FacingKept(std::vector<Point>{a, b, c}, false, true, true));   // counter-clockwise fronts: it is a back
    CHECK(FacingKept(std::vector<Point>{a, c, b}, false, true, true));
    CHECK(!FacingKept(std::vector<Point>{a, b, c}, true, true, false));
    CHECK(!FacingKept(std::vector<Point>{a, b, b}, false, false, false)); // no area

    const uint32_t through[] = {0xBEEB03FF, 9, 0xBE802100, 0x7E0002F2, 0xF80008CF, 0x00060504};
    const uint32_t other[] = {0xBE802100, 0x7E0002F2, 0xF80008CF, 0x00060500, 0, 0};
    CHECK(PassThroughPosition(through));
    CHECK(PassThroughPosition(through + 2));
    CHECK(!PassThroughPosition(other));

    std::printf("pass load: %s\n", failed ? "FAILED" : "ok");
    return failed != 0;
}

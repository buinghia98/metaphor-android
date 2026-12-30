// SPDX-License-Identifier: GPL-3.0-or-later
// The picture's shape on a screen that is not 16:9 (docs/mt/screen-shape.md): the size rules (src/screen_shape.h,
// gpu/shim/bbport_output.h), the cameras' wrappers (src/runtime_shape.c) on made-up cameras, and made-up pictures of
// a ball, a 2D circle, a full-screen fill and a video box as they come out on screens of many shapes. With a folder as
// the argument the pictures are written there (PPM).
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "bbport_output.h"
#include "bbport_ui2d.h"
extern "C" {
#include "../src/runtime_shape.c"
}

extern "C" const TitleProfile* runtime_title(void) {
    static TitleProfile title{};
    title.key = "metaphor";
    return &title;
}
extern "C" void runtime_title_text_range(uintptr_t* a, uintptr_t* b) { *a = *b = 0; }
extern "C" int guest_cpu_wrap(uintptr_t, GuestWrap) { return 0; }
extern "C" int guest_cpu_wrap_rare(uintptr_t, GuestWrap) { return 0; }

static int failed = 0;
#define CHECK(x) ((x) ? 0 : (++failed, std::printf("line %d: %s\n", __LINE__, #x)))
static const double Pi = 3.14159265358979323846;

// Today's rule for the game's picture, as it was before shapes.
static Vulkan::SceneResolution::Size Old(std::uint32_t width, std::uint32_t height) {
    if (width == 0 || height == 0) return {};
    const std::uint32_t h = std::min(height, width * 9 / 16);
    if (h >= 1080) return {};
    return {std::max(2u, (h * 16 / 9) & ~1u), std::max(2u, h & ~1u)};
}

static void Sizes() {
    CHECK(bb_shape_k(1920, 1080) == 1.0f && bb_shape_k(1280, 720) == 1.0f && bb_shape_k(854, 480) == 1.0f);
    CHECK(bb_shape_k(0, 0) == 1.0f && bb_shape_k(2560, 1440) == 1.0f && bb_shape_k(1918, 1080) == 1.0f);
    CHECK(std::fabs(bb_shape_k(1240, 1080) - 1240.0f / 1080 / (16.0f / 9)) < 1e-6f);
    CHECK(std::fabs(bb_shape_k(2400, 1080) - 1.25f) < 1e-6f);
    CHECK(std::fabs(bb_shape_k(1080, 2520) - float(BB_SHAPE_NARROWEST / (16.0 / 9))) < 1e-6f); // 9:21: bars
    CHECK(std::fabs(bb_shape_k(5120, 1080) - float(BB_SHAPE_WIDEST / (16.0 / 9))) < 1e-6f);    // past 32:9: bars
    // Not shaped: exactly the rule of before, for any size.
    for (std::uint32_t w = 0; w <= 4100; w += 7)
        for (std::uint32_t h = 0; h <= 2400; h += 11) CHECK(BbOutput::Drawn(w, h) == Old(w, h));
    CHECK((BbOutput::Drawn(1240, 1080, true) == Vulkan::SceneResolution::Size{1240, 1080}));
    CHECK((BbOutput::Drawn(1920, 1080, true) == Vulkan::SceneResolution::Size{}));
    CHECK((BbOutput::Drawn(2400, 1080, true) == Vulkan::SceneResolution::Size{}));
    CHECK((BbOutput::Drawn(2208, 1840, true) == Vulkan::SceneResolution::Size{}));
    CHECK((BbOutput::Drawn(1201, 901, true) == Vulkan::SceneResolution::Size{1200, 900}));
    // Screens from 9:21 to 32:9, odd sizes too.
    for (double shape = 9.0 / 21; shape < 32.0 / 9 + 0.01; shape *= 1.013) {
        const std::uint32_t h = 1081, w = std::uint32_t(h * shape) | 1;
        const float k = bb_shape_k(w, h);
        const auto size = BbOutput::Drawn(w, h, k != 1.0f);
        CHECK(size.width <= 1920 && size.height <= 1080 && !(size.width & 1) && !(size.height & 1));
        for (float fovy : {20.0f, 40.0f, 60.0f}) {
            const float wide = bb_shape_fovy(fovy, k);
            // The builder's matrix: y scale cot(fovy / 2), x scale that over the aspect.
            const double y = 1 / std::tan(wide * Pi / 360), x = y / (16.0 / 9 * k);
            const double y0 = 1 / std::tan(fovy * Pi / 360), x0 = y0 / (16.0 / 9);
            if (k < 1) CHECK(std::fabs(x - x0) < 1e-4 * x0 && y < y0);        // the width of view stays
            else CHECK(std::fabs(y - y0) < 1e-4 * y0 && (k == 1 || x < x0)); // the height stays
            CHECK(wide < 130.0f);
        }
        // A place worked out with the changed camera, put back, then squeezed and stretched like the rest of the 2D,
        // is where the changed camera draws it.
        const double drawn_x = 0.6, drawn_y = -0.4; // in the unchanged camera's picture, -1..1
        const double ndc_x = drawn_x * bb_shape_squeeze_x(k), ndc_y = drawn_y * bb_shape_squeeze_y(k);
        const float gx = bb_shape_screen_x(float(960 + 960 * ndc_x), k), gy = bb_shape_screen_y(float(540 + 540 * ndc_y), k);
        CHECK(std::fabs((gx - 960) / 960 * bb_shape_squeeze_x(k) - ndc_x) < 1e-5);
        CHECK(std::fabs((gy - 540) / 540 * bb_shape_squeeze_y(k) - ndc_y) < 1e-5);
    }
}

struct Camera { // the game's fields the wrappers touch
    unsigned char bytes[0x2b0];
    float& at(unsigned o) { return *reinterpret_cast<float*>(bytes + o); }
    std::uint32_t& kind() { return *reinterpret_cast<std::uint32_t*>(bytes + 0x1a4); }
};
static Camera Made(float fovy, float aspect, std::uint32_t kind) {
    Camera c{};
    c.at(0x198) = fovy;
    c.at(0x19c) = aspect;
    c.kind() = kind;
    return c;
}

static void Cameras() {
    set_shape(bb_shape_k(1240, 1080));
    const float k = shape();
    Camera screen = Made(40, 16.0f / 9, 0), square = Made(40, 1.0f, 0), flat = Made(40, 16.0f / 9, 1);
    std::uint64_t gpr[16] = {}, keep[4] = {};
    for (Camera* c : {&screen, &square, &flat}) {
        gpr[RDI_] = reinterpret_cast<std::uint64_t>(c->bytes);
        camera_made(gpr, 0, keep);
        const bool ours = c == &screen;
        CHECK((c->at(0x19c) != (c == &square ? 1.0f : 16.0f / 9)) == ours);
        if (ours) CHECK(c->at(0x198) == bb_shape_fovy(40, k) && c->at(0x19c) == 16.0f / 9 * k);
        camera_made(gpr, 1, keep);
        CHECK(c->at(0x198) == 40 && c->at(0x19c) == (c == &square ? 1.0f : 16.0f / 9)); // its own again
    }
    // Inside a view's update the numbers stay until it ends; a second making does not widen twice.
    gpr[RDI_] = reinterpret_cast<std::uint64_t>(screen.bytes);
    view_updated(gpr, 0, keep);
    camera_made(gpr, 0, keep);
    camera_made(gpr, 1, keep);
    camera_made(gpr, 0, keep);
    camera_made(gpr, 1, keep);
    CHECK(screen.at(0x198) == bb_shape_fovy(40, k));
    view_updated(gpr, 1, keep);
    CHECK(screen.at(0x198) == 40 && screen.at(0x19c) == 16.0f / 9);
    // What the game sets meanwhile stays.
    view_updated(gpr, 0, keep);
    camera_made(gpr, 0, keep);
    screen.at(0x198) = 55;
    camera_made(gpr, 1, keep);
    view_updated(gpr, 1, keep);
    CHECK(screen.at(0x198) == 55 && screen.at(0x19c) == 16.0f / 9);
    // A place on the screen: corrected for the widened camera alone, and only when there is one.
    float out[2] = {960, 540 + 100 * k};
    std::uint64_t call[16] = {}, held_call[4] = {};
    call[RDI_] = reinterpret_cast<std::uint64_t>(screen.bytes);
    call[RDX_] = reinterpret_cast<std::uint64_t>(out);
    put_on_screen(call, 0, held_call);
    call[RAX_] = 1;
    put_on_screen(call, 1, held_call);
    CHECK(out[0] == 960 && std::fabs(out[1] - 640) < 0.01f);
    for (int behind = 0; behind < 2; ++behind) {
        out[1] = 100;
        call[RDI_] = reinterpret_cast<std::uint64_t>(behind ? screen.bytes : square.bytes);
        put_on_screen(call, 0, held_call);
        call[RAX_] = !behind;
        put_on_screen(call, 1, held_call);
        CHECK(out[1] == 100);
    }
}

// ---- Made-up pictures: what the screen shows -------------------------------------------------------------------------
struct Picture {
    int w, h;
    std::vector<std::uint32_t> px;
    Picture(int w_, int h_) : w(w_), h(h_), px(std::size_t(w_) * h_, 0) {}
    std::uint32_t& at(int x, int y) { return px[std::size_t(y) * w + x]; }
    // The box of a colour.
    bool box(std::uint32_t c, int& x0, int& y0, int& x1, int& y1) {
        x0 = w, y0 = h, x1 = -1, y1 = -1;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                if (at(x, y) == c) x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x), y1 = std::max(y1, y);
        return x1 >= 0;
    }
};

static void Shown(int sw, int sh, const char* folder) {
    const float k = bb_shape_k(sw, sh);
    // The screen's part for the shape (bars past the limits), as ScreenShape in the app.
    const double shape_now = k == 1 ? 16.0 / 9 : 16.0 / 9 * k;
    const int ow = sw > sh * shape_now ? int(std::lround(sh * shape_now)) : sw;
    const int oh = sw > sh * shape_now ? sh : int(std::lround(sw / shape_now));
    Picture game(1920, 1080);
    const float sx = bb_shape_squeeze_x(k), sy = bb_shape_squeeze_y(k);
    // A full-screen fill (its corners stay), then a ball through the changed camera, a 2D circle and a 16:9 video box.
    std::fill(game.px.begin(), game.px.end(), 0x202020u);
    const float wide = bb_shape_fovy(40, k);
    const double py = 1 / std::tan(wide * Pi / 360), px = py / (16.0 / 9 * k);
    for (int y = 0; y < 1080; ++y)
        for (int x = 0; x < 1920; ++x) {
            const double nx = (x + 0.5) / 960 - 1, ny = (y + 0.5) / 540 - 1;
            // 2D: a video box over the whole 16:9 screen and a circle in it, squeezed towards the middle.
            const double ux = nx / sx, uy = ny / sy; // where this point came from in the game's 16:9 screen
            if (std::fabs(ux) <= 1 && std::fabs(uy) <= 1) {
                const bool edge = std::fabs(ux) > 0.98 || std::fabs(uy) > 0.97;
                if (edge) game.at(x, y) = 0x0000ffu;
                if (std::hypot((ux - 0.5) * 960, uy * 540) < 150) game.at(x, y) = 0x00ff00u;
            }
            // 3D: a ball of radius 1 ten units ahead, left of the middle.
            const double dx = nx / px, dy = ny / py, dz = 1, cx = -2.5, cz = 10;
            const double b = dx * cx + dz * cz, a = dx * dx + dy * dy + dz * dz, c = cx * cx + cz * cz - 1;
            if (b * b - a * c >= 0) game.at(x, y) = 0xff0000u;
        }
    Picture screen(sw, sh);
    for (int y = 0; y < oh; ++y)
        for (int x = 0; x < ow; ++x)
            screen.at((sw - ow) / 2 + x, (sh - oh) / 2 + y) = game.at(int((x + 0.5) * 1920 / ow), int((y + 0.5) * 1080 / oh));
    int x0, y0, x1, y1;
    CHECK(screen.box(0x00ff00u, x0, y0, x1, y1)); // the 2D circle
    CHECK(std::abs((x1 - x0) - (y1 - y0)) <= 2 + (x1 - x0) / 100);
    CHECK(screen.box(0xff0000u, x0, y0, x1, y1)); // the ball (seen off the axis: a touch wider than high)
    CHECK(double(x1 - x0) / (y1 - y0) > 0.97 && double(x1 - x0) / (y1 - y0) < 1.07);
    CHECK(screen.box(0x0000ffu, x0, y0, x1, y1)); // the 16:9 box
    CHECK(std::fabs(double(x1 - x0 + 1) / (y1 - y0 + 1) - 16.0 / 9) < 0.02);
    // The fill reaches every edge of the shown part.
    CHECK(screen.at((sw - ow) / 2, (sh - oh) / 2) != 0 && screen.at((sw - ow) / 2 + ow - 1, (sh - oh) / 2 + oh - 1) != 0);
    if (folder) {
        const std::string path = std::string(folder) + "/shape_" + std::to_string(sw) + "x" + std::to_string(sh) + ".ppm";
        if (FILE* f = std::fopen(path.c_str(), "wb")) {
            std::fprintf(f, "P6 %d %d 255\n", sw, sh);
            for (const std::uint32_t c : screen.px) std::fprintf(f, "%c%c%c", c >> 16 & 255, c >> 8 & 255, c & 255);
            std::fclose(f);
        }
    }
}

static void Overlays() {
    const auto box = [](float l, float t, float r, float b) {
        BbUi2D::Box out;
        out.Add(l, t), out.Add(r, b);
        return out;
    };
    const float y = bb_shape_squeeze_y(bb_shape_k(1240, 1080));
    using F = std::array<float, 2>;
    CHECK((BbUi2D::Squeeze(box(0, 0, 1920, 1080), true, 1, y) == F{1, 1}));        // a tint, a fade
    CHECK((BbUi2D::Squeeze(box(-10, -10, 1930, 1090), true, 1, y) == F{1, 1}));    // one a little larger
    CHECK((BbUi2D::Squeeze(box(-459, -297, 2187, 1413), true, 1, y) == F{1, y}));  // a menu's plain shape, far past it
    CHECK((BbUi2D::Squeeze(box(0, 0, 1920, 1080), false, 1, y) == F{1, y}));       // a video, a painting
    CHECK((BbUi2D::Squeeze(box(-233, -299, 2166, 1380), false, 1, y) == F{1, y})); // a menu's art
    CHECK((BbUi2D::Squeeze(box(440, -488, 2357, 1428), false, 1, y) == F{1, y}));  // as tall as the screen only
    CHECK((BbUi2D::Squeeze(box(0, 700, 700, 1111), true, 1, y) == F{1, y}));
    const float x = bb_shape_squeeze_x(bb_shape_k(2400, 1080));
    CHECK((BbUi2D::Squeeze(box(0, 0, 1920, 1080), true, x, 1) == F{1, 1}));
    CHECK((BbUi2D::Squeeze(box(0, 0, 1920, 1080), false, x, 1) == F{x, 1}));
    CHECK((BbUi2D::Squeeze(BbUi2D::Box{}, true, x, y) == F{x, y}));
    CHECK(BbUi2D::Gradient(true, 21600) && !BbUi2D::Gradient(false, 21600) && !BbUi2D::Gradient(true, 6));
    CHECK(BbUi2D::Video(2, 2, true) && BbUi2D::Video(3, 3, true));   // a video's planes
    CHECK(!BbUi2D::Video(5, 1, true)); // the picture-wide effect of the field's search (it was squeezed: hard edges)
    CHECK(!BbUi2D::Video(6, 1, true) && !BbUi2D::Video(1, 1, true) && !BbUi2D::Video(3, 3, false)); // a light, a mask, small ones
}

// Draws of the field's HUD as one frame on the device had them (left, top, right, bottom on the 16:9 screen).
static void Panels() {
    const auto box = [](float l, float t, float r, float b) {
        BbUi2D::Box out;
        out.Add(l, t), out.Add(r, b);
        return out;
    };
    using E = std::array<int, 2>;
    const auto all = [&](E want, std::initializer_list<std::array<float, 4>> boxes) {
        for (const auto& b : boxes) CHECK(BbUi2D::Edge(BbUi2D::Hud::Field, box(b[0], b[1], b[2], b[3])) == want);
    };
    all({1, -1}, {{990, 46, 1959, 59}, {1463, -48, 2203, 207}, {1583, -170, 2081, 329}, {1526, 69, 1541, 88},
                  {1725, -28, 1939, 186}, {1751, 61, 1866, 100}});
    all({-1, 1}, {{65, 694, 306, 935}, {-62, 566, 435, 1065}, {42, 645, 358, 1023}, {28, 711, 397, 1010},
                  {252, 717, 329, 795}, {65, 694, 1089, 1718}, {-413, 874, 735, 1130}, {-9, 744, 542, 1113},
                  {0, 945, 688, 1029}, {127, 1001, 136, 1019}, {9, 161, 205, 1118}});
    all({1, 1}, {{1034, 863, 2140, 1035}, {977, 904, 1983, 970}, {1251, 894, 1330, 975}, {1702, 998, 1860, 1034},
                 {865, 998, 990, 1034}, {985, 991, 1035, 1041}, {1255, 966, 1920, 968}});
    all({1, 0}, {{1755, 348, 1836, 745}, {1691, 533, 1916, 572}, {1762, 574, 1893, 736}, {1629, 563, 1788, 729},
                 {1002, 525, 1972, 547}, {1832, 497, 1972, 1085}, {1551, 263, 2233, 799}});
    // Stays: a full screen, the date's huge backdrop on a tall screen, what is in the middle (the talk prompt, markers).
    all({0, 0}, {{0, 0, 1920, 1080}, {-103, -24, 2296, 1123}, {915, 560, 1240, 640}, {560, 380, 640, 440},
                 {1000, 400, 1080, 470}});
    BbUi2D::HudSigns signs;
    signs.Note(box(42, 645, 358, 1023), true);
    CHECK(signs.Kind() == BbUi2D::Hud::None); // a round map alone
    for (int i = 0; i < 8; ++i) signs.Note(box(900 + 20 * i, 1009, 915 + 20 * i, 1024), true);
    CHECK(signs.Kind() == BbUi2D::Hud::Field);
    // A full party: the leader's row and three more above it, each about 71 lines higher, and their masks.
    for (int row = 0; row < 4; ++row) {
        const float up = 71.0f * row;
        for (const auto& b : {std::array{1034.f, 863.f, 2140.f, 1035.f}, {977.f, 904.f, 1983.f, 970.f},
                              {1463.f, 902.f, 2003.f, 978.f}, {1251.f, 894.f, 1330.f, 975.f}, {1330.f, 937.f, 1368.f, 950.f},
                              {1494.f, 929.f, 1558.f, 949.f}, {1255.f, 966.f, 1920.f, 968.f}})
            CHECK((BbUi2D::Edge(BbUi2D::Hud::Field, box(b[0], b[1] - up, b[2], b[3] - up)) == E{1, 1}));
    }
    // While the game saves, the button row is gone: the round map with a party row, the mission or the date will do.
    for (const auto& with : {box(1034, 863, 2140, 1035), box(1463, -48, 2203, 207), box(-449, 286, 4034, 785)}) {
        BbUi2D::HudSigns saving;
        saving.Note(box(42, 645, 358, 1023), true);
        saving.Note(with, true);
        CHECK(saving.Kind() == BbUi2D::Hud::Field);
    }
    BbUi2D::HudSigns menu; // the main menu's art
    for (const auto& b : {box(-233, -299, 2166, 1380), box(42, 741, 328, 1095), box(-26, 703, 193, 1095)}) menu.Note(b, true);
    CHECK(menu.Kind() == BbUi2D::Hud::None);
    // A battle and a conversation, from frames of the device as well.
    const auto in = [&](BbUi2D::Hud hud, E want, std::initializer_list<std::array<float, 4>> boxes) {
        for (const auto& b : boxes)
            if (BbUi2D::Edge(hud, box(b[0], b[1], b[2], b[3])) != want) ++failed, std::printf("hud %d box %g %g %g %g\n", int(hud), b[0], b[1], b[2], b[3]);
    };
    const auto battle = BbUi2D::Hud::Battle, talk = BbUi2D::Hud::Talk;
    in(battle, {-1, -1}, {{578, -4, 721, 138}, {672, 8, 814, 151}, {388, -281, 1100, 430}, {744, 1, 1042, 181},
                          {231, 47, 991, 83}, {151, 54, 172, 125}});
    in(battle, {1, 1}, {{942, 835, 1932, 902}, {940, 774, 2046, 978}, {1081, 822, 1922, 912}, {1216, 954, 1295, 1036},
                        {940, 903, 2046, 1107}});
    in(battle, {-1, 1}, {{119, 879, 311, 971}, {55, 855, 309, 972}, {-107, 533, 343, 1146}, {75, 998, 211, 1034},
                         {572, 1009, 628, 1024}, {734, 991, 784, 1041}});
    // The command wheel, what is tied to a figure and the huge backdrops stay.
    in(battle, {0, 0}, {{237, 652, 434, 849}, {76, 230, 525, 679}, {609, 608, 916, 781}, {147, 630, 348, 720},
                        {179, 352, 548, 554}, {-403, -1383, 2380, 1377}, {301, -830, 1819, 834}, {0, 0, 1920, 1080}});
    in(talk, {0, 1}, {{-15, 272, 864, 1088}, {456, 807, 1106, 936}, {407, 875, 1579, 1045}, {532, 839, 617, 870},
                      {1717, 870, 1767, 920}, {1762, 887, 1855, 912}, {1430, 841, 1726, 1137}, {282, 532, 1896, 1374}});
    in(talk, {0, 0}, {{1240, 250, 1280, 340}, {0, 0, 1920, 1080}});
    BbUi2D::HudSigns fight, chat, camp;
    for (const float t : {835.f, 900.f, 964.f}) fight.Note(box(942, t, 1932, t + 67), true);
    CHECK(fight.Kind() == battle);
    for (const float t : {870.f, 911.f, 952.f, 993.f}) chat.Note(box(1717, t, 1767, t + 50), true);
    CHECK(chat.Kind() == talk);
    for (const float l : {1404.f, 1500.f, 1587.f, 1717.f}) camp.Note(box(l, 991, l + 50, 1041), true);
    CHECK(camp.Kind() == BbUi2D::Hud::None); // icons side by side are no conversation
    // On 1240x1080 the bottom row keeps its margin to the real bottom: y' = 540 + (y - 540) k + shift.
    const float y = bb_shape_squeeze_y(bb_shape_k(1240, 1080));
    const auto down = BbUi2D::Shift({-1, 1}, 1, y);
    CHECK(std::fabs((540 + (1080 - 540) * y + down[1]) - 1080) < 0.01f && down[0] == 0);
    const auto up = BbUi2D::Shift({1, -1}, 1, y);
    CHECK(std::fabs(540 + (0 - 540) * y + up[1]) < 0.01f);
    const float x = bb_shape_squeeze_x(bb_shape_k(2400, 1080));
    CHECK(std::fabs((960 + (1920 - 960) * x + BbUi2D::Shift({1, 0}, x, 1)[0]) - 1920) < 0.01f);
}

/// A conversation with a choice open: its icons lie side by side then, the text box is where it always is (2026-12-30).
void Choices() {
    using E = std::array<int, 2>;
    const auto box = [](float l, float t, float r, float d) { BbUi2D::Box b; b.Add(l, t), b.Add(r, d); return b; };
    for (const auto& text : {box(-93, 640, 2004, 1278), box(395, 878, 1956, 1080), box(502, 905, 1604, 1087)}) {
        BbUi2D::HudSigns signs;
        signs.Note(text, true);
        CHECK(signs.Kind() == BbUi2D::Hud::Talk);
        for (const float x : {1500.f, 1587.f, 1742.f}) signs.Note(box(x, 991, x + 50, 1041), true);
        CHECK(signs.Kind() == BbUi2D::Hud::Choice);
    }
    for (const auto& b : {box(-15, 272, 864, 1088), box(1082, 571, 1720, 794), box(1514, 671, 1530, 698), box(1312, 727, 1678, 791),
                          box(1461, 492, 1837, 880), box(1452, -1, 1860, 1081), box(1656, 448, 1880, 664), box(1742, 991, 1792, 1041)})
        CHECK((BbUi2D::Edge(BbUi2D::Hud::Choice, b) == E{0, 1}));
    CHECK((BbUi2D::Edge(BbUi2D::Hud::Choice, box(0, 0, 1920, 1080)) == E{0, 0}));
}

/// The upper rows of a full party as the game draws them (Pocket DMG, 2026-12-30), and the row above them, 46 higher.
void PartyRows() {
    using E = std::array<int, 2>;
    const float rows[][4] = {{1430, 816, 2000, 960}, {1485, 859, 1912, 902}, {1348, 857, 1927, 904}, {1646, 856, 1952, 906},
                             {1541, 884, 1618, 898}, {1606, 884, 1683, 898}, {1659, 884, 1736, 898}, {1538, 877, 1679, 879},
                             {1536, 861, 1816, 884}, {1485, 850, 1540, 907}, {1441, 770, 2011, 914}, {1359, 810, 1939, 858},
                             {1658, 810, 1963, 859}, {1552, 838, 1629, 852}, {1618, 838, 1695, 852}, {1665, 838, 1742, 852},
                             {1550, 830, 1691, 833}, {1496, 803, 1551, 860}};
    for (const auto& r : rows) {
        for (const float up : {0.0f, r[1] < 860 && r[3] < 915 ? 46.0f : 0.0f}) {
            BbUi2D::Box b;
            b.Add(r[0], r[1] - up), b.Add(r[2], r[3] - up);
            CHECK((BbUi2D::Edge(BbUi2D::Hud::Field, b) == E{1, 1}));
        }
    }
    // The weather and the date above them stay at their height.
    for (const auto& w : {std::array{1762.f, 574.f, 1893.f, 736.f}, {1629, 563, 1788, 729}, {1710, 615, 1794, 699}, {1844, 655, 1868, 675},
                          {1772, 642, 1848, 673}, {1755, 348, 1836, 745}}) {
        BbUi2D::Box b;
        b.Add(w[0], w[1]), b.Add(w[2], w[3]);
        CHECK((BbUi2D::Edge(BbUi2D::Hud::Field, b) == E{1, 0}));
    }
}

int main(int argc, char** argv) {
    Panels();
    Overlays();
    PartyRows();
    Choices();
    Sizes();
    Cameras();
    for (const auto [w, h] : {std::pair{1240, 1080}, {1920, 1080}, {2400, 1080}, {1600, 1200}, {1080, 1080}, {3840, 1080},
                              {1001, 773}, {1080, 2520}})
        Shown(w, h, argc > 1 ? argv[1] : nullptr);
    std::printf("screen shape: %s\n", failed ? "FAILED" : "ok");
    return failed != 0;
}

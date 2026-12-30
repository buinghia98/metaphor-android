// SPDX-License-Identifier: GPL-2.0-or-later
// BB_HIDDEN_CULL (vk_hidden_math.h) against exact visibility on random scenes: the depth picture of one
// camera, drawn pixel by pixel, and boxes seen from a camera that has since turned or moved, drawn the same
// way. No box with one visible sample may be reported hidden, except where the eye moved and the picture's
// gaps make that possible (counted, and shown by a made case). Also the camera from two draws' matrices.
// c++ -std=c++20 -O2 -Igpu/shadps4 tests/test_hidden_cull.cpp -o /tmp/t && /tmp/t
#undef NDEBUG
#include <cassert>
#include <chrono>
#include <cstdio>
#include <random>

#include "video_core/renderer_vulkan/vk_hidden_math.h"

using namespace BbHidden;

namespace {
std::mt19937 rng{7};
float Uniform(float a, float b) {
    return std::uniform_real_distribution<float>(a, b)(rng);
}

/// A perspective looking down +z of the world: x, y by `focal`, depth 0 at near and 1 at far (or the
/// other way round).
Double Projection(float focal, float aspect, float near_z, float far_z, bool reversed) {
    Double m{};
    m[0][0] = focal / aspect;
    m[1][1] = focal;
    const double a = double(far_z) / (far_z - near_z), b = -double(near_z) * far_z / (far_z - near_z);
    m[2][2] = reversed ? 1 - a : a;
    m[2][3] = reversed ? -b : b;
    m[3][2] = 1;
    return m;
}

struct Pixels {
    View view;
    std::vector<float> depth; ///< nearest z/w, 1 where nothing
    void Reset(const View& v) {
        view = v;
        depth.assign(size_t(v.width) * v.height, 1.0f);
    }
    /// A triangle in clip space, cut at the near plane; `fn(pixel, z)` for the samples inside (edges
    /// count: the widest reading).
    template <class Fn>
    void Each(const std::array<std::array<double, 4>, 3>& clip, Fn&& fn) const {
        std::vector<std::array<double, 4>> poly;
        for (int i = 0; i < 3; ++i) {
            const auto &p = clip[i], &q = clip[(i + 1) % 3];
            const double dp = p[2], dq = q[2];
            if (dp >= 0) poly.push_back(p);
            if ((dp >= 0) != (dq >= 0)) {
                const double t = dp / (dp - dq);
                std::array<double, 4> m;
                for (int k = 0; k < 4; ++k) m[k] = p[k] + t * (q[k] - p[k]);
                poly.push_back(m);
            }
        }
        for (size_t i = 2; i < poly.size(); ++i) {
            struct V { double x, y, z; } v[3];
            const std::array<double, 4>* c[3] = {&poly[0], &poly[i - 1], &poly[i]};
            for (int k = 0; k < 3; ++k) {
                const auto& h = *c[k];
                v[k] = {view.x_offset + view.x_scale * h[0] / h[3], view.y_offset + view.y_scale * h[1] / h[3],
                        h[2] / h[3]};
            }
            const double area = (v[1].x - v[0].x) * (v[2].y - v[0].y) - (v[1].y - v[0].y) * (v[2].x - v[0].x);
            if (area == 0) continue;
            const int x0 = std::max(0.0, std::floor(std::min({v[0].x, v[1].x, v[2].x})) - 1);
            const int y0 = std::max(0.0, std::floor(std::min({v[0].y, v[1].y, v[2].y})) - 1);
            const int x1 = std::min(double(view.width) - 1, std::ceil(std::max({v[0].x, v[1].x, v[2].x})) + 1);
            const int y1 = std::min(double(view.height) - 1, std::ceil(std::max({v[0].y, v[1].y, v[2].y})) + 1);
            for (int y = y0; y <= y1; ++y) {
                for (int x = x0; x <= x1; ++x) {
                    const double px = x + 0.5, py = y + 0.5;
                    const auto side = [&](const V& p, const V& q) {
                        return ((q.x - p.x) * (py - p.y) - (q.y - p.y) * (px - p.x)) / area;
                    };
                    const double a = side(v[1], v[2]), b = side(v[2], v[0]), g = side(v[0], v[1]);
                    if (a >= -1e-12 && b >= -1e-12 && g >= -1e-12) {
                        fn(size_t(y) * view.width + x, float(a * v[0].z + b * v[1].z + g * v[2].z));
                    }
                }
            }
        }
    }
};

using Triangle = std::array<std::array<double, 3>, 3>;

std::array<std::array<double, 4>, 3> Clip(const Double& c, const Triangle& t) {
    std::array<std::array<double, 4>, 3> out;
    for (int i = 0; i < 3; ++i) {
        for (int r = 0; r < 4; ++r) out[i][r] = c[r][0] * t[i][0] + c[r][1] * t[i][1] + c[r][2] * t[i][2] + c[r][3];
    }
    return out;
}

/// The camera at `eye` turned by `yaw` (x right, y up, looking down +z).
Double CameraAt(const std::array<double, 3>& eye, double yaw) {
    const double c = std::cos(yaw), s = std::sin(yaw);
    Double v{{{c, 0, -s, 0}, {0, 1, 0, 0}, {s, 0, c, 0}, {0, 0, 0, 1}}};
    for (int r = 0; r < 3; ++r) v[r][3] = -(v[r][0] * eye[0] + v[r][1] * eye[1] + v[r][2] * eye[2]);
    return Multiply(Projection(1.3f, 16.0f / 9, 10, 100000, false), v);
}

View TestView() {
    View v;
    v.width = 320, v.height = 176;
    v.x_scale = 160, v.x_offset = 160;
    v.y_scale = -88, v.y_offset = 88;
    return v;
}

struct Box {
    std::array<float, 3> low, high;
};
const int Faces[12][3] = {{0, 1, 3}, {0, 3, 2}, {4, 6, 7}, {4, 7, 5}, {0, 4, 5}, {0, 5, 1},
                          {2, 3, 7}, {2, 7, 6}, {0, 2, 6}, {0, 6, 4}, {1, 5, 7}, {1, 7, 3}};

inline bool Hidden(const Pyramid& picture, const View& view, const Lens& lens, const Double& m,
                   const std::array<float, 3>& low, const std::array<float, 3>& high, float grow,
                   const Since& since) {
    return Judge(picture, view, lens, m, low, high, grow, since) == Why::Hidden;
}

/// The samples of the box that show, and the extent they cover.
struct Shows {
    int samples = 0, wide = 0, high = 0;
};
bool Seen(const Pixels& scene, const Double& camera, const Box& box, Shows* shows = nullptr) {
    bool seen = false;
    int x0 = 1 << 20, x1 = -1, y0 = 1 << 20, y1 = -1;
    std::vector<bool> mark(shows ? scene.depth.size() : 0);
    for (const auto& f : Faces) {
        Triangle t;
        for (int i = 0; i < 3; ++i) {
            const int k = f[i];
            t[i] = {k & 1 ? box.high[0] : box.low[0], k & 2 ? box.high[1] : box.low[1],
                    k & 4 ? box.high[2] : box.low[2]};
        }
        scene.Each(Clip(camera, t), [&](size_t at, float z) {
            if (!(z <= scene.depth[at])) return;
            seen = true;
            if (shows && !mark[at]) {
                mark[at] = true;
                ++shows->samples;
                const int x = int(at % scene.view.width), y = int(at / scene.view.width);
                x0 = std::min(x0, x), x1 = std::max(x1, x), y0 = std::min(y0, y), y1 = std::max(y1, y);
            }
        });
    }
    if (shows && shows->samples) shows->wide = x1 - x0 + 1, shows->high = y1 - y0 + 1;
    return seen;
}

void Draw(Pixels& pixels, const Double& camera, const std::vector<Triangle>& scene) {
    pixels.Reset(TestView());
    for (const Triangle& t : scene) {
        pixels.Each(Clip(camera, t), [&](size_t at, float z) { pixels.depth[at] = std::min(pixels.depth[at], z); });
    }
}

std::vector<float> Blocks(const Pixels& p) {
    const uint32_t across = (p.view.width + Block - 1) / Block, down = (p.view.height + Block - 1) / Block;
    std::vector<float> out(size_t(across) * down * 2);
    for (uint32_t y = 0; y < down; ++y) {
        for (uint32_t x = 0; x < across; ++x) {
            float low = 1e30f, high = -1e30f;
            for (uint32_t j = 0; j < Block; ++j) {
                for (uint32_t i = 0; i < Block; ++i) {
                    const uint32_t px = std::min(x * Block + i, p.view.width - 1);
                    const uint32_t py = std::min(y * Block + j, p.view.height - 1);
                    low = std::min(low, p.depth[size_t(py) * p.view.width + px]);
                    high = std::max(high, p.depth[size_t(py) * p.view.width + px]);
                }
            }
            out[(size_t(y) * across + x) * 2] = low;
            out[(size_t(y) * across + x) * 2 + 1] = high;
        }
    }
    return out;
}

Triangle Make(double ax, double ay, double az, double bx, double by, double bz, double cx, double cy, double cz) {
    return {{{ax, ay, az}, {bx, by, bz}, {cx, cy, cz}}};
}
void Wall(std::vector<Triangle>& s, double x0, double x1, double y0, double y1, double z0, double z1) {
    s.push_back(Make(x0, y0, z0, x1, y0, z1, x1, y1, z1));
    s.push_back(Make(x0, y0, z0, x1, y1, z1, x0, y1, z0));
}

struct Tally {
    uint64_t boxes = 0, visible = 0, said = 0, hidden_then = 0, wrong = 0;
    std::array<uint64_t, 6> why{};
    uint64_t clipped = 0; ///< said hidden only by cutting the box to the view
    std::vector<Shows> shown; ///< of the wrong ones
};

/// Random streets: a ground, house fronts at various depths, posts; boxes behind and about.
Tally Run(float turn, float move, float layer, int scenes, float movers = 0, float forward = 0) {
    Tally out;
    Pixels then, now;
    Pyramid pyramid;
    for (int scene = 0; scene < scenes; ++scene) {
        std::vector<Triangle> s;
        Wall(s, -40000, 40000, -200, -200, -1000, -1000); // (degenerate: nothing)
        s.push_back(Make(-20000, -170, 100, 20000, -170, 100, 0, -170, 60000));
        const int fronts = 2 + int(rng() % 6);
        for (int i = 0; i < fronts; ++i) {
            const double z = Uniform(400, 6000), x = Uniform(-z, z), w = Uniform(200, 2500),
                         h = Uniform(200, 1500), tilt = Uniform(-0.3f, 0.3f);
            Wall(s, x - w, x + w, -170, h, z - w * tilt, z + w * tilt);
        }
        std::vector<Triangle> later = s; // the same with the people a step on
        for (int i = int(rng() % 4) + (movers > 0); i > 0; --i) {
            const double z = Uniform(150, 1500), x = Uniform(-z, z), w = Uniform(5, movers > 0 ? 200 : 60),
                         h = Uniform(50, 600), step = Uniform(-movers, movers);
            Wall(s, x - w, x + w, -170, h, z, z);
            Wall(later, x - w + step, x + w + step, -170, h, z, z);
        }
        const Double c0 = CameraAt({0, 0, 0}, 0);
        const std::array<double, 3> eye{Uniform(-move, move), Uniform(-move, move) * 0.3,
                                        forward != 0 ? forward : Uniform(-move, move)};
        const Double c1 = CameraAt(eye, Uniform(-turn, turn));
        Draw(then, c0, s);
        Draw(now, c1, later);
        Lens lens;
        assert(PlainCamera(c0) && LensOf(c0, TestView(), lens));
        const std::vector<float> blocks = Blocks(then);
        pyramid.Build(blocks.data(), TestView(), lens);
        Since since;
        since.eye = float(std::sqrt(eye[0] * eye[0] + eye[1] * eye[1] + eye[2] * eye[2]));
        since.layer = layer;
        since.moving = movers;
        since.still = turn == 0 && move == 0 && forward == 0;
        for (int i = 0; i < 200; ++i) {
            const float z = Uniform(300, 12000), size = Uniform(10, z / 8);
            const std::array<float, 3> centre{Uniform(-1.3f * z, 1.3f * z), Uniform(-170, z / 4), z};
            Box box;
            for (int k = 0; k < 3; ++k) {
                const float half = size * Uniform(0.1f, 1);
                box.low[k] = centre[k] - half;
                box.high[k] = centre[k] + half;
            }
            const Why plain = Judge(pyramid, TestView(), lens, c0, box.low, box.high, 0.0f, since);
            const Why why = JudgeInView(pyramid, TestView(), lens, c0, Single(c1), box.low, box.high, 0.0f, since);
            out.clipped += why == Why::Hidden && plain == Why::Outside;
            ++out.why[uint32_t(why)];
            const bool said = why == Why::Hidden;
            Box moved = box; // a thing on the move itself
            if (movers > 0) {
                const float step = Uniform(-movers, movers);
                moved.low[0] += step, moved.high[0] += step;
            }
            const bool seen = Seen(now, c1, moved);
            ++out.boxes;
            out.visible += seen;
            out.hidden_then += !Seen(then, c0, box);
            out.said += said;
            out.wrong += said && seen;
            if (said && seen) {
                Shows shows;
                Seen(now, c1, moved, &shows);
                out.shown.push_back(shows);
            }
        }
    }
    return out;
}
} // namespace

int main() {
    // The camera from two draws: whatever way the world matrix is stored.
    for (int round = 0; round < 200; ++round) {
        const Double camera = Multiply(Projection(1.5f, 1.7f, 10, 100000, false),
                                       Double{{{1, 0, 0, Uniform(-5e3f, 5e3f)},
                                               {0, 1, 0, Uniform(-500, 500)},
                                               {0, 0, 1, Uniform(-5e3f, 5e3f)},
                                               {0, 0, 0, 1}}});
        const auto draw = [&](float* stored, bool rows, Double& world, Matrix& clip) {
            const float angle = Uniform(-3, 3), scale = Uniform(0.5f, 3);
            world = {{{std::cos(angle) * scale, 0, std::sin(angle) * scale, Uniform(-2e4f, 2e4f)},
                      {0, scale, 0, Uniform(-100, 2000)},
                      {-std::sin(angle) * scale, 0, std::cos(angle) * scale, Uniform(-2e4f, 2e4f)},
                      {0, 0, 0, 1}}};
            for (int r = 0; r < 4; ++r) {
                for (int c = 0; c < 4; ++c) {
                    world[r][c] = float(world[r][c]);
                    stored[rows ? r * 4 + c : c * 4 + r] = float(world[r][c]);
                }
            }
            clip = Single(Multiply(camera, world));
        };
        const bool rows = round & 1;
        float s1[16], s2[16];
        Double w1, w2, r1, r2, found;
        Matrix c1, c2;
        draw(s1, rows, w1, c1);
        draw(s2, rows, w2, c2);
        assert(World(s1, r1) && World(s2, r2));
        assert(Camera(c1, r1, found));
        assert(Matches(found, r2, c2));
        Double other = found;
        other[0][3] += 30; // another camera
        assert(!Matches(other, r2, c2));
        // A program that scales its vertices too: the same view, but no plain camera from it.
        assert(PlainCamera(camera));
        Double scaled = r1;
        for (int r = 0; r < 3; ++r) scaled[r][3] += 30;
        Double inverse, stands;
        assert(Invert(camera, inverse) && Stands(inverse, r1, c1, stands));
        assert(!Stands(inverse, r1, Single(Multiply(camera, scaled)), stands)); // shifted: another eye
        Double stretched = r1; // vertices stored as integers: stretch and shift before the world matrix
        Double unpack{{{0.01, 0, 0, 3}, {0, 0.02, 0, -1}, {0, 0, 0.01, 0}, {0, 0, 0, 1}}};
        stretched = Multiply(r1, unpack);
        assert(Stands(inverse, r1, Single(Multiply(camera, stretched)), stands));
        assert(std::fabs(stands[0][0] - stretched[0][0]) < 1e-4);
        // Another view: the same projection turned.
        const Double turned{{{std::cos(0.3), 0, std::sin(0.3), 0}, {0, 1, 0, 0},
                             {-std::sin(0.3), 0, std::cos(0.3), 0}, {0, 0, 0, 1}}};
        assert(!Stands(inverse, r1, Single(Multiply(Multiply(camera, turned), r1)), stands));
        Double squeezed;
        Double half = r1;
        for (int r = 0; r < 3; ++r) half[r][0] *= 0.5, half[r][1] *= 0.5, half[r][2] *= 0.5;
        assert(Camera(Single(Multiply(camera, half)), r1, squeezed) && !PlainCamera(squeezed));
    }

    const auto show = [](const char* name, const Tally& t) {
        std::printf("%-40s (by the view's cut %llu) %6llu boxes, hidden in the picture %6llu, said %6llu, wrong %3llu | kept: past %llu "
                    "near %llu margin %llu layer %llu shown %llu",
                    name, (unsigned long long)t.clipped, (unsigned long long)t.boxes, (unsigned long long)t.hidden_then,
                    (unsigned long long)t.said, (unsigned long long)t.wrong, (unsigned long long)t.why[1],
                    (unsigned long long)t.why[2], (unsigned long long)t.why[3], (unsigned long long)t.why[4],
                    (unsigned long long)t.why[5]);
        if (!t.shown.empty()) {
            // At 1920 x 1080 a pixel of this picture is six by six.
            int most = 0, wide = 0, high = 0;
            std::vector<int> all;
            for (const Shows& s : t.shown) {
                all.push_back(s.samples);
                if (s.samples > most) most = s.samples, wide = s.wide, high = s.high;
            }
            std::sort(all.begin(), all.end());
            std::printf(" | wrong ones show: median %d, most %d samples (%dx%d of 320x176)", all[all.size() / 2],
                        most, wide, high);
        }
        std::puts("");
    };
    const Tally still = Run(0, 0, 0, 300), turned = Run(0.25f, 0, 0, 300);
    const Tally walk = Run(0.05f, 30, 0, 600), layered = Run(0.05f, 30, 0.1f, 600);
    const Tally ahead = Run(0, 0, 0, 600, 0, 46), ahead_layered = Run(0, 0, 0.1f, 300, 0, 46);
    const Tally run = Run(0.1f, 150, 0, 300), people = Run(0, 0, 0, 300, 15);
    show("the same camera", still);
    show("turned up to 14 degrees", turned);
    show("moved up to 30", walk);
    show("moved up to 30, one layer asked", layered);
    show("straight ahead 46", ahead);
    show("straight ahead 46, one layer asked", ahead_layered);
    show("moved up to 150", run);
    show("people and things moved up to 15", people);
    // Turned, a slit narrower than a pixel can fall between the picture's samples; with a moved eye, a gap
    // that a nearer thing hid. Fewer than one in ten thousand of what is left out, except in long steps.
    assert(still.wrong == 0 && turned.wrong <= 4 && layered.wrong == 0 && ahead_layered.wrong == 0);
    assert(walk.wrong * 5000 <= walk.said && ahead.wrong * 5000 <= ahead.said);
    assert(still.said > still.hidden_then / 3 && ahead.said > ahead.hidden_then / 4);

    // The made case: a post before a wall with a slit the post hides. The picture shows post and wall; a step
    // aside shows the box through the slit.
    {
        std::vector<Triangle> s;
        Wall(s, -60, 60, -500, 500, 500, 500);      // post
        Wall(s, -3000, -10, -900, 900, 1000, 1000); // wall, left of the slit
        Wall(s, 10, 3000, -900, 900, 1000, 1000);   // and right of it
        const Double c0 = CameraAt({0, 0, 0}, 0), c1 = CameraAt({130, 0, 0}, 0);
        Pixels then, now;
        Draw(then, c0, s);
        Draw(now, c1, s);
        Lens lens;
        assert(LensOf(c0, TestView(), lens));
        const std::vector<float> blocks = Blocks(then);
        Pyramid pyramid;
        pyramid.Build(blocks.data(), TestView(), lens);
        const Box box{{-160, -30, 1990}, {-120, 30, 2010}};
        Since since;
        since.eye = 130;
        assert(!Seen(then, c0, box) && Seen(now, c1, box));
        const bool loose_says = Hidden(pyramid, TestView(), lens, c0, box.low, box.high, 0, since);
        since.layer = 0.1f;
        assert(!Hidden(pyramid, TestView(), lens, c0, box.low, box.high, 0, since));
        std::printf("made case (post before a slit): without the layer rule said %s, with it drawn\n",
                    loose_says ? "hidden (wrong)" : "drawn");
    }

    // The cost: 400 boxes on a 1920 x 1080 picture.
    View view;
    view.width = 1920, view.height = 1080;
    view.x_scale = 960, view.x_offset = 960, view.y_scale = -540, view.y_offset = 540;
    const Double c = CameraAt({0, 0, 0}, 0);
    Lens lens;
    assert(LensOf(c, view, lens));
    std::vector<float> depths(240 * 135 * 2, 0.99f);
    Pyramid pyramid;
    auto start = std::chrono::steady_clock::now();
    pyramid.Build(depths.data(), view, lens);
    const double build = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count();
    Since since;
    since.eye = 20, since.moving = 30;
    int said = 0;
    start = std::chrono::steady_clock::now();
    for (int i = 0; i < 400; ++i) {
        const float x = float(i % 40) * 50 - 1000, z = 3000 + i;
        said += Hidden(pyramid, view, lens, c, {x - 50, -50, z}, {x + 50, 50, z + 100}, 0.02f, since);
    }
    const double test = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count();
    std::printf("pyramid %.0f us, 400 boxes %.0f us, %d hidden\n", build, test, said);
    {
        const Matrix now = Single(c);
        std::array<float, 3> points[Most];
        int made = 0;
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < 400; ++i) {
            const float z = 3000 + float(i);
            made += InView(now, {z, -50, z}, {z + 3000, 50, z + 100}, 0.02f, points) > 0;
        }
        std::printf("400 boxes cut to the view: %.0f us (%d in view)\n",
                    std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count(), made);
    }
    {
        // What a remembered draw costs, and what it costs to work out where it stands.
        const Double cam = CameraAt({100, 200, -300}, 0.4);
        Double world{{{0.7, 0, 0.71, 4000}, {0, 1, 0, 30}, {-0.71, 0, 0.7, 9000}, {0, 0, 0, 1}}};
        const Matrix m = Single(Multiply(cam, world));
        Double inverse, stands;
        assert(Invert(cam, inverse));
        const int n = 200000;
        volatile bool sink = false;
        auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < n; ++i) {
            world[0][3] = 4000 + (i & 7);
            sink = Stands(inverse, world, m, stands);
        }
        auto t1 = std::chrono::steady_clock::now();
        world[0][3] = 4000;
        assert(Stands(inverse, world, m, stands));
        for (int i = 0; i < n; ++i) {
            stands[0][3] += (i & 1) ? 1e-9 : -1e-9;
            sink = Matches(cam, stands, m);
        }
        auto t2 = std::chrono::steady_clock::now();
        const auto each = [&](auto a, auto b) { return std::chrono::duration<double, std::nano>(b - a).count() / n; };
        std::printf("hidden cull: ok (where a draw stands: %.0f ns worked out, %.0f ns checked)\n", each(t0, t1),
                    each(t1, t2));
        (void)sink;
    }
}

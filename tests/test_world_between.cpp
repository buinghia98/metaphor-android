// SPDX-License-Identifier: GPL-2.0-or-later
// PORT-PAD3 upscale/world_between.h: a word drawn with the half-way matrix stands in the middle of its two real places.
//   g++ -std=c++20 -Igpu/shadps4 tests/test_world_between.cpp -o /tmp/wb && /tmp/wb
#undef NDEBUG
#include <algorithm>
#include <cassert>
#include <cstdio>
#include "video_core/renderer_vulkan/upscale/world_between.h"

using Vulkan::WorldBetween;
using Mat = WorldBetween::Mat;
using How = WorldBetween::How;
using D = std::array<double, 16>;
using P = std::array<double, 3>;

static D Mul(const D& a, const D& b) {
    D m{};
    for (int r = 0; r < 4; ++r) for (int c = 0; c < 4; ++c) for (int k = 0; k < 4; ++k) m[r * 4 + c] += a[r * 4 + k] * b[k * 4 + c];
    return m;
}
static Mat F(const D& a) {
    Mat m{};
    for (int i = 0; i < 16; ++i) m[i] = float(a[i]);
    return m;
}
/// The game's: near 20, far 400421, 37 degrees high, looking along z of a view turned by `yaw` about the hero, 700 behind.
static D ViewProjection(double yaw, P eye) {
    const double c = std::cos(yaw), s = std::sin(yaw), f = 1.0 / std::tan(18.5 * M_PI / 180), n = 20, far = 400421;
    const D turn{c, 0, -s, 0, 0, 1, 0, 0, s, 0, c, 0, 0, 0, 0, 1}, move{1, 0, 0, -eye[0], 0, 1, 0, -eye[1], 0, 0, 1, -eye[2], 0, 0, 0, 1};
    const D proj{f * 9 / 16, 0, 0, 0, 0, f, 0, 0, 0, 0, (far + n) / (far - n), -2 * far * n / (far - n), 0, 0, 1, 0};
    return Mul(proj, Mul(turn, move));
}
static D World(P at, double turn, double size) {
    const double c = std::cos(turn) * size, s = std::sin(turn) * size;
    return {c, 0, s, at[0], 0, size, 0, at[1], -s, 0, c, at[2], 0, 0, 0, 1};
}
static std::array<double, 2> Pixel(const Mat& m, P v) {
    double q[4];
    for (int r = 0; r < 4; ++r) q[r] = m[r * 4] * v[0] + m[r * 4 + 1] * v[1] + m[r * 4 + 2] * v[2] + m[r * 4 + 3];
    return {960 + 960 * q[0] / q[3], 540 - 540 * q[1] / q[3]};
}
static P Eye(P hero, double yaw) {
    return {hero[0] - 700 * std::sin(yaw), hero[1] + 60, hero[2] - 700 * std::cos(yaw)};
}

int main() {
    double worst = 0, farthest = 0, bubble_far = 0;
    const P corners[]{{-.3, -.1, 0}, {.3, -.1, 0}, {.3, .1, 0}, {-.3, .1, 0}, {0, 0, 0}};
    const auto check = [&](const Mat& before, const Mat& now, const Mat& between) {
        double most = 0;
        for (const auto& v : corners) {
            const auto a = Pixel(before, v), b = Pixel(now, v), m = Pixel(between, v);
            for (int i = 0; i < 2; ++i) worst = std::max(worst, std::abs(m[i] - (a[i] + b[i]) / 2)), most = std::max(most, std::abs(a[i] - b[i]));
        }
        return most;
    };
    for (const double degrees : {0.0, 0.3, 1.5, 4.0}) { // a frame
        WorldBetween places;
        struct Word { P at; double turn, size; uint64_t vs, ps; uint32_t count; };
        std::vector<Mat> last;
        for (int frame = 0; frame < 12; ++frame) {
            const double yaw = 0.2 + frame * degrees * M_PI / 180;
            const P hero{-24500.0 + 12 * frame, 120, 34266.0 + 9 * frame};
            const D camera = ViewProjection(yaw, Eye(hero, yaw));
            // Two equal words 60 apart whose order changes, both of them climbing; one far off; the bubble at the hero,
            // turned to the camera, two parts with their order changing.
            std::vector<Word> words{{{hero[0] + 900, 300.0 + 3 * frame, hero[2] + 2900}, 0.2, 325, 0x25a46004, 0x76b48a08, 708},
                                    {{hero[0] + 960, 300.0 + 3 * frame, hero[2] + 2900}, 0.2, 325, 0x25a46004, 0x76b48a08, 708},
                                    {{-20408, 348, 39889}, 1.2, 300, 0x25a46004, 0xaef547b4, 4842},
                                    {{hero[0] + 15, hero[1] + 61, hero[2]}, yaw, 46, 0xfc529abd, 0xdc748f07, 9312},
                                    {{hero[0] + 15, hero[1] + 61, hero[2]}, yaw, 46, 0xfc529abd, 0xdc748f07, 3450}};
            std::vector<Mat> now(words.size());
            std::vector<size_t> order{0, 1, 2, 3, 4};
            if (frame & 1) std::swap(order[0], order[1]), std::swap(order[3], order[4]);
            places.NextFrame();
            for (const size_t i : order) {
                const auto& w = words[i];
                const D world = World(w.at, w.turn, w.size);
                now[i] = F(Mul(camera, world));
                const auto placed = places.Place(w.vs, w.ps, w.count, F(world), now[i]);
                if (frame == 0) {
                    assert(placed.how == How::Stays && placed.clip == now[i]);
                    continue;
                }
                assert(placed.how == How::Own);
                const double moved = check(last[i], now[i], placed.clip);
                (i >= 3 ? bubble_far : farthest) = std::max(i >= 3 ? bubble_far : farthest, moved);
            }
            last = now;
        }
    }
    std::printf("own places: off the middle by at most %.3f pixels; words went up to %.0f a frame, the bubble %.0f\n", worst, farthest, bubble_far);
    assert(worst < 0.75 && farthest > 60);

    { // a word that was not there: by the camera; nothing there at all: as it is
        worst = 0;
        WorldBetween places;
        const P hero{-24500, 120, 34266};
        const D a = ViewProjection(0.2, Eye(hero, 0.2)), b = ViewProjection(0.23, Eye(hero, 0.23));
        const D old = World({-23600, 300, 37166}, 0.2, 325), fresh = World({-24000, 350, 38800}, 1.1, 280);
        assert(places.Place(0x25a46004, 1, 708, F(old), F(Mul(a, old))).how == How::Stays);
        places.NextFrame();
        const auto placed = places.Place(0x25a46004, 1, 1020, F(fresh), F(Mul(b, fresh)));
        assert(placed.how == How::Camera);
        check(F(Mul(a, fresh)), F(Mul(b, fresh)), placed.clip);
        std::printf("by the camera: off by at most %.3f pixels\n", worst);
        assert(worst < 0.25);
        places.NextFrame();
        places.NextFrame(); // a frame without words
        assert(places.Place(0x25a46004, 1, 1020, F(fresh), F(Mul(b, fresh))).how == How::Stays);
    }
    { // an equal one far off is not this one; a cut leaves the word where it is; behind the camera too
        WorldBetween places;
        const P hero{0, 0, 0};
        const D a = ViewProjection(0, Eye(hero, 0)), cut = ViewProjection(0.6, Eye(hero, 0.6));
        const D one = World({0, 100, 2000}, 0, 300), other = World({400, 100, 2000}, 0, 300);
        places.Place(0x25a46004, 1, 708, F(one), F(Mul(a, one)));
        places.NextFrame();
        assert(places.Place(0x25a46004, 1, 708, F(other), F(Mul(a, other))).how == How::Camera);
        places.NextFrame();
        const auto placed = places.Place(0x25a46004, 1, 708, F(other), F(Mul(cut, other)));
        assert(placed.how == How::Stays && placed.clip == F(Mul(cut, other)));
        const D behind = World({0, 100, -3000}, 0, 300);
        assert(places.Place(0x25a46004, 1, 5, F(behind), F(Mul(a, behind))).how == How::Stays);
    }
    { // standing still: the very same matrix
        WorldBetween places;
        const D w = World({0, 100, 2000}, 0.3, 300), a = ViewProjection(0.1, Eye({0, 0, 0}, 0.1));
        places.Place(0xfc529abd, 1, 5, F(w), F(Mul(a, w)));
        places.NextFrame();
        assert(places.Place(0xfc529abd, 1, 5, F(w), F(Mul(a, w))).clip == F(Mul(a, w)));
    }
    std::puts("world between: ok");
}

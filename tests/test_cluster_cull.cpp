// BB_CLUSTER_CULL's proof and ranges (vk_cluster_math.h), and the page watching the meshes share
// (vk_page_watch.h), on the host:
//   c++ -std=c++20 -O2 -Igpu/shadps4 tests/test_cluster_cull.cpp -o out/test_cluster_cull && out/test_cluster_cull
#include <chrono>
#include <cstdio>
#include <map>
#include <random>
#include <vector>

#include "video_core/renderer_vulkan/vk_cluster_math.h"
#include "video_core/renderer_vulkan/vk_page_watch.h"

using namespace BbCluster;
using Point = std::array<float, 3>;

static int failed = 0;
#define CHECK(x) ((x) ? 0 : (++failed, std::printf("line %d: %s\n", __LINE__, #x)))

/// Whether all three points lie outside one and the same plane, in double precision.
static bool TrulyOutside(const BbGeom::Matrix& m, const Point* p, bool depth_clip, bool minus_w) {
    unsigned all = 63;
    for (int i = 0; i < 3; ++i) {
        double c[4];
        for (int row = 0; row < 4; ++row) {
            c[row] = double(m[row][0]) * p[i][0] + double(m[row][1]) * p[i][1] +
                     double(m[row][2]) * p[i][2] + double(m[row][3]);
        }
        unsigned bits = (c[0] > c[3]) | (c[0] < -c[3]) << 1 | (c[1] > c[3]) << 2 |
                        (c[1] < -c[3]) << 3;
        if (depth_clip) bits |= (c[2] > c[3]) << 4 | (c[2] < (minus_w ? -c[3] : 0.0)) << 5;
        all &= bits;
    }
    return all != 0;
}

/// A terrain of n x n cells in rows, as a game's pieces are listed.
static void Terrain(int n, float cell, std::vector<Point>& points, std::vector<uint16_t>& indices) {
    for (int y = 0; y <= n; ++y) {
        for (int x = 0; x <= n; ++x) {
            points.push_back({cell * x, 300 * std::sin(x * 0.07f) * std::cos(y * 0.05f), cell * y});
        }
    }
    for (int y = 0; y < n; ++y) {
        for (int x = 0; x < n; ++x) {
            const int a = y * (n + 1) + x, b = a + 1, c = a + n + 1, d = c + 1;
            for (const int i : {a, b, d, a, d, c}) indices.push_back(uint16_t(i));
        }
    }
}

int main() {
    std::vector<Point> points;
    std::vector<uint16_t> indices;
    Terrain(245, 100.0f, points, indices); // 360,150 indices, 245 m wide
    const Runs runs = Build(points, indices, 128);
    CHECK(runs.indices == indices.size() && runs.count == (indices.size() + 383) / 384);

    // Exactness: random matrices (perspective with w of both signs, and orthographic): every
    // triangle not drawn lies outside one plane.
    std::mt19937 random{7};
    std::uniform_real_distribution<float> unit{-1, 1};
    std::vector<uint8_t> visible;
    std::vector<Range> ranges;
    double culled = 0, tested = 0;
    for (int trial = 0; trial < 400; ++trial) {
        const bool perspective = trial & 1, depth_clip = trial & 2, minus_w = trial & 4;
        const Point eye{12000 + 14000 * unit(random), 500 + 2000 * unit(random),
                        12000 + 14000 * unit(random)};
        const float yaw = 3.14159f * unit(random), pitch = 0.6f * unit(random);
        const Point right{std::cos(yaw), 0, -std::sin(yaw)};
        const Point forward{std::sin(yaw) * std::cos(pitch), std::sin(pitch),
                            std::cos(yaw) * std::cos(pitch)};
        const Point up{right[1] * forward[2] - right[2] * forward[1],
                       right[2] * forward[0] - right[0] * forward[2],
                       right[0] * forward[1] - right[1] * forward[0]};
        const auto along = [&](const Point& axis, float scale, float shift) {
            return std::array<float, 4>{
                axis[0] * scale, axis[1] * scale, axis[2] * scale,
                -(axis[0] * eye[0] + axis[1] * eye[1] + axis[2] * eye[2]) * scale + shift};
        };
        BbGeom::Matrix m{};
        if (perspective) {
            m = {along(right, 1.3f, 0), along(up, 2.3f, 0), along(forward, 1.0f, -10),
                 along(forward, 1, 0)};
        } else {
            m = {along(right, 1 / 4000.0f, 0), along(up, 1 / 4000.0f, 0),
                 along(forward, 1 / 20000.0f, 0), std::array<float, 4>{0, 0, 0, 1}};
        }
        Test(runs, MakePlanes(m, depth_clip, minus_w), visible);
        const uint32_t outside = Merge(runs, visible, 1, ranges);
        uint32_t next = 0, drawn = 0;
        std::vector<uint8_t> in(indices.size() / 3, 0);
        for (const Range& range : ranges) {
            CHECK(range.first >= next && range.count % 3 == 0 &&
                  range.first + range.count <= indices.size()); // in order, apart, in the list
            next = range.first + range.count;
            drawn += range.count;
            std::fill(in.begin() + range.first / 3, in.begin() + next / 3, 1);
        }
        for (size_t t = 0; t < in.size(); ++t) {
            if (in[t]) continue;
            const Point p[3] = {points[indices[3 * t]], points[indices[3 * t + 1]],
                                points[indices[3 * t + 2]]};
            if (!TrulyOutside(m, p, depth_clip, minus_w)) {
                CHECK(false);
                break;
            }
        }
        CHECK(drawn + outside >= indices.size());
        culled += indices.size() - drawn;
        tested += indices.size();
        if (failed) break;
    }
    CHECK(culled > 0.2 * tested);

    // Merging: a gap of one run is drawn along, a longer one is not.
    Runs eight;
    eight.count = 8;
    eight.each = 6;
    eight.indices = 45; // the last run is short
    const uint8_t some[8] = {1, 0, 1, 0, 0, 1, 1, 1};
    CHECK(Merge(eight, some, 1, ranges) == 18);
    CHECK(ranges.size() == 2 && ranges[0].first == 0 && ranges[0].count == 18 &&
          ranges[1].first == 30 && ranges[1].count == 15);
    CHECK(Merge(eight, some, 0, ranges) == 18 && ranges.size() == 3);
    const uint8_t none[8] = {};
    CHECK(Merge(eight, none, 1, ranges) == 45 && ranges.empty());

    // Hostile input (a mesh or constants read while being replaced): whatever the points, the
    // indices and the matrix hold, the ranges are inside the list, not empty, in order and
    // apart: they cannot make a draw read past its index buffer.
    {
        std::mt19937 rng{11};
        const float odd[] = {0.0f, -0.0f, 1.0f, -1.0f, INFINITY, -INFINITY, NAN, 3e38f, -3e38f,
                             1e-42f, 7.0f};
        const auto any = [&] { return odd[rng() % std::size(odd)]; };
        std::vector<uint8_t> seen;
        std::vector<Range> out;
        for (int trial = 0; trial < 20000; ++trial) {
            std::vector<std::array<float, 3>> points(3 + rng() % 40);
            for (auto& p : points) p = {any(), any(), any()};
            std::vector<uint16_t> list(3 * (1 + rng() % 600));
            for (auto& index : list) index = uint16_t(rng() % points.size());
            const Runs built = Build(points, list, 1 + rng() % 64);
            BbGeom::Matrix m{};
            for (auto& column : m) column = {any(), any(), any(), any()};
            Test(built, MakePlanes(m, trial & 1, trial & 2), seen);
            const uint32_t outside = Merge(built, seen, rng() % 5 ? rng() % 4096 / built.each : 0, out);
            size_t next = 0, drawn = 0;
            for (const Range& range : out) {
                CHECK(range.count > 0 && range.count % 3 == 0 && range.first % 3 == 0 &&
                      range.first >= next && size_t(range.first) + range.count <= list.size());
                next = size_t(range.first) + range.count;
                drawn += range.count;
            }
            CHECK(drawn + outside >= list.size() && drawn <= list.size());
        }
    }

    // Watching: a page shared by two meshes is protected once and let go with the second; a
    // write is seen by the meshes whose ranges it touches.
    BbPageWatch::Pages pages;
    std::map<uint64_t, int> protect;
    const auto say = [&](uint64_t page, bool on) { protect[page] += on ? 1 : -1; };
    const BbPageWatch::Range first[] = {{0x10000, 0x2000}}, second[] = {{0x11000, 0x2000}};
    pages.Watch(first, true, say);
    pages.Watch(second, true, say);
    CHECK(protect[0x10000] == 1 && protect[0x11000] == 1 && protect[0x12000] == 1);
    CHECK(pages.Watched(0x11800, 4) && !pages.Watched(0x13000, 4));
    CHECK(BbPageWatch::Touches(first, 0x11000, 1) && !BbPageWatch::Touches(first, 0x12000, 8));
    pages.Watch(first, false, say);
    CHECK(protect[0x10000] == 0 && protect[0x11000] == 1);
    pages.Watch(second, false, say);
    CHECK(protect[0x11000] == 0 && protect[0x12000] == 0 && pages.Size() == 0);

    // BB_CLUSTER_SORT: the same triangles, each run compact; what is measured is what counts:
    // the share left out and the ranges with the gaps the device pays for (1024 triangles), and
    // the vertex reuse (ACMR: vertices worked out per triangle with a cache of the last 16/32).
    const auto acmr = [](const std::vector<uint16_t>& list, size_t size) {
        std::vector<int> fifo(size, -1);
        size_t at = 0, misses = 0;
        for (const uint16_t i : list) {
            if (std::find(fifo.begin(), fifo.end(), int(i)) == fifo.end()) {
                fifo[at++ % size] = i;
                ++misses;
            }
        }
        return double(misses) / double(list.size() / 3);
    };
    // As the game's pieces lie: patches of 8 x 8 cells in no particular order, each in rows.
    std::vector<uint16_t> patches;
    {
        std::vector<int> order;
        for (int i = 0; i < 30 * 30; ++i) order.push_back(i);
        std::shuffle(order.begin(), order.end(), random);
        for (const int patch : order) {
            const int px = patch % 30 * 8, py = patch / 30 * 8;
            for (int y = py; y < py + 8; ++y) {
                for (int x = px; x < px + 8; ++x) {
                    const int a = y * 246 + x, b = a + 1, c = a + 246, d = c + 1;
                    for (const int i : {a, b, d, a, d, c}) patches.push_back(uint16_t(i));
                }
            }
        }
    }
    for (const auto& [name, list] :
         {std::pair{"rows", &indices}, std::pair{"patches", &patches}}) {
        const std::vector<uint16_t> sorted = Sort(points, *list, 128);
        // The same triangles with their corners as they were.
        const auto triangles = [](const std::vector<uint16_t>& l) {
            std::vector<std::array<uint16_t, 3>> out;
            for (size_t t = 0; t < l.size(); t += 3) out.push_back({l[t], l[t + 1], l[t + 2]});
            std::sort(out.begin(), out.end());
            return out;
        };
        CHECK(sorted.size() == list->size() && triangles(sorted) == triangles(*list));
        for (const auto& [label, used] :
             {std::pair{"as listed", static_cast<const std::vector<uint16_t>*>(list)},
              std::pair{"sorted   ", &sorted}}) {
            const Runs r = Build(points, *used, 128);
            std::mt19937 views{11};
            double outside = 0, left = 0, count = 0;
            const int trials = 200;
            for (int trial = 0; trial < trials; ++trial) {
                const float x = 12000 + 9000 * unit(views), z = 12000 + 9000 * unit(views);
                const float yaw = 3.14159f * unit(views);
                const float cs = std::cos(yaw), sn = std::sin(yaw);
                const auto row = [&](float ax, float ay, float az, float shift) {
                    return std::array<float, 4>{ax, ay, az, -(ax * x + ay * 800 + az * z) + shift};
                };
                const BbGeom::Matrix m{row(1.3f * cs, 0, -1.3f * sn, 0), row(0, 2.3f, 0, 0),
                                       row(sn, 0, cs, -10), row(sn, 0, cs, 0)};
                Test(r, MakePlanes(m, true, false), visible);
                outside += Merge(r, visible, 1024 / 128, ranges);
                double drawn = 0;
                for (const auto& range : ranges) drawn += range.count;
                left += list->size() - drawn;
                count += ranges.size();
            }
            const double all = double(list->size()) * trials;
            std::printf("%-8s %s: %.1f%% outside, %.1f%% left out, %.1f ranges, ACMR %.3f/%.3f\n",
                        name, label, 100 * outside / all, 100 * left / all, count / trials,
                        acmr(*used, 16), acmr(*used, 32));
        }
        CHECK(acmr(sorted, 16) <= acmr(*list, 16) * 1.05);
        // (An 8 x 8 patch in rows is as good as a list gets for 32: the cut runs are not.)
        CHECK(acmr(sorted, 32) <= acmr(*list, 32) * 1.2);
    }
    // Two faces of one place (a leaf and its back) keep their order.
    {
        const std::vector<Point> p{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {9, 9, 9}, {10, 9, 9}, {9, 10, 9}};
        const std::vector<uint16_t> list{3, 4, 5, 0, 1, 2, 0, 2, 1, 3, 5, 4};
        const auto sorted = Sort(p, list, 1);
        CHECK((sorted == std::vector<uint16_t>{0, 1, 2, 0, 2, 1, 3, 4, 5, 3, 5, 4}));
    }

    // BB_CLUSTER_CONE: n . (h + g p) is the determinant of clip x, y, w, and a run said to be
    // turned away has no triangle turned the other way.
    {
        std::vector<Point> ball;
        std::vector<uint16_t> list;
        const int n = 64;
        for (int y = 0; y <= n; ++y) {
            for (int x = 0; x <= n; ++x) {
                const float a = 6.2831853f * x / n, b = 3.1415926f * y / n;
                ball.push_back({100 * std::sin(b) * std::cos(a), 100 * std::cos(b),
                                100 * std::sin(b) * std::sin(a)});
            }
        }
        for (int y = 0; y < n; ++y) {
            for (int x = 0; x < n; ++x) {
                const int a = y * (n + 1) + x, b = a + 1, c = a + n + 1, d = c + 1;
                for (const int i : {a, b, d, a, d, c}) list.push_back(uint16_t(i));
            }
        }
        list = Sort(ball, list, 32);
        const Runs r = Build(ball, list, 32);
        const auto cones = Cones(ball, list, r.each);
        const auto det = [](const BbGeom::Matrix& m, const Point* p) {
            double c[3][3];
            for (int i = 0; i < 3; ++i) {
                int k = 0;
                for (const int row : {0, 1, 3}) {
                    c[i][k++] = double(m[row][0]) * p[i][0] + double(m[row][1]) * p[i][1] +
                                double(m[row][2]) * p[i][2] + double(m[row][3]);
                }
            }
            return c[0][0] * (c[1][1] * c[2][2] - c[1][2] * c[2][1]) -
                   c[0][1] * (c[1][0] * c[2][2] - c[1][2] * c[2][0]) +
                   c[0][2] * (c[1][0] * c[2][1] - c[1][1] * c[2][0]);
        };
        size_t away = 0, seen = 0;
        for (int trial = 0; trial < 200; ++trial) {
            BbGeom::Matrix m{};
            for (auto& row : m) {
                for (auto& v : row) v = unit(random);
            }
            m[3][3] += 400; // the eye far from the ball
            const float culled = trial & 1 ? 1.0f : -1.0f;
            const Eye eye = EyeOf(m);
            for (size_t t = 0; t < list.size(); t += 3) {
                const Point p[3] = {ball[list[t]], ball[list[t + 1]], ball[list[t + 2]]};
                Point u, v;
                for (int k = 0; k < 3; ++k) u[k] = p[1][k] - p[0][k], v[k] = p[2][k] - p[0][k];
                const double nx = double(u[1]) * v[2] - double(u[2]) * v[1],
                             ny = double(u[2]) * v[0] - double(u[0]) * v[2],
                             nz = double(u[0]) * v[1] - double(u[1]) * v[0];
                const double said = nx * (eye.h[0] + eye.g * p[0][0]) +
                                    ny * (eye.h[1] + eye.g * p[0][1]) +
                                    nz * (eye.h[2] + eye.g * p[0][2]);
                const double real = det(m, p);
                CHECK(std::fabs(said - real) <= 1e-3 * (std::fabs(real) + 1));
                const bool turned = TurnedAway(cones[t / r.each], r, uint32_t(t / r.each), eye, culled);
                if (turned && culled * real < -1e-3) {
                    std::printf("turned %g at triangle %zu\n", culled * real, t / 3);
                    CHECK(false);
                    break;
                }
                away += turned;
                ++seen;
            }
            if (failed) break;
        }
        CHECK(away > seen / 8);
        std::printf("cones: %.0f%% of a ball's triangles known to face away\n", 100.0 * away / seen);
    }

    // What it costs, by run size: a view from above the middle, looking along the ground.
    for (const uint32_t each : {64u, 128u, 256u}) {
        const Runs sized = Build(points, indices, each);
        BbGeom::Matrix m{};
        m = {std::array<float, 4>{1.3f, 0, 0, -1.3f * 12000}, {0, 2.3f, 0, -2.3f * 800},
             {0, 0, 1, -12000 - 10}, {0, 0, 1, -12000}};
        const auto start = std::chrono::steady_clock::now();
        uint32_t outside = 0;
        for (int i = 0; i < 2000; ++i) {
            m[0][3] = -1.3f * (12000 + i % 7);
            Test(sized, MakePlanes(m, true, false), visible);
            outside = Merge(sized, visible, 1, ranges);
        }
        const double us = std::chrono::duration<double, std::micro>(
                              std::chrono::steady_clock::now() - start)
                              .count() /
                          2000;
        const auto built = std::chrono::steady_clock::now();
        const Runs again = Build(points, indices, each);
        const double build_ms =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - built)
                .count();
        std::printf("runs of %u triangles: %u runs, %.1f%% outside, %zu ranges, test %.1f us, "
                    "boxes %.2f ms\n",
                    each, again.count, 100.0 * outside / indices.size(), ranges.size(), us,
                    build_ms);
    }
    std::printf("cluster cull: %s (%.0f%% left out over the random views)\n",
                failed ? "FAILED" : "ok", 100 * culled / tested);
    return failed != 0;
}

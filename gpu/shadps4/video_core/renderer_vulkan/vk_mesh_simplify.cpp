// SPDX-License-Identifier: GPL-2.0-or-later
#include <algorithm>
#include <cmath>
#include <cstring>
#include <queue>
#include <unordered_map>

#include "video_core/renderer_vulkan/vk_mesh_simplify.h"

namespace BbMeshLod {
namespace {

using u32 = uint32_t;

constexpr double Border = 4.0;  ///< borders weigh this many times more than the surface
constexpr float Turn = 0.25f;   ///< a triangle may not turn further than this (cosine)
constexpr u32 Least = 4;        ///< a piece keeps this many of its triangles (or all it has)

Position Sub(const Position& a, const Position& b) {
    return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}
float Dot(const Position& a, const Position& b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
Position Cross(const Position& a, const Position& b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
/// A triangle's way out and its area.
std::pair<Position, float> Face(const Position& a, const Position& b, const Position& c) {
    const Position n = Cross(Sub(b, a), Sub(c, a));
    const float length = std::sqrt(Dot(n, n));
    if (!(length > 0.0f)) {
        return {{0, 0, 0}, 0.0f};
    }
    return {{n[0] / length, n[1] / length, n[2] / length}, length / 2.0f};
}

/// The squared distance from p to the triangle abc (Ericson, Real-Time Collision Detection 5.1.5).
float Distance2(const Position& p, const Position& a, const Position& b, const Position& c) {
    const auto at = [&](float v, float w) {
        const Position q{a[0] + (b[0] - a[0]) * v + (c[0] - a[0]) * w,
                         a[1] + (b[1] - a[1]) * v + (c[1] - a[1]) * w,
                         a[2] + (b[2] - a[2]) * v + (c[2] - a[2]) * w};
        const Position d = Sub(p, q);
        return Dot(d, d);
    };
    const Position ab = Sub(b, a), ac = Sub(c, a), ap = Sub(p, a);
    const float d1 = Dot(ab, ap), d2 = Dot(ac, ap);
    if (d1 <= 0 && d2 <= 0) return at(0, 0);
    const Position bp = Sub(p, b);
    const float d3 = Dot(ab, bp), d4 = Dot(ac, bp);
    if (d3 >= 0 && d4 <= d3) return at(1, 0);
    const float vc = d1 * d4 - d3 * d2;
    if (vc <= 0 && d1 >= 0 && d3 <= 0) return at(d1 / (d1 - d3), 0);
    const Position cp = Sub(p, c);
    const float d5 = Dot(ab, cp), d6 = Dot(ac, cp);
    if (d6 >= 0 && d5 <= d6) return at(0, 1);
    const float vb = d5 * d2 - d1 * d6;
    if (vb <= 0 && d2 >= 0 && d6 <= 0) return at(0, d2 / (d2 - d6));
    const float va = d3 * d6 - d5 * d4;
    if (va <= 0 && d4 - d3 >= 0 && d5 - d6 >= 0) {
        const float w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
        return at(1 - w, w);
    }
    const float sum = va + vb + vc;
    return at(vb / sum, vc / sum);
}

/// The sum of squared distances to planes, weighted, and the weights.
struct Quadric {
    std::array<double, 10> q{};
    double weight = 0;

    static Quadric Plane(const Position& n, const Position& at, double weight) {
        const double a = n[0], b = n[1], c = n[2];
        const double d = -(a * at[0] + b * at[1] + c * at[2]);
        Quadric out{{a * a, a * b, a * c, a * d, b * b, b * c, b * d, c * c, c * d, d * d}, weight};
        for (double& v : out.q) v *= weight;
        return out;
    }
    void Add(const Quadric& o) {
        for (int i = 0; i < 10; ++i) q[i] += o.q[i];
        weight += o.weight;
    }
    double Error(const Quadric& o, const Position& at) const {
        const double x = at[0], y = at[1], z = at[2];
        std::array<double, 10> s;
        for (int i = 0; i < 10; ++i) s[i] = q[i] + o.q[i];
        const double v = s[0] * x * x + 2 * s[1] * x * y + 2 * s[2] * x * z + 2 * s[3] * x +
                         s[4] * y * y + 2 * s[5] * y * z + 2 * s[6] * y + s[7] * z * z +
                         2 * s[8] * z + s[9];
        return std::max(v, 0.0) / std::max(weight + o.weight, 1e-12);
    }
};

/// Place `from` goes to place `to`, if both are still as they were.
struct Pull {
    double error;
    u32 from, to, seen_from, seen_to;
    bool operator<(const Pull& o) const { // the smallest error first out of the queue
        return error != o.error ? error > o.error
                                : std::pair{from, to} > std::pair{o.from, o.to};
    }
};

struct Mesh {
    std::vector<Position> at;      ///< where each place is
    std::vector<u32> place;        ///< of each point
    std::vector<std::array<u32, 3>> triangles; ///< by points; a dead one has a place twice
    std::vector<std::vector<u32>> around;      ///< the triangles of each place
    std::vector<Quadric> quadrics;
    std::vector<u32> changed, piece, left, into; ///< into: where a pulled place went

    Mesh(std::span<const Position> points, std::span<const uint16_t> indices,
         std::span<const uint64_t> look) {
        struct Hash {
            size_t operator()(const std::array<u32, 3>& k) const {
                return (size_t(k[0]) * 73856093u) ^ (size_t(k[1]) * 19349663u) ^
                       (size_t(k[2]) * 83492791u);
            }
        };
        std::unordered_map<std::array<u32, 3>, u32, Hash> places;
        // The point that stands for all of one place and look.
        struct Both {
            size_t operator()(const std::pair<u32, uint64_t>& k) const {
                return size_t(k.second * 0x9E3779B97F4A7C15ull ^ k.first);
            }
        };
        std::unordered_map<std::pair<u32, uint64_t>, u32, Both> looks;
        std::vector<u32> alike;
        place.reserve(points.size());
        for (u32 i = 0; i < points.size(); ++i) {
            std::array<u32, 3> bits;
            std::memcpy(bits.data(), points[i].data(), sizeof(bits));
            const auto [it, is_new] = places.try_emplace(bits, u32(at.size()));
            if (is_new) {
                at.push_back(points[i]);
            }
            place.push_back(it->second);
            const uint64_t seen = i < look.size() ? look[i] : 0;
            alike.push_back(looks.try_emplace({it->second, seen}, i).first->second);
        }
        around.resize(at.size());
        quadrics.resize(at.size());
        changed.assign(at.size(), 0);
        into.resize(at.size());
        for (u32 i = 0; i < at.size(); ++i) into[i] = i;
        for (size_t t = 0; t + 2 < indices.size(); t += 3) {
            if (indices[t] >= points.size() || indices[t + 1] >= points.size() ||
                indices[t + 2] >= points.size()) {
                continue;
            }
            const std::array<u32, 3> corner{alike[indices[t]], alike[indices[t + 1]],
                                            alike[indices[t + 2]]};
            const auto p = Places(corner);
            if (p[0] != p[1] && p[1] != p[2] && p[2] != p[0]) {
                for (const u32 q : p) around[q].push_back(u32(triangles.size()));
                triangles.push_back(corner);
            }
        }
        Measure();
        Join();
    }

    std::array<u32, 3> Places(const std::array<u32, 3>& t) const {
        return {place[t[0]], place[t[1]], place[t[2]]};
    }
    bool Alive(u32 i) const {
        const auto p = Places(triangles[i]);
        return p[0] != p[1] && p[1] != p[2] && p[2] != p[0];
    }

    static uint64_t Edge(u32 a, u32 b) {
        return uint64_t(std::min(a, b)) << 32 | std::max(a, b);
    }

    /// The planes of the triangles, and upright ones along the borders.
    void Measure() {
        std::unordered_map<uint64_t, u32> edges;
        for (const auto& t : triangles) {
            const auto p = Places(t);
            for (int k = 0; k < 3; ++k) ++edges[Edge(p[k], p[(k + 1) % 3])];
        }
        for (const auto& t : triangles) {
            const auto p = Places(t);
            const auto [n, area] = Face(at[p[0]], at[p[1]], at[p[2]]);
            const Quadric q = Quadric::Plane(n, at[p[0]], area);
            for (const u32 v : p) quadrics[v].Add(q);
            for (int k = 0; k < 3; ++k) {
                const u32 a = p[k], b = p[(k + 1) % 3];
                if (edges[Edge(a, b)] != 1) continue;
                const Position along = Sub(at[b], at[a]);
                Position up = Cross(along, n);
                const float length = std::sqrt(Dot(up, up));
                if (length > 0) up = {up[0] / length, up[1] / length, up[2] / length};
                const Quadric wall = Quadric::Plane(up, at[a], Border * Dot(along, along));
                quadrics[a].Add(wall);
                quadrics[b].Add(wall);
            }
        }
    }

    /// The pieces (places joined by triangles) and their triangle counts.
    void Join() {
        std::vector<u32> root(at.size());
        for (u32 i = 0; i < root.size(); ++i) root[i] = i;
        const auto find = [&](u32 i) {
            while (root[i] != i) i = root[i] = root[root[i]];
            return i;
        };
        for (const auto& t : triangles) {
            const auto p = Places(t);
            for (const u32 other : {p[1], p[2]}) {
                const u32 x = find(p[0]), y = find(other);
                root[x] = y;
            }
        }
        piece.resize(at.size());
        for (u32 i = 0; i < at.size(); ++i) piece[i] = find(i);
        left.assign(at.size(), 0);
        for (const auto& t : triangles) ++left[piece[place[t[0]]]];
    }

    /// The places that share a triangle with p, and how many triangles each.
    std::vector<std::pair<u32, u32>> Beside(u32 p) const {
        std::vector<std::pair<u32, u32>> out;
        for (const u32 i : around[p]) {
            if (!Alive(i)) continue;
            for (const u32 q : Places(triangles[i])) {
                if (q == p) continue;
                const auto it = std::ranges::find(out, q, &std::pair<u32, u32>::first);
                if (it == out.end()) out.emplace_back(q, 1);
                else ++it->second;
            }
        }
        return out;
    }

    Pull MakePull(u32 from, u32 to) const {
        return {quadrics[from].Error(quadrics[to], at[to]), from, to, changed[from], changed[to]};
    }

    /// Which point of `to` each point of `from` becomes; false if the pull would pull a border
    /// inwards, fold a triangle over or tear the surface.
    bool Way(u32 from, u32 to, std::vector<std::pair<u32, u32>>& way) const {
        const auto beside = Beside(from);
        u32 shared = 0;
        bool border = false;
        for (const auto& [q, n] : beside) {
            border |= n == 1;
            if (q == to) shared = n;
        }
        if (border && shared != 1) return false;
        way.clear();
        std::vector<std::pair<u32, u32>> others; // (the triangle's point at from, the triangle)
        for (const u32 i : around[from]) {
            if (!Alive(i)) continue;
            const auto& t = triangles[i];
            const auto p = Places(t);
            const int mine = p[0] == from ? 0 : p[1] == from ? 1 : p[2] == from ? 2 : -1;
            if (mine < 0) return false;
            const int there = p[0] == to ? 0 : p[1] == to ? 1 : p[2] == to ? 2 : -1;
            if (there >= 0) way.emplace_back(t[mine], t[there]);
            else others.emplace_back(t[mine], i);
        }
        for (const auto& [mine, i] : others) {
            if (std::ranges::find(way, mine, &std::pair<u32, u32>::first) == way.end()) {
                return false;
            }
            const auto p = Places(triangles[i]);
            std::array<Position, 3> before, after;
            for (int k = 0; k < 3; ++k) {
                before[k] = at[p[k]];
                after[k] = at[p[k] == from ? to : p[k]];
            }
            const auto [n, unused] = Face(before[0], before[1], before[2]);
            const auto [m, area] = Face(after[0], after[1], after[2]);
            if (area <= 0 || Dot(n, m) < Turn) return false;
        }
        return true;
    }

    void Run(float limit) {
        const double limit2 = double(limit) * limit;
        std::priority_queue<Pull> heap;
        for (u32 p = 0; p < at.size(); ++p) {
            for (const auto& [q, n] : Beside(p)) heap.push(MakePull(p, q));
        }
        std::vector<std::pair<u32, u32>> way;
        while (!heap.empty()) {
            const Pull pull = heap.top();
            heap.pop();
            if (pull.error > limit2) break;
            const u32 from = pull.from, to = pull.to;
            if (pull.seen_from != changed[from] || pull.seen_to != changed[to]) continue;
            u32 gone = 0;
            for (const auto& [q, n] : Beside(from)) {
                if (q == to) gone = n;
            }
            if (left[piece[from]] < gone + Least) continue;
            if (!Way(from, to, way)) continue;
            left[piece[from]] -= gone;
            std::vector<u32> moved;
            moved.swap(around[from]);
            for (const u32 i : moved) {
                if (!Alive(i)) continue;
                for (u32& v : triangles[i]) {
                    for (const auto& [a, b] : way) {
                        if (v == a) {
                            v = b;
                            break;
                        }
                    }
                }
                around[to].push_back(i);
            }
            into[from] = to;
            quadrics[to].Add(quadrics[from]);
            ++changed[from];
            ++changed[to];
            for (const auto& [q, n] : Beside(to)) {
                heap.push(MakePull(q, to));
                heap.push(MakePull(to, q));
            }
        }
    }

    /// The farthest any pulled place lies from the triangles around where it went (and around
    /// their neighbours): the error that is really there, not the quadric's mean.
    float Error() {
        float worst = 0;
        std::vector<u32> near;
        for (u32 p = 0; p < at.size(); ++p) {
            u32 to = p;
            while (into[to] != to) to = into[to] = into[into[to]];
            if (to == p) continue;
            float best = Dot(Sub(at[p], at[to]), Sub(at[p], at[to]));
            near.assign(1, to);
            for (const auto& [q, n] : Beside(to)) near.push_back(q);
            for (const u32 v : near) {
                if (best <= worst) break; // cannot raise the maximum
                for (const u32 i : around[v]) {
                    if (!Alive(i)) continue;
                    const auto c = Places(triangles[i]);
                    best = std::min(best, Distance2(at[p], at[c[0]], at[c[1]], at[c[2]]));
                }
            }
            worst = std::max(worst, best);
        }
        return std::sqrt(worst);
    }
};

} // namespace

Level Simplify(std::span<const Position> points, std::span<const uint16_t> indices, float limit,
               std::span<const uint64_t> look) {
    for (const Position& p : points) {
        if (!std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2])) {
            return {0.0f, limit, {indices.begin(), indices.end()}};
        }
    }
    Mesh mesh{points, indices, look};
    mesh.Run(limit);
    Level out;
    out.error = mesh.Error();
    for (u32 i = 0; i < mesh.triangles.size(); ++i) {
        if (!mesh.Alive(i)) continue;
        for (const u32 v : mesh.triangles[i]) out.indices.push_back(uint16_t(v));
    }
    return out;
}

std::vector<Level> Levels(std::span<const Position> points, std::span<const uint16_t> indices,
                          std::span<const float> limits, std::span<const uint64_t> look) {
    std::vector<Level> out;
    if (points.empty()) return out;
    size_t before = indices.size();
    for (const float limit : limits) {
        if (!(limit > 0) || !std::isfinite(limit)) continue;
        Level level = Simplify(points, indices, limit, look);
        if (level.indices.empty() || level.indices.size() * 20 > before * 17) continue;
        before = level.indices.size();
        level.limit = limit;
        out.push_back(std::move(level));
    }
    return out;
}

std::vector<Level> Levels(std::span<const Position> points, std::span<const uint16_t> indices,
                          float allowed) {
    const std::array<float, 4> limits{allowed * 0.25f, allowed * 0.5f, allowed, allowed * 2};
    return Levels(points, indices, limits);
}

float Degenerate(std::span<const Position> points, std::span<const uint16_t> indices) {
    size_t count = 0;
    for (size_t t = 0; t + 2 < indices.size(); t += 3) {
        const auto &a = points[indices[t]], &b = points[indices[t + 1]], &c = points[indices[t + 2]];
        count += a == b || b == c || c == a;
    }
    return indices.size() >= 3 ? float(count) / float(indices.size() / 3) : 0.0f;
}

Compact CompactIndices(std::span<const uint16_t> indices) {
    Compact out;
    std::vector<uint32_t> number(65536, ~0u);
    out.indices.reserve(indices.size());
    for (const uint16_t index : indices) {
        if (number[index] == ~0u) {
            number[index] = uint32_t(out.original.size());
            out.original.push_back(index);
        }
        out.indices.push_back(uint16_t(number[index]));
    }
    return out;
}

} // namespace BbMeshLod

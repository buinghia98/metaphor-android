// SPDX-License-Identifier: GPL-2.0-or-later
// bbport BB_CLUSTER_CULL: the triangles of a draw that lie outside the view are left out, run by
// run. The mesh's own index list is cut into runs of consecutive triangles, one box for each;
// nothing is reordered, so what is drawn is ranges of the game's list in its order. A run is left
// out only when its box lies wholly outside one clip plane. Pure (tests/test_cluster_cull.cpp).
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numeric>
#include <span>
#include <vector>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif

#include "video_core/renderer_vulkan/vk_geom_bounds.h"

namespace BbCluster {

/// The boxes of a mesh's runs, a column for each number (four runs are tested at once).
struct Runs {
    std::vector<float> cx, cy, cz, ex, ey, ez; ///< centre and half size; padded to four
    uint32_t count = 0;   ///< runs
    uint32_t indices = 0; ///< of the whole mesh
    uint32_t each = 0;    ///< indices of a run (the last may have fewer)
};

inline Runs Build(std::span<const std::array<float, 3>> points, std::span<const uint16_t> indices,
                  uint32_t triangles_each) {
    Runs out;
    out.indices = uint32_t(indices.size());
    out.each = std::max(triangles_each, 1u) * 3;
    out.count = (out.indices + out.each - 1) / out.each;
    const size_t padded = (size_t(out.count) + 3) & ~size_t(3);
    for (auto* column : {&out.cx, &out.cy, &out.cz, &out.ex, &out.ey, &out.ez}) {
        column->assign(padded, 0.0f);
    }
    for (uint32_t run = 0; run < out.count; ++run) {
        std::array<float, 3> low{INFINITY, INFINITY, INFINITY}, high{-INFINITY, -INFINITY,
                                                                      -INFINITY};
        bool finite = true;
        const uint32_t end = std::min(out.indices, (run + 1) * out.each);
        for (uint32_t i = run * out.each; i < end; ++i) {
            const auto& p = points[indices[i]];
            for (int c = 0; c < 3; ++c) {
                finite &= std::isfinite(p[c]);
                low[c] = std::min(low[c], p[c]);
                high[c] = std::max(high[c], p[c]);
            }
        }
        std::array<float, 3> centre{}, half{};
        for (int c = 0; c < 3; ++c) {
            centre[c] = 0.5f * low[c] + 0.5f * high[c];
            // Rounded up: the box must hold its points.
            half[c] = std::nextafter(std::max(high[c] - centre[c], centre[c] - low[c]), INFINITY);
            if (!finite) {
                half[c] = INFINITY; // never outside
                centre[c] = 0;
            }
        }
        out.cx[run] = centre[0];
        out.cy[run] = centre[1];
        out.cz[run] = centre[2];
        out.ex[run] = half[0];
        out.ey[run] = half[1];
        out.ez[run] = half[2];
    }
    return out;
}

/// A clip plane in the mesh's space: a point is outside when q . (p, 1) > 0. `slack` bounds the
/// rounding: the margin is slack . (|p|, 1) over the box, from the rows before they are added
/// (what cancels in q still rounds on the chip).
struct Plane {
    std::array<float, 4> q, slack;
};
struct Planes {
    std::array<Plane, 6> plane;
    uint32_t count = 0;
};

/// -w <= x <= w, -w <= y <= w, and the depth planes only where the pipeline clips at them.
/// Every test is linear in clip space, so it holds for w of any sign.
inline Planes MakePlanes(const BbGeom::Matrix& m, bool depth_clip, bool minus_w_near) {
    constexpr float Eps = 1.0f / (1 << 18);
    Planes out;
    const auto add = [&](int row, float sign, float w_sign) {
        Plane& plane = out.plane[out.count++];
        for (int i = 0; i < 4; ++i) {
            plane.q[i] = sign * m[row][i] + w_sign * m[3][i];
            plane.slack[i] = Eps * (std::fabs(m[row][i]) + std::fabs(m[3][i]));
        }
    };
    add(0, 1, -1);  // x > w
    add(0, -1, -1); // x < -w
    add(1, 1, -1);
    add(1, -1, -1);
    if (depth_clip) {
        add(2, 1, -1); // z > w
        add(2, -1, minus_w_near ? -1.0f : 0.0f); // z < -w, or z < 0
    }
    return out;
}

/// visible[run] = 0 where the run's box is wholly outside one plane, else 1. `visible` is made
/// as long as the columns.
inline void Test(const Runs& runs, const Planes& planes, std::vector<uint8_t>& visible) {
    visible.assign(runs.cx.size(), 1);
    // For a box (centre c, half e) the least of q . p over it is q . c - |q| . e.
    for (uint32_t k = 0; k < planes.count; ++k) {
        const auto& [q, s] = planes.plane[k];
#if defined(__aarch64__)
        const float ax = std::fabs(q[0]), ay = std::fabs(q[1]), az = std::fabs(q[2]);
        for (size_t i = 0; i < runs.cx.size(); i += 4) {
            const float32x4_t cx = vld1q_f32(&runs.cx[i]), cy = vld1q_f32(&runs.cy[i]),
                              cz = vld1q_f32(&runs.cz[i]), ex = vld1q_f32(&runs.ex[i]),
                              ey = vld1q_f32(&runs.ey[i]), ez = vld1q_f32(&runs.ez[i]);
            float32x4_t least = vdupq_n_f32(q[3]);
            least = vmlaq_n_f32(least, cx, q[0]);
            least = vmlaq_n_f32(least, cy, q[1]);
            least = vmlaq_n_f32(least, cz, q[2]);
            least = vmlsq_n_f32(least, ex, ax);
            least = vmlsq_n_f32(least, ey, ay);
            least = vmlsq_n_f32(least, ez, az);
            float32x4_t margin = vdupq_n_f32(s[3]);
            margin = vmlaq_n_f32(margin, vaddq_f32(vabsq_f32(cx), ex), s[0]);
            margin = vmlaq_n_f32(margin, vaddq_f32(vabsq_f32(cy), ey), s[1]);
            margin = vmlaq_n_f32(margin, vaddq_f32(vabsq_f32(cz), ez), s[2]);
            const uint32x4_t outside = vcgtq_f32(least, margin); // false for NaN
            uint32_t bits[4];
            vst1q_u32(bits, outside);
            for (int j = 0; j < 4; ++j) visible[i + j] &= uint8_t(bits[j] == 0);
        }
#else
        for (size_t i = 0; i < runs.cx.size(); ++i) {
            const float least = q[3] + q[0] * runs.cx[i] + q[1] * runs.cy[i] + q[2] * runs.cz[i] -
                                std::fabs(q[0]) * runs.ex[i] - std::fabs(q[1]) * runs.ey[i] -
                                std::fabs(q[2]) * runs.ez[i];
            const float margin = s[3] + s[0] * (std::fabs(runs.cx[i]) + runs.ex[i]) +
                                 s[1] * (std::fabs(runs.cy[i]) + runs.ey[i]) +
                                 s[2] * (std::fabs(runs.cz[i]) + runs.ez[i]);
            visible[i] &= uint8_t(!(least > margin));
        }
#endif
    }
}

struct Range {
    uint32_t first, count; ///< indices of the mesh's list
};

/// The visible runs as ranges, in order; runs fewer than `gap` apart are drawn as one (with what
/// lies between: drawing it is cheaper than another draw). Returns the indices outside before
/// that.
inline uint32_t Merge(const Runs& runs, std::span<const uint8_t> visible, uint32_t gap,
                      std::vector<Range>& out) {
    out.clear();
    uint32_t outside = 0;
    for (uint32_t run = 0; run < runs.count; ++run) {
        const uint32_t first = run * runs.each;
        const uint32_t count = std::min(runs.indices - first, runs.each);
        if (!visible[run]) {
            outside += count;
            continue;
        }
        if (!out.empty() && first - (out.back().first + out.back().count) <= gap * runs.each) {
            out.back().count = first + count - out.back().first;
        } else {
            out.push_back({first, count});
        }
    }
    return outside;
}

namespace Detail {

/// The last vertices the chip worked out (a list of 32, the oldest out).
struct Recent {
    std::array<int, 32> at;
    size_t next = 0;
    Recent() {
        at.fill(-1);
    }
    bool Has(int vertex) const {
        return std::find(at.begin(), at.end(), vertex) != at.end();
    }
    uint32_t Use(int vertex) { ///< 1 when it had to be worked out
        if (Has(vertex)) return 0;
        at[next++ % at.size()] = vertex;
        return 1;
    }
};

/// One run's triangles in an order that works out few vertices: the run's own order, or, when it
/// does better, always the triangle with most of its corners at hand. Faces of the same three
/// corners (a face and its back) keep their order.
inline void Reuse(std::span<const uint16_t> indices, std::span<uint32_t> run, Recent& recent) {
    const auto corners = [&](uint32_t t) {
        std::array<uint16_t, 3> c{indices[3 * t], indices[3 * t + 1], indices[3 * t + 2]};
        std::sort(c.begin(), c.end());
        return c;
    };
    const auto misses = [&](std::span<const uint32_t> order, Recent& cache) {
        uint32_t n = 0;
        for (const uint32_t t : order) {
            for (int k = 0; k < 3; ++k) n += cache.Use(indices[3 * t + k]);
        }
        return n;
    };
    std::vector<uint32_t> greedy;
    std::vector<uint8_t> done(run.size(), 0);
    Recent cache = recent;
    for (size_t step = 0; step < run.size(); ++step) {
        size_t best = run.size();
        int most = -1;
        for (size_t i = 0; i < run.size() && most < 3; ++i) {
            if (done[i]) continue;
            int hits = 0;
            for (int k = 0; k < 3; ++k) hits += cache.Has(indices[3 * run[i] + k]);
            if (hits > most) {
                most = hits;
                best = i;
            }
        }
        for (size_t i = 0; i < best; ++i) { // an earlier face of the same corners goes first
            if (!done[i] && corners(run[i]) == corners(run[best])) {
                best = i;
                break;
            }
        }
        done[best] = 1;
        greedy.push_back(run[best]);
        for (int k = 0; k < 3; ++k) cache.Use(indices[3 * run[best] + k]);
    }
    Recent kept = recent, tried = recent;
    const uint32_t own = misses(run, kept), other = misses(greedy, tried);
    if (other < own) {
        std::copy(greedy.begin(), greedy.end(), run.begin());
        recent = tried;
    } else {
        recent = kept;
    }
}

} // namespace Detail

/// The same triangles with those near each other in space next to each other (BB_CLUSTER_SORT):
/// the centres are split at the middle of their longest side, at whole runs, down to one run;
/// within a run they keep the list's order, or take one that reuses more vertices where the cut
/// lost some (Detail::Reuse). Two triangles with one centre (a face and its back) keep their
/// order.
inline std::vector<uint16_t> Sort(std::span<const std::array<float, 3>> points,
                                  std::span<const uint16_t> indices, uint32_t triangles_each) {
    const uint32_t each = std::max(triangles_each, 1u), count = uint32_t(indices.size() / 3);
    std::vector<std::array<float, 3>> centre(count);
    for (uint32_t t = 0; t < count; ++t) {
        for (int c = 0; c < 3; ++c) {
            const float sum = points[indices[3 * t]][c] + points[indices[3 * t + 1]][c] +
                              points[indices[3 * t + 2]][c];
            centre[t][c] = std::isfinite(sum) ? sum : 0.0f;
        }
    }
    std::vector<uint32_t> order(count);
    std::iota(order.begin(), order.end(), 0u);
    const auto split = [&](auto&& self, uint32_t from, uint32_t to) -> void {
        if (to - from <= each) {
            std::sort(order.begin() + from, order.begin() + to);
            return;
        }
        std::array<float, 3> low{INFINITY, INFINITY, INFINITY},
            high{-INFINITY, -INFINITY, -INFINITY};
        for (uint32_t i = from; i < to; ++i) {
            for (int c = 0; c < 3; ++c) {
                low[c] = std::min(low[c], centre[order[i]][c]);
                high[c] = std::max(high[c], centre[order[i]][c]);
            }
        }
        int axis = 0;
        for (int c = 1; c < 3; ++c) {
            if (high[c] - low[c] > high[axis] - low[axis]) axis = c;
        }
        const uint32_t runs = (to - from + each - 1) / each, middle = from + runs / 2 * each;
        std::nth_element(order.begin() + from, order.begin() + middle, order.begin() + to,
                         [&](uint32_t a, uint32_t b) {
                             return centre[a][axis] != centre[b][axis]
                                        ? centre[a][axis] < centre[b][axis]
                                        : a < b;
                         });
        self(self, from, middle);
        self(self, middle, to);
    };
    if (count) split(split, 0, count);
    Detail::Recent recent;
    for (uint32_t from = 0; from < count; from += each) {
        Detail::Reuse(indices, {order.data() + from, std::min(each, count - from)}, recent);
    }
    std::vector<uint16_t> out;
    out.reserve(indices.size());
    for (const uint32_t t : order) {
        out.insert(out.end(), {indices[3 * t], indices[3 * t + 1], indices[3 * t + 2]});
    }
    return out;
}

/// The directions of a run's faces (BB_CLUSTER_CONE): an axis, and the sine of the half angle
/// that holds all of them (2: they spread over more than a quarter turn, no statement).
struct Cone {
    std::array<float, 3> axis{};
    float sine = 2.0f;
};

inline std::vector<Cone> Cones(std::span<const std::array<float, 3>> points,
                               std::span<const uint16_t> indices, uint32_t indices_each) {
    std::vector<Cone> out;
    std::vector<std::array<float, 3>> normals;
    for (size_t from = 0; from < indices.size(); from += indices_each) {
        normals.clear();
        std::array<float, 3> sum{};
        const size_t end = std::min(indices.size(), from + indices_each);
        for (size_t i = from; i + 2 < end; i += 3) {
            const auto &a = points[indices[i]], &b = points[indices[i + 1]],
                       &c = points[indices[i + 2]];
            std::array<float, 3> u{b[0] - a[0], b[1] - a[1], b[2] - a[2]},
                v{c[0] - a[0], c[1] - a[1], c[2] - a[2]},
                n{u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]};
            const float length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            if (!(length > 0)) continue; // no area: draws nothing
            for (int k = 0; k < 3; ++k) sum[k] += n[k] /= length;
            normals.push_back(n);
        }
        Cone cone;
        const float length = std::sqrt(sum[0] * sum[0] + sum[1] * sum[1] + sum[2] * sum[2]);
        if (length > 0) {
            float least = 1;
            for (int k = 0; k < 3; ++k) cone.axis[k] = sum[k] / length;
            for (const auto& n : normals) {
                least = std::min(least, n[0] * cone.axis[0] + n[1] * cone.axis[1] +
                                            n[2] * cone.axis[2]);
            }
            if (least > 0) {
                cone.sine = std::min(1.0f, std::sqrt(std::max(0.0f, 1 - least * least)) + 1e-3f);
            }
        }
        out.push_back(cone);
    }
    return out;
}

/// The eye as the matrix has it: for a triangle with face normal n = (p1 - p0) x (p2 - p0), the
/// determinant of its clip x, y, w (which way it turns on the screen) is n . (h + g * p0).
struct Eye {
    std::array<float, 3> h{};
    float g = 0;
};

inline Eye EyeOf(const BbGeom::Matrix& m) {
    const auto minor = [&](int a, int b, int c) {
        const auto &x = m[0], &y = m[1], &w = m[3];
        return float(double(x[a]) * (double(y[b]) * w[c] - double(y[c]) * w[b]) -
                     double(x[b]) * (double(y[a]) * w[c] - double(y[c]) * w[a]) +
                     double(x[c]) * (double(y[a]) * w[b] - double(y[b]) * w[a]));
    };
    return {{minor(1, 2, 3), -minor(0, 2, 3), minor(0, 1, 3)}, minor(0, 1, 2)};
}

/// Whether every triangle of the run turns the culled way (`culled` = +1 or -1: the sign of the
/// determinant the pipeline throws away) from every point of its box.
inline bool TurnedAway(const Cone& cone, const Runs& runs, uint32_t run, const Eye& eye,
                       float culled) {
    if (cone.sine > 1) return false;
    const std::array<float, 3> centre{runs.cx[run], runs.cy[run], runs.cz[run]};
    const std::array<float, 3> half{runs.ex[run], runs.ey[run], runs.ez[run]};
    float dot = 0, length = 0, radius = 0;
    for (int c = 0; c < 3; ++c) {
        const float v = culled * (eye.h[c] + eye.g * centre[c]);
        dot += v * cone.axis[c];
        length += v * v;
        radius += half[c] * half[c];
    }
    radius = std::fabs(eye.g) * std::sqrt(radius);
    return dot - radius > (std::sqrt(length) + radius) * cone.sine * 1.001f;
}

} // namespace BbCluster

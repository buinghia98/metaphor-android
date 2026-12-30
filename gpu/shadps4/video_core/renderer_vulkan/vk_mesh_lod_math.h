// SPDX-License-Identifier: GPL-2.0-or-later
// bbport: how many texels of the shadow map an error of a shadow draw's mesh can show as, from
// the draw's own matrices (vk_geom_bounds.h). Pure (tests/test_mesh_lod.cpp).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "video_core/renderer_vulkan/vk_geom_bounds.h"

namespace BbMeshLod {

/// An upper bound of the texels one mesh unit moves a point of `box`, with `half_width` and
/// `half_height` texels for one unit of clip x and y (the viewport's scales). Infinite when the
/// box reaches behind the light (w <= 0).
inline float TexelsPerUnit(const BbGeom::Matrix& m, const BbGeom::Box& box, float half_width,
                           float half_height) {
    float column[3][4];
    for (int i = 0; i < 3; ++i) {
        for (int c = 0; c < 4; ++c) column[i][c] = m[c][i];
    }
    float w_low = INFINITY, x_high = 0, y_high = 0;
    for (int k = 0; k < 8; ++k) {
        const BbGeom::Clip c = BbGeom::Transform(
            m, {k & 1 ? box.high[0] : box.low[0], k & 2 ? box.high[1] : box.low[1],
                k & 4 ? box.high[2] : box.low[2]});
        w_low = std::min(w_low, c[3]);
        x_high = std::max(x_high, std::fabs(c[0]));
        y_high = std::max(y_high, std::fabs(c[1]));
    }
    if (!(w_low > 0)) return INFINITY;
    float x = 0, y = 0, w = 0;
    for (const auto& c : column) {
        x += c[0] * c[0];
        y += c[1] * c[1];
        w += c[3] * c[3];
    }
    // d(x/w) = (dx - (x/w) dw) / w
    const float along_x = (std::sqrt(x) + x_high / w_low * std::sqrt(w)) / w_low;
    const float along_y = (std::sqrt(y) + y_high / w_low * std::sqrt(w)) / w_low;
    const float texels = std::hypot(along_x * half_width, along_y * half_height);
    return std::isfinite(texels) ? texels : INFINITY;
}

/// The last (simplest) of the levels, sorted by size, whose error shows as at most `limit`
/// texels; -1: none, draw the full mesh.
template <class Levels>
int Choose(const Levels& levels, float texels_per_unit, float limit) {
    int chosen = -1;
    for (int i = 0; i < int(levels.size()); ++i) {
        if (levels[i].error * texels_per_unit <= limit) chosen = i;
    }
    return chosen;
}

/// The same from the error a mesh may have (mesh units), with hysteresis: a coarser level than
/// `before` only with a quarter to spare, a finer one at once.
template <class Levels>
int ChooseFrom(const Levels& levels, float allowed, int before) {
    int chosen = -1;
    for (int i = 0; i < int(levels.size()); ++i) {
        if (levels[i].error * (i > before ? 1.25f : 1.0f) <= allowed) chosen = i;
    }
    return chosen;
}

/// What a level counts as, in mesh units, when it is judged: the measured error; or with
/// `nominal` the limit it was pulled with, as mt-engine judges, unless the measured error is so
/// much larger that it would pass `guard` times what is allowed (`ratio` = allowed / guard).
inline float Judged(float measured, float limit, bool nominal, float ratio) {
    return nominal ? std::max(limit, measured * ratio) : measured;
}

/// The mesh units a draw allows: `limit` pixels at the box's nearest corner; 0 when the box
/// reaches the near plane or behind it.
inline float Allowed(const BbGeom::Matrix& m, const BbGeom::Box& box, float half_width,
                     float half_height, bool minus_w_near, float limit) {
    for (int k = 0; k < 8; ++k) {
        const BbGeom::Clip c = BbGeom::Transform(
            m, {k & 1 ? box.high[0] : box.low[0], k & 2 ? box.high[1] : box.low[1],
                k & 4 ? box.high[2] : box.low[2]});
        if (!(c[2] > (minus_w_near ? -c[3] : 0.0f))) return 0.0f;
    }
    const float per_unit = TexelsPerUnit(m, box, half_width, half_height);
    return per_unit > 0.0f && std::isfinite(per_unit) ? limit / per_unit : 0.0f;
}

/// One level for every draw of a mesh in a frame: the passes over it test depth for equality or
/// "not behind". What the mesh may be off is what all of last frame's draws of it allowed; this
/// frame's are collected for the next.
struct MeshFrame {
    uint32_t frame = ~0u;
    int level = -1;       ///< of this frame
    float next = INFINITY; ///< the tightest of this frame's draws so far
    /// The first draw of frame `now` decides; later ones get the same.
    template <class Levels>
    int At(uint32_t now, const Levels& levels) {
        if (now != frame) {
            // (next stays infinite when no draw of the last frame could be seen.)
            const bool seen = now == frame + 1;
            level = seen ? ChooseFrom(levels, next, level) : -1;
            frame = now;
            next = INFINITY;
        }
        return level;
    }
    /// A draw of this frame allows `units`; 0: the mesh must be whole.
    void Need(float units) {
        next = std::min(next, units);
    }
};

} // namespace BbMeshLod

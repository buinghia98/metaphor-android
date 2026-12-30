// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <span>
#include <vector>

/// bbport BB_DRAW_SORT: the order in which the G-buffer's draws of a stretch are sent, so that
/// those of one pipeline follow one another. Only the order logic; the rasterizer says what a
/// draw is, the scheduler holds its commands back.
namespace BbDrawSort {

/// What of a draw can touch: pixels and depth. low/high are clip x/w, y/w, z/w.
struct Extent {
    std::array<float, 3> low{}, high{};
    bool known = false;
};

struct Item {
    uint64_t pipeline = 0;
    /// Two draws with the same signature write the same channels with the same depth and stencil
    /// rules: where they share a pixel at different depths the nearer one shows in either order.
    uint64_t signature = 0;
    Extent extent;
    uint64_t view = 0; ///< the viewport: extents under different ones do not compare
};

/// The extent of an object-space box under `m` (column m[c] times p[c], as BbGeom::Matrix),
/// widened by the margins (x, y in clip units: a few pixels; z: depth rounding).
template <class Matrix>
Extent Project(const Matrix& m, const std::array<float, 3>& low, const std::array<float, 3>& high,
               float margin_x, float margin_y, float margin_z) {
    Extent out;
    out.low = {INFINITY, INFINITY, INFINITY};
    out.high = {-INFINITY, -INFINITY, -INFINITY};
    for (int corner = 0; corner < 8; ++corner) {
        const float p[3] = {corner & 1 ? high[0] : low[0], corner & 2 ? high[1] : low[1],
                            corner & 4 ? high[2] : low[2]};
        float clip[4];
        for (int r = 0; r < 4; ++r) {
            clip[r] = m[0][r] * p[0] + m[1][r] * p[1] + m[2][r] * p[2] + m[3][r];
        }
        // A corner at or behind the eye: the box may cover anything.
        if (!(clip[3] > 1e-4f)) return {};
        for (int c = 0; c < 3; ++c) {
            const float v = clip[c] / clip[3];
            if (!std::isfinite(v)) return {};
            out.low[c] = std::min(out.low[c], v);
            out.high[c] = std::max(out.high[c], v);
        }
    }
    const float margin[3] = {margin_x, margin_y, margin_z};
    for (int c = 0; c < 3; ++c) {
        out.low[c] -= margin[c];
        out.high[c] += margin[c];
    }
    out.known = true;
    return out;
}

/// Whether the two can change places: they share no pixel, or (same signature) never the same
/// depth at one, since a shared pixel at the same depth would be one point in both boxes.
inline bool CanSwap(const Item& a, const Item& b) {
    if (!a.extent.known || !b.extent.known || a.view != b.view) return false;
    const auto apart = [&](int c) {
        return a.extent.high[c] < b.extent.low[c] || b.extent.high[c] < a.extent.low[c];
    };
    return apart(0) || apart(1) || (a.signature == b.signature && apart(2));
}

/// How far back a draw looks for its pipeline: keeps the cost flat.
constexpr size_t Window = 192;

/// The order to send `items` in. `proven`: a draw moves forward to the last draw of its
/// pipeline only past draws it can change places with. Else: all of a pipeline together, in the
/// order the pipelines first come (BB_DRAW_SORT=unsafe, for measuring).
inline std::vector<uint32_t> Order(std::span<const Item> items, bool proven) {
    std::vector<uint32_t> out;
    out.reserve(items.size());
    for (uint32_t i = 0; i < items.size(); ++i) {
        const Item& item = items[i];
        size_t at = out.size();
        const size_t stop = proven && at > Window ? at - Window : 0;
        for (size_t j = out.size(); j > stop; --j) {
            const Item& before = items[out[j - 1]];
            if (before.pipeline == item.pipeline) {
                at = j;
                break;
            }
            if (proven && !CanSwap(before, item)) break;
        }
        out.insert(out.begin() + at, i);
    }
    return out;
}

} // namespace BbDrawSort

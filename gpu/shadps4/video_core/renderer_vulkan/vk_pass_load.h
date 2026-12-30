// SPDX-License-Identifier: GPL-2.0-or-later
// bbport: what a tiled GPU does not have to read back. Pure functions (tests/test_pass_load.cpp).
#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <span>

#include "bbport_title.h"

namespace BbPassLoad {

/// An environment switch of these paths: on unless set to 0; Bloodborne keeps its behaviour
/// unless it is set to 1.
inline bool Switch(const char* name) {
    const char* value = std::getenv(name);
    return value && *value ? value[0] != '0' : !title_is_bloodborne();
}

/// Whether the vertex program exports the position (attr0.xyz, 1) that its fetch shader loaded:
///   [s_mov_b32 vcc_hi, literal]   (the toolkit's size word)
///   s_swappc_b64 ...              the fetch shader
///   v_mov_b32 v0, 1.0
///   exp pos0 v4, v5, v6, v0 done
/// Straight-line code up to the one position export with `done`, so nothing later or around it can
/// change the position: the corners of the draw are the vertex data itself.
inline bool PassThroughPosition(const uint32_t* code) {
    if (code[0] == 0xBEEB03FFu) { // s_mov_b32 vcc_hi, literal
        code += 2;
    }
    return (code[0] & 0xFF80FF00u) == 0xBE802100u && code[1] == 0x7E0002F2u &&
           code[2] == 0xF80008CFu && code[3] == 0x00060504u;
}

enum class Shape { RectList, TriangleStrip, TriangleList, Ring /* quad list, triangle fan */ };

using Point = std::array<float, 2>;

/// Whether the primitives of these window-space corners cover every pixel centre of a
/// width x height target. Anything not recognised is "no".
inline bool CoversTarget(Shape shape, std::span<const Point> p, float width, float height) {
    constexpr float Same = 1.0f / 256.0f, Slack = 0.25f; // centres are 0.5 in from the edges
    const size_t n = p.size();
    if (n != 3 && n != 4) {
        return false;
    }
    float x0 = p[0][0], x1 = x0, y0 = p[0][1], y1 = y0;
    for (const auto& v : p) {
        if (!std::isfinite(v[0]) || !std::isfinite(v[1])) {
            return false;
        }
        x0 = std::fmin(x0, v[0]);
        x1 = std::fmax(x1, v[0]);
        y0 = std::fmin(y0, v[1]);
        y1 = std::fmax(y1, v[1]);
    }
    if (n == 3 && shape != Shape::RectList) {
        // One big triangle: all four corners of the target inside it.
        const float area = (p[1][0] - p[0][0]) * (p[2][1] - p[0][1]) -
                           (p[1][1] - p[0][1]) * (p[2][0] - p[0][0]);
        if (std::fabs(area) < 1.0f) {
            return false;
        }
        for (const Point c : {Point{Slack, Slack}, Point{width - Slack, Slack},
                              Point{Slack, height - Slack}, Point{width - Slack, height - Slack}}) {
            for (int i = 0; i < 3; ++i) {
                const Point& a = p[i];
                const Point& b = p[(i + 1) % 3];
                const float side =
                    (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
                if (side * area < 0.0f) {
                    return false;
                }
            }
        }
        return true;
    }
    if ((shape == Shape::RectList) != (n == 3) || shape == Shape::TriangleList) {
        return false;
    }
    if (!(x0 <= Slack && y0 <= Slack && x1 >= width - Slack && y1 >= height - Slack)) {
        return false;
    }
    // An axis-aligned rectangle: every corner on the bounds, no corner twice.
    std::array<int, 4> corner{};
    unsigned seen = 0;
    for (size_t i = 0; i < n; ++i) {
        const bool left = std::fabs(p[i][0] - x0) <= Same, right = std::fabs(p[i][0] - x1) <= Same;
        const bool top = std::fabs(p[i][1] - y0) <= Same, bottom = std::fabs(p[i][1] - y1) <= Same;
        if (!(left || right) || !(top || bottom)) {
            return false;
        }
        corner[i] = (right ? 1 : 0) | (bottom ? 2 : 0);
        if (seen & (1u << corner[i])) {
            return false;
        }
        seen |= 1u << corner[i];
    }
    if (shape == Shape::RectList) {
        return true;
    }
    if (shape == Shape::TriangleStrip) {
        // Triangles 012 and 123 make the rectangle when their shared edge is a diagonal.
        return (corner[1] ^ corner[2]) == 3;
    }
    for (int i = 0; i < 4; ++i) { // corners in order around it
        const int step = corner[i] ^ corner[(i + 1) % 4];
        if (step != 1 && step != 2) {
            return false;
        }
    }
    return true;
}

/// Whether culling leaves a strip's or a triangle's picture: the way its first three window-space corners wind (the
/// framebuffer's coordinates, y down), by Vulkan's rule for the face. A strip's second triangle of a rectangle winds
/// the same way. No area: no.
inline bool FacingKept(std::span<const Point> p, bool cull_front, bool cull_back, bool counter_clockwise_front) {
    if (p.size() < 3) {
        return false;
    }
    float sum = 0.0f; // Vulkan's area is minus half of this
    for (size_t i = 0; i < 3; ++i) {
        const Point& a = p[i];
        const Point& b = p[(i + 1) % 3];
        sum += a[0] * b[1] - b[0] * a[1];
    }
    if (!std::isfinite(sum) || sum == 0.0f) {
        return false;
    }
    const bool front = counter_clockwise_front ? sum < 0.0f : sum > 0.0f;
    return front ? !cull_front : !cull_back;
}

} // namespace BbPassLoad

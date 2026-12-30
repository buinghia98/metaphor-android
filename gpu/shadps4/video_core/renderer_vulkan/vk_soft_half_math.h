// SPDX-License-Identifier: GPL-2.0-or-later
// bbport BB_SOFT_HALF: the parts of it that need no device (tests/test_soft_half.cpp): which blend states
// a half-size target can stand in for, the screen area a draw's triangles cover, and which runs pay.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

#include "video_core/amdgpu/regs_color.h"

namespace SoftHalfMath {

/// The half target accumulates colour premultiplied and, in alpha, what is left of the picture behind:
/// cleared to (0, 0, 0, 1) and drawn with the game's own blend state, then laid over the full picture as
/// C + A * picture. That is exact where the colour blends over (source alpha or premultiplied by one
/// against one minus source alpha) or adds (against one), and alpha is blended on its own as zero against
/// the same factor as the colour: it then holds what the full-size picture's colour and alpha keep.
inline bool BlendAllowed(const AmdGpu::BlendControl& blend) {
    using Factor = AmdGpu::BlendControl::BlendFactor;
    using Func = AmdGpu::BlendControl::BlendFunc;
    const Factor source = blend.color_src_factor, keep = blend.color_dst_factor;
    return blend.enable && blend.color_func == Func::Add && blend.separate_alpha_blend &&
           blend.alpha_func == Func::Add && blend.alpha_src_factor == Factor::Zero &&
           blend.alpha_dst_factor == keep && (source == Factor::SrcAlpha || source == Factor::One) &&
           (keep == Factor::OneMinusSrcAlpha || keep == Factor::One);
}

struct Box {
    float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
    void Add(float x, float y) {
        x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x), y1 = std::max(y1, y);
    }
    void Add(const Box& other) {
        x0 = std::min(x0, other.x0), y0 = std::min(y0, other.y0);
        x1 = std::max(x1, other.x1), y1 = std::max(y1, other.y1);
    }
    [[nodiscard]] bool Empty() const {
        return x1 <= x0 || y1 <= y0;
    }
};

using Clip = std::array<float, 4>; ///< x, y, z, w

/// The area of a triangle inside the view, in normalized device units (the whole view is 4), and its box
/// there added to `box`. Cut against w > 0 and the view's four sides.
inline float ViewArea(const Clip& a, const Clip& b, const Clip& c, Box& box) {
    std::array<Clip, 16> in{a, b, c}, out{};
    int count = 3;
    for (int plane = 0; plane < 5 && count; ++plane) {
        const auto inside = [plane](const Clip& p) {
            switch (plane) {
            case 0:
                return p[3] - 1e-5f;
            case 1:
                return p[3] + p[0];
            case 2:
                return p[3] - p[0];
            case 3:
                return p[3] + p[1];
            default:
                return p[3] - p[1];
            }
        };
        int made = 0;
        for (int i = 0; i < count; ++i) {
            const Clip &p = in[i], &q = in[(i + 1) % count];
            const float dp = inside(p), dq = inside(q);
            if (dp >= 0) {
                out[made++] = p;
            }
            if ((dp >= 0) != (dq >= 0)) {
                const float t = dp / (dp - dq);
                Clip m;
                for (int k = 0; k < 4; ++k) {
                    m[k] = p[k] + t * (q[k] - p[k]);
                }
                out[made++] = m;
            }
        }
        in = out;
        count = made;
    }
    if (count < 3) {
        return 0;
    }
    float twice = 0;
    for (int i = 0; i < count; ++i) {
        const Clip &p = in[i], &q = in[(i + 1) % count];
        const float px = p[0] / p[3], py = p[1] / p[3], qx = q[0] / q[3], qy = q[1] / q[3];
        twice += px * qy - qx * py;
        box.Add(px, py);
    }
    return std::fabs(twice) * 0.5f;
}

/// Which runs of a frame pay for their depth reduction and blend-up: those whose counterpart of the frame
/// before (the same place in the order of the runs) covered at least `least` screens. A run is only known
/// whole once it is over, and frames follow one another closely.
class RunGate {
public:
    /// A run begins; whether to take it.
    bool Begin(float least) {
        current.push_back(0.0f);
        open = true;
        const std::size_t at = current.size() - 1;
        return at < previous.size() && previous[at] >= least;
    }
    [[nodiscard]] bool Open() const {
        return open;
    }
    void Add(float screens) {
        if (open) {
            current.back() += screens;
        }
    }
    void End() {
        open = false;
    }
    /// A new frame; returns the runs of the last one that were below `least`.
    int NewFrame(float least) {
        int below = 0;
        for (const float screens : current) {
            below += screens < least;
        }
        previous.swap(current);
        current.clear();
        open = false;
        return below;
    }

private:
    std::vector<float> previous, current;
    bool open = false;
};

} // namespace SoftHalfMath

// SPDX-License-Identifier: GPL-2.0-or-later
// bbport: whether a whole draw lies outside the view, proven from its bounding box. Pure
// functions (tests/test_geom_bounds.cpp).
#pragma once

#include <array>
#include <cmath>

namespace BbGeom {

/// Metaphor's shadow vertex programs (25ce1b58, and 61cb15a3 with a texture): their position is
/// B * (A * (p, 1)) with A the 16 constants of the buffer at s4 and B those at s8, in the order
/// the program reads them.
using Constants = std::array<float, 16>;
struct Box {
    std::array<float, 3> low{}, high{};
};
using Clip = std::array<float, 4>; ///< x, y, z, w

using Matrix = std::array<std::array<float, 4>, 4>; ///< clip row c = M[c] . (x, y, z, 1)

inline Clip Transform(const Matrix& m, const std::array<float, 3>& p) {
    Clip out{};
    for (int c = 0; c < 4; ++c) {
        out[c] = m[c][0] * p[0] + m[c][1] * p[1] + m[c][2] * p[2] + m[c][3];
    }
    return out;
}

/// The matrix of the shadow program 25ce1b58, B * A from its two constant buffers.
inline Matrix ShadowMatrix(const Constants& a, const Constants& b) {
    Matrix m{};
    for (int c = 0; c < 4; ++c) {
        for (int k = 0; k < 4; ++k) {
            // world x, y, z, w are a's rows 12, 8, 4, 0; clip c takes them with b[4c+3..4c].
            m[c][k] = b[4 * c + 3] * a[12 + k] + b[4 * c + 2] * a[8 + k] +
                      b[4 * c + 1] * a[4 + k] + b[4 * c] * a[k];
        }
    }
    return m;
}

/// Planes the whole box is strictly outside of, as bits.
enum Outside : unsigned {
    Left = 1,   ///< x < -w
    Right = 2,  ///< x > w
    Bottom = 4, ///< y < -w
    Top = 8,    ///< y > w
    Near = 16,  ///< z < 0 (or -w)
    Far = 32,   ///< z > w
};

/// Each plane's test is affine in the object-space position, so eight corners outside one plane
/// put every point of the box outside it, and every primitive made of such points is clipped
/// away. The margin covers the rounding the GPU's order of operations may differ by.
inline unsigned OutsidePlanes(const Matrix& m, const Box& box,
                              bool minus_w_near) {
    unsigned all = 63;
    for (int i = 0; i < 8; ++i) {
        const std::array<float, 3> corner{i & 1 ? box.high[0] : box.low[0],
                                          i & 2 ? box.high[1] : box.low[1],
                                          i & 4 ? box.high[2] : box.low[2]};
        const Clip c = Transform(m, corner);
        const float margin = 1e-4f * (std::fabs(c[3]) + 1.0f);
        unsigned bits = 0;
        bits |= c[0] < -c[3] - margin ? Left : 0;
        bits |= c[0] > c[3] + margin ? Right : 0;
        bits |= c[1] < -c[3] - margin ? Bottom : 0;
        bits |= c[1] > c[3] + margin ? Top : 0;
        bits |= c[2] < (minus_w_near ? -c[3] : 0.0f) - margin ? Near : 0;
        bits |= c[2] > c[3] + margin ? Far : 0;
        all &= bits; // a NaN sets nothing: not outside
    }
    return all;
}

} // namespace BbGeom

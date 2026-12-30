// SPDX-License-Identifier: GPL-2.0-or-later
// bbport BB_HIDDEN_CULL: the parts that need no device (tests/test_hidden_cull.cpp): the camera of a frame
// from two draws' own matrices, the depth picture of an earlier frame as view distances, and whether a box
// lay behind it in a way the camera's move since cannot have undone.
//
// The test. Take a point P of the box, the eye E0 of the picture and the eye E1 now, d apart. A point X of
// the sight line E1 -> P, at view distance Zx from E0, lies on the picture within
//     f / cos(a) * d * (1/Zx - 1/Zp) * Zp / (Zp - d)
// pixels of where P does (f: pixels for one unit at distance 1, a: the angle off the picture's axis; the
// last two factors are there for moves along the axis). So if every picture pixel within that of the box,
// with Zx the nearest depth among them, has a surface nearer than the box, the sight line passes from in
// front of those surfaces to behind them inside them. Where they are one surface, it goes through it: P is
// hidden. Where the depth jumps (a near post before a far wall) it can instead slip behind the nearer thing
// and through a gap of the farther one that E0 could not see: the picture alone proves nothing there. With
// the eye where it was (standing, turning) every sight line is one of E0's and there is no gap to slip
// through; with the eye moved, `layer` asks for one surface (the farthest depth within that share of the
// nearest).
#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace BbHidden {

using Matrix = std::array<std::array<float, 4>, 4>; ///< clip row r = M[r] . (x, y, z, 1)
using Double = std::array<std::array<double, 4>, 4>;

/// The local-to-world matrix at the head of the vertex programs' transform constants, as columns act on
/// it (row r . (p, 1)): whichever way the 16 numbers are stored, the side that ends in 0 0 0 1 is the
/// last row. False when neither does.
inline bool World(const float* f, Double& out) {
    const bool rows = f[12] == 0 && f[13] == 0 && f[14] == 0 && f[15] == 1;
    const bool columns = f[3] == 0 && f[7] == 0 && f[11] == 0 && f[15] == 1;
    if (!rows && !columns) {
        return false;
    }
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            out[r][c] = rows ? f[r * 4 + c] : f[c * 4 + r];
            if (!std::isfinite(out[r][c])) {
                return false;
            }
        }
    }
    return true;
}

inline Double Multiply(const Double& a, const Double& b) {
    Double m{};
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            for (int k = 0; k < 4; ++k) {
                m[r][c] += a[r][k] * b[k][c];
            }
        }
    }
    return m;
}

/// The camera (view and projection) of a draw whose clip = camera . world . (p, 1).
inline bool Camera(const Matrix& clip, const Double& world, Double& out) {
    // world is affine: invert its 3x3 and the translation.
    const auto& w = world;
    const double det = w[0][0] * (w[1][1] * w[2][2] - w[1][2] * w[2][1]) -
                       w[0][1] * (w[1][0] * w[2][2] - w[1][2] * w[2][0]) +
                       w[0][2] * (w[1][0] * w[2][1] - w[1][1] * w[2][0]);
    if (!(std::fabs(det) > 1e-12) || !std::isfinite(det)) {
        return false;
    }
    Double inverse{};
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) {
            const int a = (c + 1) % 3, b = (c + 2) % 3, d = (r + 1) % 3, e = (r + 2) % 3;
            inverse[r][c] = (w[a][d] * w[b][e] - w[a][e] * w[b][d]) / det;
        }
    }
    for (int r = 0; r < 3; ++r) {
        inverse[r][3] = -(inverse[r][0] * w[0][3] + inverse[r][1] * w[1][3] + inverse[r][2] * w[2][3]);
    }
    inverse[3][3] = 1;
    Double m{};
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            m[r][c] = clip[r][c];
        }
    }
    out = Multiply(m, inverse);
    return true;
}

/// Whether camera . world is the draw's own matrix, to the rounding of floats.
inline bool Matches(const Double& camera, const Double& world, const Matrix& clip) {
    const Double made = Multiply(camera, world);
    for (int c = 0; c < 4; ++c) {
        double size = 0;
        for (int r = 0; r < 4; ++r) {
            size = std::max(size, std::fabs(double(clip[r][c])));
        }
        // The translation column is made of large terms that cancel.
        const double allowed = (c == 3 ? 2e-4 : 1e-4) * size + 1e-3 * (c == 3);
        for (int r = 0; r < 4; ++r) {
            if (!(std::fabs(made[r][c] - clip[r][c]) <= allowed + 1e-6)) {
                return false;
            }
        }
    }
    return true;
}

inline Double Wide(const Matrix& m) {
    Double out;
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            out[r][c] = m[r][c];
        }
    }
    return out;
}

/// Gauss-Jordan with partial pivots; false for a matrix without an inverse.
inline bool Invert(const Double& m, Double& out) {
    Double a = m;
    out = {};
    for (int i = 0; i < 4; ++i) out[i][i] = 1;
    for (int c = 0; c < 4; ++c) {
        int pivot = c;
        for (int r = c + 1; r < 4; ++r) {
            if (std::fabs(a[r][c]) > std::fabs(a[pivot][c])) pivot = r;
        }
        if (!(std::fabs(a[pivot][c]) > 1e-12)) return false;
        std::swap(a[c], a[pivot]);
        std::swap(out[c], out[pivot]);
        const double scale = 1 / a[c][c];
        for (int k = 0; k < 4; ++k) a[c][k] *= scale, out[c][k] *= scale;
        for (int r = 0; r < 4; ++r) {
            if (r == c) continue;
            const double f = a[r][c];
            for (int k = 0; k < 4; ++k) a[r][k] -= f * a[c][k], out[r][k] -= f * out[c][k];
        }
    }
    return true;
}

/// Whether the matrix is a view and a projection with nothing else in it: the last row is the view's unit
/// forward axis, and the first two are at right angles to it and to each other but for a small shift of the
/// picture. A camera worked out through a program that also scales its vertices is not.
inline bool PlainCamera(const Double& m) {
    const auto dot = [&](int a, int b) { return m[a][0] * m[b][0] + m[a][1] * m[b][1] + m[a][2] * m[b][2]; };
    const double x = dot(0, 0), y = dot(1, 1), w = dot(3, 3);
    if (!(std::fabs(w - 1) < 2e-3) || !(x > 1e-4) || !(y > 1e-4)) {
        return false;
    }
    return std::fabs(dot(0, 3)) < 0.02 * std::sqrt(x) && std::fabs(dot(1, 3)) < 0.02 * std::sqrt(y) &&
           std::fabs(dot(0, 1)) < 0.02 * std::sqrt(x * y);
}

/// Where a draw's vertices stand in the world by its own matrix, under this camera (`inverse` is the
/// camera's). False when this camera did not make the matrix: what is left after taking off the camera and
/// the copy's world matrix must be nothing, or a stretch and shift along the mesh's own axes (vertices
/// stored as integers). A turn left over is another view's.
inline bool Stands(const Double& inverse, const Double& world, const Matrix& clip, Double& out) {
    out = Multiply(inverse, Wide(clip));
    if (!(std::fabs(out[3][0]) < 1e-4 && std::fabs(out[3][1]) < 1e-4 && std::fabs(out[3][2]) < 1e-4 &&
          std::fabs(out[3][3] - 1) < 2e-2)) {
        return false;
    }
    out[3] = {0, 0, 0, 1};
    // out = world . own  ->  own = world^-1 . out
    Double back;
    if (!Invert(world, back)) {
        return false;
    }
    const Double own = Multiply(back, out);
    bool stretched = false;
    for (int r = 0; r < 3; ++r) {
        if (!(own[r][r] > 0)) return false;
        stretched |= std::fabs(own[r][r] - 1) > 2e-3;
        for (int c = 0; c < 3; ++c) {
            if (r != c && !(std::fabs(own[r][c]) <= 1e-3 * own[r][r])) return false;
        }
    }
    // Vertices used as they are have no shift either: one is another eye. (Floats put a matrix made far from
    // the origin off by a unit or so: the game's units are centimetres.)
    return stretched || (std::fabs(own[0][3]) < 5 && std::fabs(own[1][3]) < 5 && std::fabs(own[2][3]) < 5);
}

inline Matrix Single(const Double& m) {
    Matrix out;
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            out[r][c] = float(m[r][c]);
        }
    }
    return out;
}

/// Where clip x, y land in pixels (pixel = offset + scale * clip / w; a jitter of the drawn geometry is
/// part of the offsets), and where clip z / w lands in the depth buffer (depth = z_offset + z_scale * z / w).
struct View {
    float x_scale = 0, x_offset = 0, y_scale = 0, y_offset = 0;
    float z_scale = 1, z_offset = 0;
    uint32_t width = 0, height = 0; ///< pixels
    /// The same picture but for the jitter's part of a pixel.
    bool Same(const View& o) const {
        return x_scale == o.x_scale && y_scale == o.y_scale && z_scale == o.z_scale &&
               z_offset == o.z_offset && width == o.width && height == o.height &&
               std::fabs(x_offset - o.x_offset) <= 1.5f && std::fabs(y_offset - o.y_offset) <= 1.5f;
    }
};

/// What the test needs of a plain camera (PlainCamera).
struct Lens {
    std::array<double, 3> eye{};
    double focal = 0;           ///< pixels for one unit across at view distance 1, the larger of x and y
    double centre_x = 0, centre_y = 0; ///< pixel of the view axis
    double depth_a = 0, depth_b = 0;   ///< z / w = a + b / distance
};

inline bool LensOf(const Double& c, const View& view, Lens& out) {
    // The eye: clip x, y and w are all zero there.
    Double rows{};
    const int pick[3] = {0, 1, 3};
    for (int r = 0; r < 3; ++r) {
        for (int k = 0; k < 4; ++k) rows[r][k] = c[pick[r]][k];
    }
    rows[3] = {0, 0, 0, 1};
    Double inverse;
    if (!Invert(rows, inverse)) return false;
    for (int k = 0; k < 3; ++k) out.eye[k] = inverse[k][3];
    double sideways[2], along[2];
    for (int r = 0; r < 2; ++r) {
        along[r] = c[r][0] * c[3][0] + c[r][1] * c[3][1] + c[r][2] * c[3][2];
        double sum = 0;
        for (int k = 0; k < 3; ++k) {
            const double v = c[r][k] - along[r] * c[3][k];
            sum += v * v;
        }
        sideways[r] = std::sqrt(sum);
    }
    out.focal = std::max(std::fabs(view.x_scale) * sideways[0], std::fabs(view.y_scale) * sideways[1]);
    out.centre_x = view.x_offset + view.x_scale * along[0];
    out.centre_y = view.y_offset + view.y_scale * along[1];
    out.depth_a = c[2][0] * c[3][0] + c[2][1] * c[3][1] + c[2][2] * c[3][2];
    out.depth_b = c[2][3] - out.depth_a * c[3][3];
    return out.focal > 0 && std::isfinite(out.depth_a) && std::fabs(out.depth_b) > 1e-9;
}

constexpr uint32_t Block = 8; ///< pixels of a block of the picture, each way

/// The depth picture as view distances: the nearest and the farthest of each block, and of 2 x 2 of those
/// and so on.
class Pyramid {
public:
    struct Cell {
        float near, far;
    };
    /// `depths`: the smallest and the largest depth value of each block, row by row.
    void Build(const float* depths, const View& view, const Lens& lens) {
        width = view.width;
        height = view.height;
        levels.resize(0);
        Level first{(width + Block - 1) / Block, (height + Block - 1) / Block, {}};
        first.cells.resize(size_t(first.across) * first.down);
        const auto distance = [&](float depth) {
            const double z = (double(depth) - view.z_offset) / view.z_scale;
            const double w = lens.depth_b / (z - lens.depth_a);
            // At or past the far end: nothing there.
            return w > 0 && std::isfinite(w) ? float(w) : INFINITY;
        };
        for (size_t i = 0; i < first.cells.size(); ++i) {
            const float a = distance(depths[2 * i]), b = distance(depths[2 * i + 1]);
            first.cells[i] = {std::min(a, b), std::max(a, b)};
        }
        levels.push_back(std::move(first));
        while (levels.back().across > 1 || levels.back().down > 1) {
            const Level& low = levels.back();
            Level high{(low.across + 1) / 2, (low.down + 1) / 2, {}};
            high.cells.resize(size_t(high.across) * high.down, {INFINITY, 0.0f});
            for (uint32_t y = 0; y < low.down; ++y) {
                for (uint32_t x = 0; x < low.across; ++x) {
                    const Cell& c = low.cells[size_t(y) * low.across + x];
                    Cell& h = high.cells[size_t(y / 2) * high.across + x / 2];
                    h.near = std::min(h.near, c.near);
                    h.far = std::max(h.far, c.far);
                }
            }
            levels.push_back(std::move(high));
        }
    }
    /// Over the pixels [x0, x1) x [y0, y1), which lie inside the picture: at most 4 x 4 cells are read.
    [[nodiscard]] Cell Over(float x0, float y0, float x1, float y1) const {
        const uint32_t left = uint32_t(x0) / Block, top = uint32_t(y0) / Block;
        const uint32_t right = uint32_t(std::ceil(x1) - 1) / Block, bottom = uint32_t(std::ceil(y1) - 1) / Block;
        uint32_t level = 0;
        while (level + 1 < levels.size() &&
               ((right >> level) - (left >> level) > 3 || (bottom >> level) - (top >> level) > 3)) {
            ++level;
        }
        const Level& l = levels[level];
        Cell out{INFINITY, 0.0f};
        for (uint32_t y = top >> level; y <= bottom >> level; ++y) {
            for (uint32_t x = left >> level; x <= right >> level; ++x) {
                const Cell& c = l.cells[size_t(y) * l.across + x];
                out.near = std::min(out.near, c.near);
                out.far = std::max(out.far, c.far);
            }
        }
        return out;
    }
    uint32_t width = 0, height = 0;

private:
    struct Level {
        uint32_t across, down;
        std::vector<Cell> cells;
    };
    std::vector<Level> levels;
};

/// What has happened since the picture.
struct Since {
    float eye = 0;    ///< how far the eye went
    float moving = 0; ///< how far a thing in the world may have gone (people, carts): covered or covering
    float layer = 0;  ///< with the eye moved: farthest <= nearest * (1 + layer); 0: not asked
    bool still = false; ///< the camera is the picture's: what is past the picture is not on the screen now
};

/// What Judge found: hidden, or the first thing that kept the box.
enum class Why : uint32_t {
    Hidden,
    Outside, ///< reaches past the picture, or behind its eye
    TooNear, ///< something in the area (or the box) is no farther than the eye or a thing could have moved
    Margin,  ///< the widening did not settle
    Layer,   ///< the eye moved and the area holds more than one layer (only with `layer`)
    Shown,   ///< not behind the farthest of what covers: seen, or sky in the area
};

/// Whether the box (object space, clip = m . (p, 1) in the PICTURE's camera) is hidden. `grow`: taken
/// larger by this share of its size on each side. `margin`: the pixels it was widened by, for the counters.
inline Why JudgePoints(const Pyramid& picture, const View& view, const Lens& lens, const Double& m,
                       const std::array<float, 3>* points, size_t count, const Since& since,
                       float* margin = nullptr) {
    float x0 = INFINITY, y0 = INFINITY, x1 = -INFINITY, y1 = -INFINITY, near = INFINITY, far = 0;
    for (size_t at = 0; at < count; ++at) {
        const std::array<float, 3>& p = points[at];
        const auto row = [&](int r) { return float(m[r][0] * p[0] + m[r][1] * p[1] + m[r][2] * p[2] + m[r][3]); };
        const float w = row(3);
        if (!(w > 1.0f)) return Why::Outside; // at or behind the picture's eye
        const float x = view.x_offset + view.x_scale * row(0) / w;
        const float y = view.y_offset + view.y_scale * row(1) / w;
        if (!std::isfinite(x) || !std::isfinite(y)) return Why::Outside;
        x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x), y1 = std::max(y1, y);
        near = std::min(near, w);
        far = std::max(far, w);
    }
    const float d = since.eye, moved = since.moving;
    float shift = 1.0f; // a pixel for the sampling
    Pyramid::Cell cell{};
    for (int round = 0;; ++round) {
        float left = x0 - shift, top = y0 - shift, right = x1 + shift, bottom = y1 + shift;
        if (since.still) {
            left = std::max(left, 0.0f), top = std::max(top, 0.0f);
            right = std::min(right, float(view.width)), bottom = std::min(bottom, float(view.height));
            if (!(left < right && top < bottom)) return Why::Hidden; // off the screen altogether
        }
        // Whatever the picture did not see is drawn.
        if (!(left >= 0 && top >= 0 && right <= float(view.width) && bottom <= float(view.height))) {
            return Why::Outside;
        }
        cell = picture.Over(left, top, right, bottom);
        if (!(cell.near > 2 * d + 2 * moved + 1) || !(far > 2 * d)) return Why::TooNear;
        const float tx = float(std::max(std::fabs(left - lens.centre_x), std::fabs(right - lens.centre_x)) / lens.focal);
        const float ty = float(std::max(std::fabs(top - lens.centre_y), std::fabs(bottom - lens.centre_y)) / lens.focal);
        const float slant = std::sqrt(1 + tx * tx + ty * ty);
        const float eye = d > 0 ? d * std::max(0.0f, 1 / cell.near - 1 / far) * far / (far - d) : 0.0f;
        const float needed = 1.0f + float(lens.focal) * slant * (eye + 2 * moved / cell.near);
        if (needed <= shift + 0.5f) break;
        if (round == 3) return Why::Margin;
        shift = needed;
    }
    if (margin) *margin = shift;
    // Behind the farthest of what covers, by a little more than the rounding.
    if (!(cell.far * 1.002f + 1.0f < near - moved)) return Why::Shown;
    if (since.layer > 0 && d > 1.0f && !(cell.far <= cell.near * (1 + since.layer))) {
        return Why::Layer;
    }
    return Why::Hidden;
}

inline std::array<std::array<float, 3>, 8> Corners(const std::array<float, 3>& low,
                                                   const std::array<float, 3>& high, float grow) {
    std::array<std::array<float, 3>, 8> out;
    for (int corner = 0; corner < 8; ++corner) {
        for (int c = 0; c < 3; ++c) {
            const float more = grow * (high[c] - low[c]);
            out[corner][c] = corner >> c & 1 ? high[c] + more : low[c] - more;
        }
    }
    return out;
}

inline Why Judge(const Pyramid& picture, const View& view, const Lens& lens, const Double& m,
                 const std::array<float, 3>& low, const std::array<float, 3>& high, float grow,
                 const Since& since, float* margin = nullptr) {
    const auto corners = Corners(low, high, grow);
    return JudgePoints(picture, view, lens, m, corners.data(), corners.size(), since, margin);
}

/// The corners of what of the box lies in the view of `now` (clip = now . (p, 1)): its faces cut against the
/// four sides and the eye's plane, a hundredth wider than the view. Returns how many were written (at most
/// `Most`), 0 for a box wholly outside, or -1 when the eye may be inside the box (then what shows of it need
/// not reach its faces).
constexpr int Most = 6 * 9;
inline int InView(const Matrix& now, const std::array<float, 3>& low, const std::array<float, 3>& high, float grow,
                  std::array<float, 3>* out) {
    const auto corners = Corners(low, high, grow);
    // The eye: clip x, y and w are zero there.
    {
        const int rows[3] = {0, 1, 3};
        double a[3][3], b[3];
        for (int r = 0; r < 3; ++r) {
            for (int c = 0; c < 3; ++c) a[r][c] = now[rows[r]][c];
            b[r] = -now[rows[r]][3];
        }
        const auto det3 = [](const double m[3][3]) {
            return m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
                   m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
        };
        const double det = det3(a);
        if (!(std::fabs(det) > 1e-18)) return -1;
        bool inside = true;
        for (int c = 0; c < 3; ++c) {
            double t[3][3];
            std::memcpy(t, a, sizeof(t));
            for (int r = 0; r < 3; ++r) t[r][c] = b[r];
            const float eye = float(det3(t) / det);
            // (a tenth of the box around it, for the near plane in front of the eye)
            const float more = 0.1f * (corners[7][c] - corners[0][c]);
            inside &= eye >= corners[0][c] - more && eye <= corners[7][c] + more;
        }
        if (inside) return -1;
    }
    struct Vertex {
        std::array<float, 3> p;
        std::array<float, 3> clip; ///< x, y, w
    };
    Vertex all[8];
    for (int i = 0; i < 8; ++i) {
        all[i].p = corners[i];
        const int rows[3] = {0, 1, 3};
        for (int r = 0; r < 3; ++r) {
            const auto& m = now[rows[r]];
            all[i].clip[r] = m[0] * corners[i][0] + m[1] * corners[i][1] + m[2] * corners[i][2] + m[3];
        }
    }
    static constexpr int Faces[6][4] = {{0, 1, 3, 2}, {4, 6, 7, 5}, {0, 4, 5, 1}, {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 5, 7, 3}};
    const auto side = [](const Vertex& v, int plane) {
        const float w = v.clip[2], wide = 1.01f * w;
        switch (plane) {
        case 0: return w - 1.0f;
        case 1: return wide + v.clip[0];
        case 2: return wide - v.clip[0];
        case 3: return wide + v.clip[1];
        default: return wide - v.clip[1];
        }
    };
    int count = 0;
    for (const auto& face : Faces) {
        Vertex a[10], b[10];
        int n = 4;
        for (int i = 0; i < 4; ++i) a[i] = all[face[i]];
        for (int plane = 0; plane < 5 && n; ++plane) {
            int made = 0;
            for (int i = 0; i < n; ++i) {
                const Vertex &p = a[i], &q = a[(i + 1) % n];
                const float dp = side(p, plane), dq = side(q, plane);
                if (dp >= 0) b[made++] = p;
                if ((dp >= 0) != (dq >= 0)) {
                    const float t = dp / (dp - dq);
                    Vertex v;
                    for (int k = 0; k < 3; ++k) {
                        v.p[k] = p.p[k] + t * (q.p[k] - p.p[k]);
                        v.clip[k] = p.clip[k] + t * (q.clip[k] - p.clip[k]);
                    }
                    b[made++] = v;
                }
            }
            n = made;
            std::copy(b, b + n, a);
        }
        for (int i = 0; i < n; ++i) out[count++] = a[i].p;
    }
    return count;
}

/// Judge, and for a box that reaches past the picture: again with only what of it this frame's view holds
/// (what is past the picture and past the view does not matter). `now`: the box's matrix in this frame's
/// camera, `m`: in the picture's.
inline Why JudgeInView(const Pyramid& picture, const View& view, const Lens& lens, const Double& m,
                       const Matrix& now, const std::array<float, 3>& low, const std::array<float, 3>& high,
                       float grow, const Since& since, float* margin = nullptr) {
    const Why why = Judge(picture, view, lens, m, low, high, grow, since, margin);
    if (why != Why::Outside) return why;
    std::array<float, 3> points[Most];
    const int count = InView(now, low, high, grow, points);
    if (count < 0) return Why::Outside;
    if (count == 0) return Why::Hidden; // not in this view at all
    return JudgePoints(picture, view, lens, m, points, size_t(count), since, margin);
}

} // namespace BbHidden

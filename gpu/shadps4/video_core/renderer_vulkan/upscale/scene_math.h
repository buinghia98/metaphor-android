// SPDX-License-Identifier: GPL-2.0-or-later
// Matrices for scene upscaling, independent of title and of Vulkan (tests/test_scene_math.cpp).
// A Mat4 is in mathematical order for column vectors: m[row * 4 + col], out = M * in.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace Vulkan::Scene {

using Mat4 = std::array<float, 16>;

inline Mat4 Identity() {
    return {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
}
inline Mat4 Mul(const Mat4& a, const Mat4& b) {
    Mat4 r{};
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            for (int k = 0; k < 4; ++k) r[i * 4 + j] += a[i * 4 + k] * b[k * 4 + j];
    return r;
}
inline Mat4 Transpose(const Mat4& a) {
    Mat4 r{};
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) r[i * 4 + j] = a[j * 4 + i];
    return r;
}
inline std::array<float, 4> Transform(const Mat4& m, const std::array<float, 4>& v) {
    std::array<float, 4> r{};
    for (int i = 0; i < 4; ++i)
        for (int k = 0; k < 4; ++k) r[i] += m[i * 4 + k] * v[k];
    return r;
}
/// General inverse (Gauss-Jordan with partial pivoting, in double). False when singular.
inline bool Inverse(const Mat4& m, Mat4& out) {
    double a[4][8]{};
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) a[i][j] = m[i * 4 + j];
        a[i][4 + i] = 1.0;
    }
    for (int c = 0; c < 4; ++c) {
        int p = c;
        for (int r = c + 1; r < 4; ++r)
            if (std::abs(a[r][c]) > std::abs(a[p][c])) p = r;
        if (std::abs(a[p][c]) < 1e-12) return false;
        std::swap(a[p], a[c]);
        const double inv = 1.0 / a[c][c];
        for (double& v : a[c]) v *= inv;
        for (int r = 0; r < 4; ++r) {
            if (r == c) continue;
            const double f = a[r][c];
            for (int j = 0; j < 8; ++j) a[r][j] -= f * a[c][j];
        }
    }
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) out[i * 4 + j] = float(a[i][4 + j]);
    return true;
}
inline bool Finite(const Mat4& m) {
    return std::all_of(m.begin(), m.end(), [](float v) { return std::isfinite(v); });
}
inline bool Near(const Mat4& a, const Mat4& b, float tolerance) {
    for (int i = 0; i < 16; ++i)
        if (!(std::abs(a[i] - b[i]) <= tolerance)) return false;
    return true;
}
/// A rigid view matrix: rotation rows of length 1, last row 0 0 0 1.
inline bool IsView(const Mat4& v) {
    if (!Finite(v) || std::abs(v[12]) > 1e-4f || std::abs(v[13]) > 1e-4f ||
        std::abs(v[14]) > 1e-4f || std::abs(v[15] - 1.0f) > 1e-4f)
        return false;
    for (int r = 0; r < 3; ++r) {
        const float len = v[r * 4] * v[r * 4] + v[r * 4 + 1] * v[r * 4 + 1] +
                          v[r * 4 + 2] * v[r * 4 + 2];
        if (std::abs(len - 1.0f) > 2e-3f) return false;
    }
    return true;
}
/// A perspective projection for column vectors: clip.w = +-z, x and y scaled (an off-centre
/// third column is allowed). Orthographic matrices (shadows of a sun, UI) are not one.
inline bool IsPerspective(const Mat4& p) {
    const auto zero = [](float v) { return std::abs(v) < 1e-5f; };
    return Finite(p) && zero(p[12]) && zero(p[13]) && std::abs(std::abs(p[14]) - 1.0f) < 1e-4f &&
           zero(p[15]) && std::abs(p[0]) > 0.05f && std::abs(p[5]) > 0.05f && zero(p[1]) &&
           zero(p[3]) && zero(p[4]) && zero(p[7]) && zero(p[8]) && zero(p[9]) &&
           std::abs(p[11]) > 1e-6f;
}

/// The camera of one frame.
struct Camera {
    Mat4 view = Identity();
    Mat4 proj = Identity();
    bool valid = false;
};

/// How NDC z becomes the depth buffer's value: depth = ndc_z * scale + offset (the viewport),
/// with NDC z running from `ndc_near_min` (0 for D3D clip space, -1 for GL) to 1.
struct DepthMapping {
    float scale = 1.0f, offset = 0.0f, ndc_min = 0.0f;
};

/// Near and far plane distances and whether the nearer surface has the larger depth value.
struct DepthRange {
    float near_plane = 0.1f, far_plane = 10000.0f;
    bool reversed = false, infinite = false;
};

inline DepthRange RangeOf(const Mat4& proj, const DepthMapping& map) {
    // clip.z = a z + b, clip.w = s z (s = +-1); at view distance d = s z: ndc = a / s + b / d.
    const float a = proj[10], b = proj[11], s = proj[14];
    DepthRange r;
    const float base = a / s;
    // ndc falls with distance when b > 0: the near plane is then at ndc 1.
    const bool ndc_reversed = b > 0.0f;
    const float near_ndc = ndc_reversed ? 1.0f : map.ndc_min;
    const float far_ndc = ndc_reversed ? map.ndc_min : 1.0f;
    const float near_d = b / (near_ndc - base);
    const float far_d = b / (far_ndc - base);
    r.near_plane = std::abs(near_d);
    r.infinite = !std::isfinite(far_d) || far_d <= 0.0f || std::abs(far_ndc - base) < 1e-7f;
    r.far_plane = r.infinite ? 1e6f : far_d;
    r.reversed = ndc_reversed != (map.scale < 0.0f);
    return r;
}

/// Current clip coordinates (unjittered) to the previous frame's: P' V' V^-1 P^-1.
inline bool Reprojection(const Camera& current, const Camera& previous, Mat4& out) {
    Mat4 inv_view, inv_proj;
    if (!current.valid || !previous.valid || !Inverse(current.view, inv_view) ||
        !Inverse(current.proj, inv_proj))
        return false;
    // PORT-PAD3: a camera at rest moves nothing: exactly the identity (the products leave a drift that every frame of
    // history adds up), and between two cameras the large world translations cancel in double, not in float.
    if (current.view == previous.view && current.proj == previous.proj) {
        out = Identity();
        return true;
    }
    using Wide = std::array<double, 16>;
    const auto wide = [](const Mat4& m) {
        Wide r{};
        for (int i = 0; i < 16; ++i) r[i] = m[i];
        return r;
    };
    const auto mul = [](const Wide& a, const Wide& b) {
        Wide r{};
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 4; ++j)
                for (int k = 0; k < 4; ++k) r[i * 4 + j] += a[i * 4 + k] * b[k * 4 + j];
        return r;
    };
    // The inverse of a rigid view exactly in double: R^T, -R^T t (IsView has checked it; anything else: the general one).
    Wide back = wide(inv_view);
    if (IsView(current.view)) {
        const Wide v = wide(current.view);
        back = {v[0], v[4], v[8], 0, v[1], v[5], v[9], 0, v[2], v[6], v[10], 0, 0, 0, 0, 1};
        for (int i = 0; i < 3; ++i) {
            back[i * 4 + 3] = -(back[i * 4] * v[3] + back[i * 4 + 1] * v[7] + back[i * 4 + 2] * v[11]);
        }
    }
    const Wide all = mul(mul(wide(previous.proj), mul(wide(previous.view), back)), wide(inv_proj));
    for (int i = 0; i < 16; ++i) out[i] = float(all[i]);
    return Finite(out);
}

/// A cut in a cutscene: the camera jumped further or turned more than a frame of play can.
inline bool CameraCut(const Camera& a, const Camera& b, float distance, float degrees) {
    Mat4 ia, ib;
    if (!a.valid || !b.valid || !Inverse(a.view, ia) || !Inverse(b.view, ib)) return false;
    const float dx = ia[3] - ib[3], dy = ia[7] - ib[7], dz = ia[11] - ib[11];
    const float cosine = a.view[8] * b.view[8] + a.view[9] * b.view[9] + a.view[10] * b.view[10];
    return std::sqrt(dx * dx + dy * dy + dz * dz) > distance ||
           cosine < std::cos(degrees * 3.14159265f / 180.0f);
}

/// Halton(2, 3) sub-pixel offsets in (-0.5, 0.5); index starts at 1.
inline float Halton(uint32_t index, uint32_t base) {
    float f = 1.0f, result = 0.0f;
    for (uint32_t i = index; i > 0; i /= base) {
        f /= float(base);
        result += f * float(i % base);
    }
    return result;
}
/// 8 phases at native size, times the area ratio (FSR 2's rule).
inline uint32_t JitterPhases(uint32_t render_width, uint32_t output_width) {
    const float ratio = float(output_width) / float(std::max(1u, render_width));
    return uint32_t(std::max(1.0f, std::round(8.0f * ratio * ratio)));
}

/// Finds a camera in the bytes of a bound constant buffer. Two layouts of the engine that draws
/// Metaphor (names and offsets from the shaders' own reflection; the values are checked, so a
/// wrong layout finds nothing):
///   view-projection block (vertex): mtxViewProj 0, mtxView 64, mtxInvView 128, eye 192, fovy 204
///   system block (pixel): resolution 0, 1/resolution 8, mtxView 16, mtxInvView 80, mtxProj 144,
///                         mtxInvProj 208, invProjParams 272
/// Either may store each register as a row or as a column.
inline bool LoadMatrix(const float* data, size_t at, bool transposed, Mat4& m) {
    std::memcpy(m.data(), data + at, sizeof(m));
    if (transposed) m = Transpose(m);
    return Finite(m);
}
inline bool CameraFromViewProjBlock(const float* data, size_t floats, Camera& out) {
    if (floats < 52) return false;
    for (const bool transposed : {false, true}) {
        Mat4 vp, view, inv_view, inverse_view;
        if (!LoadMatrix(data, 0, transposed, vp) || !LoadMatrix(data, 16, transposed, view) ||
            !LoadMatrix(data, 32, transposed, inv_view) || !IsView(view) ||
            !Inverse(view, inverse_view) || !Near(inverse_view, inv_view, 2e-2f))
            continue;
        // The eye is the translation of the inverse view.
        const float eye[3] = {data[48], data[49], data[50]};
        bool eye_ok = true;
        for (int i = 0; i < 3; ++i)
            eye_ok &= std::abs(eye[i] - inverse_view[i * 4 + 3]) <=
                      1e-2f + 1e-4f * std::abs(eye[i]);
        if (!eye_ok) continue;
        Mat4 proj = Mul(vp, inverse_view);
        // Rounding of large translations leaves small values where zeros belong.
        for (const int i : {1, 3, 4, 7, 8, 9, 12, 13, 15})
            if (std::abs(proj[i]) < 2e-3f) proj[i] = 0.0f;
        if (!IsPerspective(proj)) continue;
        out = {view, proj, true};
        return true;
    }
    return false;
}
inline bool CameraFromSystemBlock(const float* data, size_t floats, Camera& out) {
    if (floats < 68) return false;
    const float w = data[0], h = data[1];
    if (!(w >= 64 && w <= 8192 && h >= 64 && h <= 8192) || std::abs(w * data[2] - 1.0f) > 1e-3f ||
        std::abs(h * data[3] - 1.0f) > 1e-3f)
        return false;
    for (const bool transposed : {false, true}) {
        Mat4 view, inv_view, proj, inv_proj;
        if (!LoadMatrix(data, 4, transposed, view) || !LoadMatrix(data, 20, transposed, inv_view) ||
            !LoadMatrix(data, 36, transposed, proj) || !LoadMatrix(data, 52, transposed, inv_proj) ||
            !IsView(view) || !IsPerspective(proj) || !Near(Mul(view, inv_view), Identity(), 2e-2f) ||
            !Near(Mul(proj, inv_proj), Identity(), 2e-2f))
            continue;
        out = {view, proj, true};
        return true;
    }
    return false;
}

} // namespace Vulkan::Scene

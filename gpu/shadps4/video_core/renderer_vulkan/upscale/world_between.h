// SPDX-License-Identifier: GPL-2.0-or-later
// PORT-PAD3 Where a word or a bubble of Metaphor's world stands half-way between the last real frame and this one, for the
// generated frame (vk_world_layer.h). Plain arithmetic: tests/test_world_between.cpp.
//
// Its vertex programs do no more than clip = M * vertex (Knows): so the half-way place is another M. Last frame's M is that
// of the same draw then; for one that was not there, the camera's movement on what stands still in the world.
#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <vector>

namespace Vulkan {

class WorldBetween {
public:
    using Mat = std::array<float, 16>; ///< rows; a column vector on the right
    enum class How {
        Own,    ///< by its own last place
        Camera, ///< as a thing that stands still
        Stays,  ///< not known, or too far: this frame's place
    };
    struct Placed {
        Mat clip{};
        How how = How::Stays;
        std::array<float, 2> now{}, before{}, between{}; ///< the mesh's origin, -1 to 1 over the screen
    };
    static constexpr float MostStep = 100.0f; ///< centimetres off the expected place, a frame: more is another object
    static constexpr float MostMove = 0.7f;   ///< of -1 to 1 on the screen
    static constexpr size_t MostDraws = 256;

    /// The vertex programs known to take their position from the first constant buffer: world matrix, then M.
    static constexpr bool Knows(uint64_t vertex_program) {
        return vertex_program == 0xfc529abd || vertex_program == 0x25a46004 || vertex_program == 0x3257e1c4 ||
               vertex_program == 0xc632cc78 || vertex_program == 0x19a5d2f1;
    }

    /// Another real frame begins; what the ended one had is the last frame now.
    void NextFrame() {
        last.swap(now);
        now.clear();
        last_camera = now_camera;
        now_camera.reset();
    }

    Placed Place(uint64_t vs, uint64_t ps, uint32_t count, const Mat& world, const Mat& clip) {
        Placed out{.clip = clip};
        Draw draw{.vs = vs, .ps = ps, .count = count, .at = {world[3], world[7], world[11]}, .clip = clip};
        const auto own = Camera(world, clip);
        if (!now_camera) now_camera = own;

        Draw* found = nullptr;
        float least = MostStep * MostStep;
        for (auto& d : last) {
            if (d.taken || d.vs != vs || d.ps != ps || d.count != count) continue;
            float far = 0.0f;
            for (int i = 0; i < 3; ++i) {
                const float off = draw.at[i] - (d.at[i] + d.step[i]);
                far += off * off;
            }
            if (far < least) {
                least = far;
                found = &d;
            }
        }
        std::optional<Mat> then;
        if (found) {
            found->taken = true;
            for (int i = 0; i < 3; ++i) draw.step[i] = draw.at[i] - found->at[i];
            then = found->clip;
            out.how = How::Own;
        } else if (last_camera && own) {
            Mat m{};
            for (int r = 0; r < 4; ++r) {
                for (int c = 0; c < 4; ++c) {
                    double sum = 0.0;
                    for (int k = 0; k < 4; ++k) sum += (*last_camera)[r * 4 + k] * double(world[k * 4 + c]);
                    m[r * 4 + c] = float(sum);
                }
            }
            then = m;
            out.how = How::Camera;
        }
        if (now.size() < MostDraws) now.push_back(draw);

        const float w = clip[15];
        if (!(w > Near)) {
            out.how = How::Stays;
            return out;
        }
        out.now = out.before = out.between = {clip[3] / w, clip[7] / w};
        if (!then) return out;
        const float w_then = (*then)[15];
        if (w_then > Near) out.before = {(*then)[3] / w_then, (*then)[7] / w_then};
        if (!(w_then > Near) || !(std::abs(out.now[0] - out.before[0]) < MostMove) ||
            !(std::abs(out.now[1] - out.before[1]) < MostMove)) {
            out.how = How::Stays;
            return out;
        }
        // A matrix times a number is the same place. With the same w both weigh the same: the middle on the screen, not
        // nearer to the place that is farther from the camera.
        const float scale = w / w_then;
        for (int i = 0; i < 16; ++i) out.clip[i] = 0.5f * (clip[i] + scale * (*then)[i]);
        out.between = {out.clip[3] / out.clip[15], out.clip[7] / out.clip[15]};
        return out;
    }

private:
    static constexpr float Near = 1.0f;
    using Wide = std::array<double, 16>;
    struct Draw {
        uint64_t vs = 0, ps = 0;
        uint32_t count = 0;
        std::array<float, 3> at{}, step{}; ///< in the world, and since the frame before
        Mat clip{};
        bool taken = false;
    };
    std::vector<Draw> last, now;
    std::optional<Wide> last_camera, now_camera; ///< world to clip

    /// M without the object's own part: M * inverse(world).
    static std::optional<Wide> Camera(const Mat& w, const Mat& clip) {
        const double a = w[0], b = w[1], c = w[2], d = w[4], e = w[5], f = w[6], g = w[8], h = w[9], i = w[10];
        const double det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
        if (!(std::abs(det) > 1e-9) || !std::isfinite(det) || w[12] != 0.0f || w[13] != 0.0f || w[14] != 0.0f ||
            w[15] != 1.0f) {
            return {};
        }
        const std::array<double, 9> n{(e * i - f * h) / det, (c * h - b * i) / det, (b * f - c * e) / det,
                                      (f * g - d * i) / det, (a * i - c * g) / det, (c * d - a * f) / det,
                                      (d * h - e * g) / det, (b * g - a * h) / det, (a * e - b * d) / det};
        Wide out{};
        for (int r = 0; r < 4; ++r) {
            const float* m = &clip[r * 4];
            for (int k = 0; k < 3; ++k) out[r * 4 + k] = m[0] * n[k] + m[1] * n[3 + k] + m[2] * n[6 + k];
            out[r * 4 + 3] = m[3] - (out[r * 4] * w[3] + out[r * 4 + 1] * w[7] + out[r * 4 + 2] * w[11]);
        }
        return out;
    }
};

} // namespace Vulkan

// SPDX-License-Identifier: GPL-2.0-or-later
// bbport BB_SHADOW_CULL (docs/mt/perf.md): a shadow caster whose box is wholly beside a
// cascade's light volume is not recorded at all. The idea, and the check that every draw left
// out covers no sample, are MetaphorCPU's (github.com/SukaMii, MIT), a mod of the PC program;
// no code of it is here. Pure parts, tests/test_shadow_cull.cpp.
#pragma once

#include <algorithm>
#include <cmath>

#include "video_core/renderer_vulkan/vk_geom_bounds.h"

namespace BbShadow {

enum class Mode { Off, On, Verify };

/// Only the sides: a caster nearer the light or beyond the volume's depth may still cast into it.
inline bool Beside(const BbGeom::Matrix& light_from_object, const BbGeom::Box& box,
                   bool minus_w_near) {
    using namespace BbGeom;
    return OutsidePlanes(light_from_object, box, minus_w_near) & (Left | Right | Bottom | Top);
}

/// World units a map's side covers, from the light matrix (s8 of the shadow programs: clip c is
/// m[4c] + m[4c+1..4c+3] . world).
inline float Side(const BbGeom::Constants& m) {
    const float row = std::sqrt(m[1] * m[1] + m[2] * m[2] + m[3] * m[3]);
    return row > 0 ? 2.0f / row : 0.0f;
}

/// What changed of a map's light matrix since the frame before: the shift in texels of a map
/// `size` wide, and whether it turned or changed scale at all.
struct Step {
    float texels = 0;
    bool turned = false;
};
inline Step Between(const BbGeom::Constants& before, const BbGeom::Constants& now, float size) {
    Step step;
    for (int c = 0; c < 2; ++c) {
        step.texels = std::max(step.texels, std::fabs(now[4 * c] - before[4 * c]) * size * 0.5f);
        for (int k = 1; k < 4; ++k) {
            const float scale = std::fabs(before[4 * c + k]) + 1e-12f;
            step.turned |= std::fabs(now[4 * c + k] - before[4 * c + k]) > 1e-5f * scale + 1e-12f;
        }
    }
    return step;
}

} // namespace BbShadow

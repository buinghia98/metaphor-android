// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <array>
#include <vulkan/vulkan.hpp>

#include "common/types.h"

namespace Shader {
struct Info;
}
namespace Shader::Gcn {
struct FetchShaderData;
}

namespace Vulkan {

struct DynamicState;

/// bbport BB_PASS_PROBE: what the G-buffer pass's time goes into. Measuring only: the picture is
/// wrong. BB_PASS_PROBE=<mode>, or BB_PASS_PROBE_FILE=<file> holding the mode, read about once a
/// second. Modes: stats (nothing changed, the report only), scissor, discard, nofs, onetarget,
/// tiny, compact (scissor, and each indexed draw's indices replaced by as many that name 256
/// vertices in order: the same draws and vertex program runs, next to nothing fetched from memory);
/// anything else is off.
namespace PassProbe {

enum class Mode : u32 { Off, Stats, Scissor, Discard, NoFs, OneTarget, Tiny, Compact };

bool Enabled(); ///< either variable is set
Mode Current();

/// The mode's part of the dynamic state of a G-buffer draw, before it is committed.
void Apply(DynamicState& state, bool color_masks_dynamic);

/// What a G-buffer draw is made of, for the report.
struct DrawFacts {
    const Shader::Info* vs;
    const Shader::Info* ps;
    const Shader::Gcn::FetchShaderData* fetch;
    const DynamicState* dynamic;
    u32 indices, instances;
    u8 written_targets; ///< attachments with a write mask
    u8 targets;
    bool blend;
};
void Draw(const DrawFacts& facts);

/// The screen rectangle of a draw's box in pixels (negative: not known) and its triangles.
void Box(float pixels, u32 triangles);

} // namespace PassProbe
} // namespace Vulkan

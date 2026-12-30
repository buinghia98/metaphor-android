// SPDX-License-Identifier: GPL-2.0-or-later
// bbport BB_PIPE_STATS=1 (diagnostics): what differs where the pipeline changes between two
// draws of one render pass, every five seconds as averages per frame.
#pragma once

#include "common/types.h"

namespace Vulkan {

class GraphicsPipeline;

namespace PipeStats {
bool On();
/// A draw about to be recorded; `pass` changes with each render pass begun.
void Draw(const GraphicsPipeline& pipeline, u64 pass);
} // namespace PipeStats

} // namespace Vulkan

// SPDX-License-Identifier: GPL-2.0-or-later
// bbport: smoke at half size switched while the game runs (bbport_live.h). -1: as started, 0 off, 1 on.
#pragma once

#include <atomic>

namespace Vulkan::SoftHalfLive {
inline std::atomic<int> on{-1};
}

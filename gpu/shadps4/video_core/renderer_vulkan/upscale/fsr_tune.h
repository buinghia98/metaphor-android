// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <atomic>
namespace Vulkan::FsrTune {
/// PORT-PAD3: FSR 3.1's velocityFactor for the next dispatch (fsr_tune.cpp); below 0: as it is.
extern std::atomic<float> velocity;
}

// SPDX-License-Identifier: GPL-2.0-or-later
// c++ -std=c++20 -Igpu/shadps4 tests/test_skip_ps.cpp
#include <cstdio>
#include "video_core/renderer_vulkan/bb_skip_ps.h"

int main() {
    using V = std::vector<uint64_t>;
    const bool ok = BbSkipPs::Parse("93937085,0x95af98b1\n c79898b2 ") == V{0x93937085, 0x95af98b1, 0xc79898b2} &&
                    BbSkipPs::Parse("") == V{} && BbSkipPs::Parse("0 12 none\n") == V{};
    std::puts(ok ? "skip ps: PASS" : "skip ps: FAIL");
    return !ok;
}

// SPDX-License-Identifier: GPL-2.0-or-later
// BB_SUBMIT_EVERY's decision (vk_submit_pace.h).
// c++ -std=c++20 -Igpu/shadps4 tests/test_submit_pace.cpp -o /tmp/t && /tmp/t
#undef NDEBUG
#include <cassert>
#include <cstdio>

#include "video_core/renderer_vulkan/vk_submit_pace.h"

using namespace SubmitPace;

int main() {
    // Bloodborne: nothing unless asked for.
    assert(Settings::From(nullptr, nullptr, nullptr, false).most == 0);
    const Settings on = Settings::From(nullptr, nullptr, nullptr, true);
    assert(on.most == 1200 && on.hungry == 150 && on.by_cost);
    const Settings counted = Settings::From(nullptr, nullptr, "0", true);
    assert(counted.most == 300 && counted.hungry == 0 && !counted.by_cost);
    assert(Settings::From("800", nullptr, "0", true).most == 800);
    assert(Settings::From("0", nullptr, nullptr, true).most == 0);

    int asked = 0;
    bool chip_idle = false;
    const auto idle = [&] {
        ++asked;
        return chip_idle;
    };
    Pace pace{on};
    for (int i = 0; i < 100; ++i) pace.Draw(300, 1);
    assert(!pace.Due(idle) && asked == 0); // too little even for a hungry chip
    for (int i = 0; i < 100; ++i) pace.Draw(300, 1);
    for (int i = 0; i < 8; ++i) assert(!pace.Due(idle));
    assert(asked == 2); // a busy chip, asked every fourth time
    chip_idle = true;
    int due = 0;
    for (int i = 0; i < 4; ++i) due += pace.Due(idle);
    assert(due == 1);
    pace.Submitted();
    assert(pace.Waiting() == 0 && !pace.Due(idle));
    // A large draw and a full-screen pass weigh as what they are.
    assert(DrawCost(81920, 1) == 11 && DrawCost(3, 1) == 32 && DrawCost(6, 100) > 1);
    chip_idle = false;
    for (int i = 0; i < 38; ++i) pace.Draw(3, 1);
    assert(pace.Due(idle));
    Pace off{Settings::From("0", nullptr, nullptr, true)};
    off.Draw(1000000, 1000);
    assert(!off.Due(idle));
    std::puts("submit pace: ok");
}

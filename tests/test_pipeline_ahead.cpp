// SPDX-License-Identifier: GPL-3.0-or-later
// Host test of vk_pipeline_ahead.h: the order of compiles at the gate, the warm-up list, the
// counters.
//   clang++ -std=c++20 -UNDEBUG -Wall -Wextra -Werror -Igpu/shadps4 tests/test_pipeline_ahead.cpp
// or ninja -C out/gpu pipeline-ahead-test && out/gpu/pipeline-ahead-test

#include <cstdio>
#include <string_view>
#include <thread>

#include "video_core/renderer_vulkan/vk_pipeline_ahead.h"

using namespace Vulkan;
using namespace std::chrono_literals;

namespace {

int failures = 0;

void Expect(bool cond, std::string_view what) {
    if (!cond) {
        ++failures;
        std::fprintf(stderr, "FAIL: %.*s\n", int(what.size()), what.data());
    }
}

void WaitFor(CompileGate& gate, std::size_t waiters) {
    while (gate.Waiting() != waiters) {
        std::this_thread::sleep_for(1ms);
    }
}

/// Holds the gate, lets two threads queue (the lower one first), releases: who went first?
std::vector<int> Order(CompileLevel first, CompileLevel second, bool raise_first) {
    CompileGate gate;
    CompileLevelRef draw{std::uint8_t(CompileLevel::Draw)};
    CompileLevelRef a{std::uint8_t(first)}, b{std::uint8_t(second)};
    std::vector<int> order; // written while the gate is held
    gate.lock(draw);
    const auto run = [&](CompileLevelRef& level, int id) {
        gate.lock(level);
        order.push_back(id);
        gate.unlock();
    };
    std::thread one{[&] { run(a, 1); }};
    WaitFor(gate, 1);
    std::thread two{[&] { run(b, 2); }};
    WaitFor(gate, 2);
    Expect(!gate.try_lock(), "try_lock while held");
    if (raise_first) {
        RaiseLevel(a, CompileLevel::Draw);
        gate.Poke();
    }
    gate.unlock();
    one.join();
    two.join();
    return order;
}

} // namespace

int main() {
    for (int i = 0; i < 20; ++i) {
        Expect(Order(CompileLevel::Background, CompileLevel::Draw, false) == std::vector{2, 1},
               "the GPU thread goes before the warm-up");
        Expect(Order(CompileLevel::Background, CompileLevel::Soon, false) == std::vector{2, 1},
               "a left out draw goes before the warm-up");
        Expect(Order(CompileLevel::Background, CompileLevel::Soon, true) == std::vector{1, 2},
               "a warm-up job now waited for goes first");
    }
    {
        CompileGate gate;
        Expect(gate.try_lock(), "try_lock of a free gate");
        Expect(!gate.try_lock(), "not twice");
        gate.unlock();
        CompileLevelRef level{std::uint8_t(CompileLevel::Draw)};
        RaiseLevel(level, CompileLevel::Background);
        Expect(level.load() == std::uint8_t(CompileLevel::Draw), "a level never goes down");
    }
    {
        const std::vector<std::uint64_t> used{5, 3, 5}, previous{1, 3, 2};
        Expect(RecentList(used, previous, 16) == std::vector<std::uint64_t>{5, 3, 1, 2},
               "first use order, then the old list, once each");
        Expect(RecentList(used, previous, 3) == std::vector<std::uint64_t>{5, 3, 1}, "capped");
        Expect(RecentList({}, previous, 16) == previous, "nothing drawn yet: the old list");
    }
    {
        PipelineStats stats;
        Expect(stats.Activity() == 0, "nothing to print at first");
        stats.NoteWait(40ms);
        stats.NoteTranslated(3ms);
        ++stats.play_waited;
        Expect(stats.Activity() == 2, "something to print");
        const std::string first = stats.Line();
        Expect(first.find("longest wait 40.0 ms (40.0 since") != std::string::npos, "longest");
        stats.NoteWait(5ms);
        const std::string second = stats.Line();
        Expect(second.find("longest wait 40.0 ms (5.0 since") != std::string::npos,
               "longest since the last line");
        Expect(second.find("45 ms in all; 1 shaders translated in 3 ms") != std::string::npos,
               "totals");
    }
    std::printf("%s\n", failures ? "FAILED" : "pipeline-ahead: all passed");
    return failures != 0;
}

// SPDX-License-Identifier: GPL-2.0-or-later
// The sampling profiler's parts that need no device (gpu/shim/bbport_sample.h): the frame walk and the
// report. c++ -std=c++20 -Igpu/shim tests/test_sample.cpp -o /tmp/t && /tmp/t
#include <cassert>
#include <cstdio>
#include <map>

#include "bbport_sample.h"

int main() {
    using namespace BbSample;
    // Two frame records above sp, the last one's caller is 0.
    const std::map<std::uint64_t, std::pair<std::uint64_t, std::uint64_t>> memory = {
        {0x1010, {0x1100, 0x40008}}, {0x1100, {0, 0x40104}}};
    const auto read = [&](std::uint64_t at, std::uint64_t* out) {
        const auto it = memory.find(at);
        if (it == memory.end()) {
            return false;
        }
        out[0] = it->second.first;
        out[1] = it->second.second;
        return true;
    };
    std::uint64_t pc[MaxFrames];
    assert(Walk(0x40200, 0x1010, 0x1000, pc, MaxFrames, read) == 3);
    assert(pc[0] == 0x40200 && pc[1] == 0x40004 && pc[2] == 0x40100);
    assert(Walk(0x40200, 0x1010, 0x1000, pc, 2, read) == 2);
    // A frame pointer below the stack pointer, unaligned or unreadable: the pc alone.
    assert(Walk(1, 0x800, 0x1000, pc, MaxFrames, read) == 1);
    assert(Walk(1, 0x1011, 0x1000, pc, MaxFrames, read) == 1);
    assert(Walk(1, 0x2000, 0x1000, pc, MaxFrames, read) == 1);

    const std::vector<Module> modules = {{0x40000, 0x50000, "lib.so"}};
    const std::string text =
        Format("bb:DrawRec", 12.5, {{0x40200, 0x40004}, {0x90000}, {0x40200, 0x40004}}, modules);
    assert(text == "T\tbb:DrawRec\t3\t12.5\nS\t2\t0:200 0:4\nS\t1\t?:90000\n");
    assert(FormatCpus({7, 3, 7}) == "C\t3:1 7:2\n");
    std::puts("sample: ok");
}

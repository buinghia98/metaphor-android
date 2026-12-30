// SPDX-License-Identifier: GPL-2.0-or-later
// The measuring mode's collection and log on the host:
//   c++ -std=c++20 -Igpu/shim tests/test_bbperf.cpp gpu/shim/bbport_perf.cpp -o out/test_bbperf
//   out/test_bbperf <folder> && tools/perf_report.py <folder>/perf.log
#include <cassert>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include "bbport_perf.h"

using namespace BbPerf;

static const char* dir_env;
static const char* Env(const char* name) {
    return std::strcmp(name, "BB_GPU_USER_DIR") == 0 ? dir_env : nullptr;
}

int main(int argc, char** argv) {
    assert(argc == 2);
    dir_env = argv[1];
    const Config config = Config::FromEnv(true, Env);
    assert(config.on && config.sample == 8 && config.log == std::string{argv[1]} + "/perf.log");
    assert(config.trigger == std::string{argv[1]} + "/perf.dump");
    assert(!Config::FromEnv(false, Env).on);
    std::filesystem::remove(config.log);

    // Counting only while a frame is sampled.
    Add(Draws, 5);
    assert(Take()[Draws] == 0);
    counting = true;
    Add(Draws, 5);
    assert(Take()[Draws] == 5 && Take()[Draws] == 0);

    // Depth: stored, then cleared unread, is dead; read in between, it is not.
    DepthPass(1, true, 100);
    DepthPass(1, true, 100);
    assert(Take()[DeadDepthBytes] == 100);
    DepthRead(1);
    DepthPass(1, true, 100);
    assert(Take()[DeadDepthBytes] == 0);
    DepthPass(1, false, 100);
    assert(Take()[DeadDepthBytes] == 0);

    Report report{config};
    auto now = Report::Clock::now();
    assert(!report.Frame(33, now)); // the first frame only opens the window
    std::ofstream{config.trigger} << "";
    Counts counts{};
    counts[Draws] = 10;
    counts[StoreBytes] = 8 << 20;
    report.Name(1, "pass A");
    report.Name(2, "dispatch B");
    bool written = false;
    for (int frame = 0; frame < 400 && !written; ++frame) {
        now += std::chrono::milliseconds(33);
        report.Segment(1, 20, counts);
        report.Segment(2, 5, Counts{});
        report.SampledFrame();
        written = report.Frame(33, now);
    }
    assert(written && !std::filesystem::exists(config.trigger));
    std::stringstream text;
    text << std::ifstream{config.log}.rdbuf();
    const std::string log = text.str();
    assert(log.find("W\t") != std::string::npos);
    assert(log.find("S\t20.0000\t1.00\tdraws=10 store_b=8.38861e+06\tpass A") != std::string::npos);
    assert(log.find("D\t1\t5.0000\t-\tdispatch B") != std::string::npos);
    std::puts("ok");
}

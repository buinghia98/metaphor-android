// SPDX-License-Identifier: GPL-2.0-or-later
// bbport: a sampling profiler for the renderer's own threads, for a device without simpleperf. Touch
// <user>/sample.go while the game runs: for BB_CPU_SAMPLE_SECONDS (10) each thread named in
// BB_CPU_SAMPLE_THREADS is interrupted BB_CPU_SAMPLE_HZ (499) times per second of its own CPU time and its
// stack and CPU noted; <user>/sample.txt then holds them as module offsets (tools/mt/sample_report.py names them
// with the unstripped libraries). Without the file nothing is interrupted. BB_CPU_SAMPLE=0: no watcher.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

namespace BbSample {

constexpr int MaxFrames = 24;
using Stack = std::vector<std::uint64_t>; ///< program counters, innermost first

/// Follows the chain of frame records (x29: {caller's x29, return address}). `read` copies 16 bytes at an
/// address and says whether it could: the chain of a frame without a record may lead anywhere.
template <typename Read>
int Walk(std::uint64_t pc, std::uint64_t fp, std::uint64_t sp, std::uint64_t* out, int max, Read&& read) {
    int n = 0;
    out[n++] = pc;
    std::uint64_t last = sp;
    while (n < max && fp >= last && fp - sp < (64ull << 20) && (fp & 7) == 0) {
        std::uint64_t record[2];
        if (!read(fp, record) || record[1] < 0x1000) {
            break;
        }
        // The call itself, not the instruction after it (the line and inlined frame of the call).
        out[n++] = record[1] - 4;
        last = fp + 16;
        fp = record[0];
    }
    return n;
}

struct Module {
    std::uint64_t base, end;
    std::string path;
};

/// "module:offset", or "?:address" outside every module.
inline std::string Name(std::uint64_t pc, const std::vector<Module>& modules) {
    char text[48];
    for (std::size_t i = 0; i < modules.size(); ++i) {
        if (pc >= modules[i].base && pc < modules[i].end) {
            std::snprintf(text, sizeof(text), "%zu:%llx", i, (unsigned long long)(pc - modules[i].base));
            return text;
        }
    }
    std::snprintf(text, sizeof(text), "?:%llx", (unsigned long long)pc);
    return text;
}

/// "C cpu:samples ..." : which CPUs a thread's samples were taken on (little or big cores).
inline std::string FormatCpus(const std::vector<std::uint32_t>& cpus) {
    std::map<std::uint32_t, std::uint64_t> counts;
    for (const std::uint32_t cpu : cpus) {
        ++counts[cpu];
    }
    std::string out = "C\t";
    for (const auto& [cpu, count] : counts) {
        out += std::to_string(cpu) + ":" + std::to_string(count) + " ";
    }
    out.back() = '\n';
    return out;
}

/// One thread's section: "T name samples cpu_ms", then "S count frames..." by count.
inline std::string Format(const std::string& thread, double cpu_ms, const std::vector<Stack>& stacks,
                          const std::vector<Module>& modules) {
    std::map<std::string, std::uint64_t> counts;
    for (const Stack& stack : stacks) {
        std::string line;
        for (const std::uint64_t pc : stack) {
            line += ' ';
            line += Name(pc, modules);
        }
        ++counts[line];
    }
    std::vector<std::pair<std::uint64_t, std::string>> order;
    for (const auto& [line, count] : counts) {
        order.emplace_back(count, line);
    }
    std::stable_sort(order.begin(), order.end(),
                     [](const auto& a, const auto& b) { return a.first > b.first; });
    char head[160];
    std::snprintf(head, sizeof(head), "T\t%s\t%zu\t%.1f\n", thread.c_str(), stacks.size(), cpu_ms);
    std::string out = head;
    for (const auto& [count, line] : order) {
        out += "S\t" + std::to_string(count) + "\t" + line.substr(line.empty() ? 0 : 1) + "\n";
    }
    return out;
}

/// Starts the watcher thread (Linux and Android; elsewhere nothing). `user_dir` holds sample.go and sample.txt.
void Start(const char* user_dir);

} // namespace BbSample

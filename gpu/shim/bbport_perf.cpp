// SPDX-License-Identifier: GPL-2.0-or-later

#include "bbport_perf.h"

#include <algorithm>
#include <cinttypes>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#ifdef __linux__
#include <dirent.h>
#include <unistd.h>
#endif

namespace BbPerf {
namespace {

constexpr const char* Names[CounterCount] = {
    "draws",      "dispatches", "pipelines",  "passes",      "repeats",
    "brk_barrier", "brk_copy",  "barriers",   "img_barriers", "copies",
    "copy_b",     "uploads",    "upload_b",   "load_b",      "store_b",
    "nostore_b",  "deadz_b",    "feedback",   "compiles",    "skipped",
    "indices",     "lod_saved",
    "culled",
    "cl_outside",  "cl_left_out", "cl_ranges",
};

struct Depth {
    std::uint64_t stored = 0; ///< bytes stored by the last pass and not read since
};
std::mutex depth_mutex;
std::unordered_map<std::uint64_t, Depth> depths;

std::string CountsText(const Counts& counts, double divide) {
    std::string out;
    char part[64];
    for (std::uint32_t i = 0; i < CounterCount; ++i) {
        if (counts[i] == 0) {
            continue;
        }
        std::snprintf(part, sizeof(part), "%s%s=%.6g", out.empty() ? "" : " ", Names[i],
                      double(counts[i]) / divide);
        out += part;
    }
    return out.empty() ? std::string{"-"} : out;
}

/// CPU time (ns on a core, ns waiting for one) of every thread of this process, by name.
void ReadThreads(std::unordered_map<std::string, std::pair<std::uint64_t, std::uint64_t>>& out) {
    out.clear();
#ifdef __linux__
    DIR* dir = opendir("/proc/self/task");
    if (!dir) {
        return;
    }
    while (const dirent* entry = readdir(dir)) {
        if (entry->d_name[0] == '.') {
            continue;
        }
        const std::string base = std::string{"/proc/self/task/"} + entry->d_name;
        char name[32]{};
        if (FILE* f = std::fopen((base + "/comm").c_str(), "r")) {
            if (std::fgets(name, sizeof(name), f)) {
                name[std::strcspn(name, "\n")] = 0;
            }
            std::fclose(f);
        }
        std::uint64_t run = 0, wait = 0;
        if (FILE* f = std::fopen((base + "/schedstat").c_str(), "r")) {
            if (std::fscanf(f, "%" SCNu64 " %" SCNu64, &run, &wait) == 2) {
                auto& total = out[name];
                total.first += run;
                total.second += wait;
            }
            std::fclose(f);
        }
    }
    closedir(dir);
#endif
}

} // namespace

const char* CounterName(std::uint32_t counter) {
    return counter < CounterCount ? Names[counter] : "?";
}

Counts Take() {
    Counts counts;
    for (std::uint32_t i = 0; i < CounterCount; ++i) {
        counts[i] = current[i].exchange(0, std::memory_order_relaxed);
    }
    return counts;
}

void DepthPass(std::uint64_t image, bool cleared, std::uint64_t bytes) {
    std::scoped_lock lk{depth_mutex};
    auto& depth = depths[image];
    if (cleared && depth.stored) {
        Add(DeadDepthBytes, depth.stored);
    }
    depth.stored = bytes;
}

void DepthRead(std::uint64_t image) {
    std::scoped_lock lk{depth_mutex};
    if (const auto it = depths.find(image); it != depths.end()) {
        it->second.stored = 0;
    }
}

Config Config::FromEnv(bool default_on, GetEnv get_env) {
    const auto get = [get_env](const char* name) -> const char* {
        const char* value = get_env ? get_env(name) : std::getenv(name);
        return value && *value ? value : nullptr;
    };
    Config config;
    config.on = default_on;
    if (const char* v = get("BB_GPU_PROFILE"); v && v[0] == '1') {
        config.on = true;
    }
    if (const char* v = get("BB_PERF")) {
        config.on = v[0] != '0';
    }
    if (const char* v = get("BB_PERF_SEC")) {
        config.seconds = std::max(1.0, std::atof(v));
    }
    if (const char* v = get("BB_PERF_SAMPLE")) {
        config.sample = std::uint32_t(std::max(1, std::atoi(v)));
    }
    if (const char* v = get("BB_PERF_LOG")) {
        config.log = v;
    } else {
        const char* dir = get("BB_GPU_USER_DIR");
        config.log = dir ? std::string{dir} + "/perf.log" : "perf.log";
    }
    if (const char* v = get("BB_PERF_TRIGGER")) {
        config.trigger = v;
    } else {
        config.trigger =
            (std::filesystem::path{config.log}.parent_path() / "perf.dump").string();
    }
    return config;
}

void Report::Segment(std::uint64_t key, double ms, const Counts& counts) {
    auto& total = totals[key];
    total.ms += ms;
    ++total.segments;
    for (std::uint32_t i = 0; i < CounterCount; ++i) {
        total.counts[i] += counts[i];
    }
    if (dump_wanted && !dump_ready) {
        frame_items.push_back({key, ms, counts});
    }
}

void Report::SampledFrame() {
    ++sampled;
    if (dump_wanted && !dump_ready && !frame_items.empty()) {
        dump_items.swap(frame_items);
        dump_ready = true;
    }
    frame_items.clear();
}

bool Report::Frame(double ms, Clock::time_point now) {
    if (window == Clock::time_point{}) {
        window = now;
        ReadThreads(threads);
        return false;
    }
    frame_ms.push_back(ms);
    if (now - trigger_checked >= std::chrono::seconds(1)) {
        trigger_checked = now;
        std::error_code ec;
        if (std::filesystem::remove(config.trigger, ec)) {
            dump_wanted = true;
        }
    }
    const double seconds = std::chrono::duration<double>(now - window).count();
    // A full dump goes out as soon as its frame is there.
    if (seconds < config.seconds && !dump_ready) {
        return false;
    }
    Write(seconds);
    window = now;
    return true;
}

void Report::Write(double seconds) {
    std::error_code ec;
    if (std::filesystem::file_size(config.log, ec) > (8u << 20) && !ec) {
        std::filesystem::rename(config.log, config.log + ".1", ec);
        header = false;
    }
    FILE* f = std::fopen(config.log.c_str(), "a");
    if (!f) {
        totals.clear();
        frame_ms.clear();
        extras.clear();
        sampled = 0;
        dump_ready = dump_wanted = false;
        return;
    }
    if (!header) {
        std::fprintf(f, "# bbperf 1: W window, S segment (per sampled frame), T thread, X extra, "
                        "D full dump of one frame\n");
        header = true;
    }
    std::vector<double> sorted = frame_ms;
    std::ranges::sort(sorted);
    const auto at = [&](double q) {
        return sorted.empty() ? 0.0 : sorted[std::min<std::size_t>(sorted.size() - 1,
                                                                   std::size_t(q * sorted.size()))];
    };
    const double frames = double(std::max<std::size_t>(1, frame_ms.size()));
    const double per = double(std::max<std::uint64_t>(1, sampled));
    std::vector<std::pair<std::uint64_t, Total>> list(totals.begin(), totals.end());
    std::ranges::sort(list, [](const auto& a, const auto& b) { return a.second.ms > b.second.ms; });
    double gpu = 0;
    for (const auto& [key, total] : list) {
        gpu += total.ms;
    }
    std::fprintf(f, "W\tt=%.1f window=%.2f frames=%zu sampled=%" PRIu64
                    " fps=%.2f p50=%.2f p99=%.2f max=%.2f gpu=%.2f\n",
                 std::chrono::duration<double>(Clock::now() - start).count(), seconds,
                 frame_ms.size(), sampled, frame_ms.size() / seconds, at(0.5), at(0.99),
                 sorted.empty() ? 0.0 : sorted.back(), gpu / per);
    for (const auto& [key, total] : list) {
        std::fprintf(f, "S\t%.4f\t%.2f\t%s\t%s\n", total.ms / per, total.segments / per,
                     CountsText(total.counts, per).c_str(), labels[key].c_str());
    }
    decltype(threads) now_threads;
    ReadThreads(now_threads);
    std::vector<std::pair<double, std::string>> busy;
    for (const auto& [name, value] : now_threads) {
        const auto before = threads[name];
        // A thread that ended takes its time out of its name's sum.
        const double run = value.first > before.first ? (value.first - before.first) / 1e6 : 0;
        const double wait = value.second > before.second ? (value.second - before.second) / 1e6 : 0;
        if (run / frames >= 0.05) {
            char line[128];
            std::snprintf(line, sizeof(line), "T\t%.3f\t%.3f\t%s\n", run / frames, wait / frames,
                          name.c_str());
            busy.emplace_back(run, line);
        }
    }
    threads = std::move(now_threads);
    std::ranges::sort(busy, std::greater{});
    for (const auto& [run, line] : busy) {
        std::fputs(line.c_str(), f);
    }
    for (const auto& line : extras) {
        std::fprintf(f, "%s\n", line.c_str());
    }
    if (dump_ready) {
        for (std::size_t i = 0; i < dump_items.size(); ++i) {
            const auto& item = dump_items[i];
            std::fprintf(f, "D\t%zu\t%.4f\t%s\t%s\n", i, item.ms,
                         CountsText(item.counts, 1).c_str(), labels[item.key].c_str());
        }
        dump_items.clear();
        dump_ready = dump_wanted = false;
    }
    std::fclose(f);
    totals.clear();
    frame_ms.clear();
    extras.clear();
    sampled = 0;
}

} // namespace BbPerf

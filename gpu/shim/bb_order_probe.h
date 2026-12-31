// SPDX-License-Identifier: GPL-2.0-or-later
// PORT-PAD3 diagnosis: the order of the shown pictures. BB_ORDER_LOG=<folder>: order.txt (one line per step of a picture)
// and order.sig (each picture handed on, 96x54), written while bit 16 of BB_ORDER_TEST / graphics.state order_test is set.
#pragma once
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include "bbport_live.h"

namespace BbOrder {

enum Bit { NoFifo = 1, FourBuffers = 2, NoGenerate = 4, Stamp = 8, Log = 16, Fault = 32 };

inline int Test() {
    static const int started = [] {
        const char* env = std::getenv("BB_ORDER_TEST");
        return env ? std::atoi(env) : 0;
    }();
    const int live = BbLive::order_test.load(std::memory_order_relaxed);
    return live >= 0 ? live : started;
}

inline std::FILE* Open(const char* name) {
    const char* folder = std::getenv("BB_ORDER_LOG");
    return folder && *folder ? std::fopen((std::string(folder) + "/" + name).c_str(), "ab") : nullptr;
}

inline double NowMs() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

inline bool Logging() {
    static const bool wanted = std::getenv("BB_ORDER_LOG") != nullptr;
    return wanted && (Test() & Log);
}

/// One line: the time in ms, then what is given.
__attribute__((format(printf, 1, 2))) inline void Line(const char* format, ...) {
    static std::mutex mutex;
    static std::FILE* file = Open("order.txt");
    if (!file) return;
    std::scoped_lock lock{mutex};
    std::fprintf(file, "%.3f ", NowMs());
    va_list args;
    va_start(args, format);
    std::vfprintf(file, format, args);
    va_end(args);
    std::fputc('\n', file);
    static int lines = 0;
    if (++lines % 64 == 0) std::fflush(file);
}

/// Kept in the write fault's path (no lock, no file) and written out by the next flip.
inline std::atomic<std::uint32_t> kept{0};
struct Kept {
    double ms;
    std::uint64_t address;
};
inline Kept keep[256];
inline void Keep(std::uint64_t address) {
    keep[kept.fetch_add(1) % 256] = {NowMs(), address};
}
inline void Drain() {
    static std::uint32_t written = 0;
    for (const std::uint32_t end = kept.load(); written != end; ++written) {
        Line("written %llx at %.3f", (unsigned long long)keep[written % 256].address, keep[written % 256].ms);
    }
}

} // namespace BbOrder

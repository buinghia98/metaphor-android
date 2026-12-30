// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <algorithm>
#include <cstdlib>
#include <map>
#include <mutex>

#include "bbport_live.h"
#include "common/types.h"

/// bbport BB_GPU_WRITE_LOG=1 (diagnostics): every range the GPU is given to write (where the
/// buffer cache marks it GPU-modified), how often, in how many frames, and by what. It answers for
/// the meshes given up as GPU-written whether they are written once or every frame.
namespace BbWriteLog {

inline bool On() {
    static const bool on = [] {
        const char* env = std::getenv("BB_GPU_WRITE_LOG");
        return env && env[0] == '1';
    }();
    return on || BbLive::diagnose.load(std::memory_order_relaxed) != 0;
}

struct Writer {
    const char* kind = "other";
    u64 program = 0; ///< the guest shader, when one writes
};
inline thread_local Writer current{};

/// Names what writes, for the bindings taken while it lives.
struct Scope {
    explicit Scope(const char* kind, u64 program = 0) : before{current} {
        current = {kind, program};
    }
    ~Scope() {
        current = before;
    }
    Writer before;
};

struct Seen {
    u64 size = 0, writes = 0;
    u32 frames = 0, first = 0, last = 0;
    Writer writer{};
};

class Log {
public:
    void Note(u64 address, u64 size, u32 frame) {
        std::scoped_lock lock{mutex};
        Seen& seen = ranges[address];
        if (!seen.writes) seen.first = frame;
        if (!seen.writes || seen.last != frame) ++seen.frames;
        ++seen.writes;
        seen.last = frame;
        seen.size = std::max(seen.size, size);
        seen.writer = current;
        longest = std::max(longest, seen.size);
    }

    /// All writes that touched [address, address + size): the sum, with the writer of the range
    /// written in the most frames.
    Seen Over(u64 address, u64 size) {
        std::scoped_lock lock{mutex};
        Seen out;
        const u64 from = address > longest ? address - longest : 0;
        for (auto it = ranges.lower_bound(from); it != ranges.end() && it->first < address + size;
             ++it) {
            const Seen& seen = it->second;
            if (it->first + seen.size <= address) continue;
            if (seen.frames > out.frames) {
                out.frames = seen.frames;
                out.writer = seen.writer;
            }
            out.first = out.writes ? std::min(out.first, seen.first) : seen.first;
            out.last = std::max(out.last, seen.last);
            out.writes += seen.writes;
        }
        return out;
    }

private:
    std::mutex mutex;
    std::map<u64, Seen> ranges;
    u64 longest = 0;
};

inline Log& Get() {
    static Log log;
    return log;
}

} // namespace BbWriteLog

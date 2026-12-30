// SPDX-License-Identifier: GPL-2.0-or-later
// bbport: which cores each thread runs on (docs/mt/cpu-power.md). A chip with small, middle and fast cores gives each group
// one clock, set by its busiest core. Left to the system, bb:DrawRec (by far the most work of a frame) wandered over the
// middle cores and kept all four near their top clock. Here the fast cores are left to it, and it may go to a middle one
// when the system needs its fast core (held to the fast one alone, one frame in a hundred took 70 to 85 ms instead of 40);
// the game's thread, its job
// workers, the command thread, the recorders and the draw preparation get the middle ones; everything else any but the
// fast. The groups come from each core's top clock; a chip without all three, or whose clocks cannot be read: untouched.
//
// BB_CPU_PLACE / graphics.state cpu_place: on (default but for Bloodborne; the split measured on the Thor), off (all cores,
// as before), jobs_wide (the job workers also on the small cores), helpers_small (draw preparation, sound, files and
// showing the picture on the small cores only), no_fast (bb:DrawRec on the middle cores, nothing on the fast ones),
// fast_only (bb:DrawRec on the fast cores alone: stutters on the Thor, kept to compare), two_tier (Mode::TwoTier).
// Always within the cores of thor_cpus. (tests/test_place.cpp)
#pragma once

#include <atomic>
#include <cstdint>
#include <ctime>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace BbPlace {

using Mask = std::uint64_t; ///< bit n: core n

struct Groups {
    Mask small = 0, middle = 0, fast = 0;
    [[nodiscard]] bool Three() const {
        return small && middle && fast;
    }
    /// PORT-PAD3: middle and fast only (Snapdragon 8 Elite: six and two).
    [[nodiscard]] bool Two() const {
        return !small && middle && fast;
    }
};

/// The groups by the cores' top clocks (any unit). Fast: the highest. Middle: from three quarters of it. Small: the rest.
/// A clock of 0 is one that cannot be read, and leaves everything empty.
inline Groups GroupsOf(const std::vector<std::uint64_t>& clocks) {
    Groups g;
    std::uint64_t top = 0;
    for (const auto c : clocks) {
        if (c == 0) return {};
        top = c > top ? c : top;
    }
    for (std::size_t i = 0; i < clocks.size() && i < 64; ++i) {
        (clocks[i] == top ? g.fast : clocks[i] * 4 >= top * 3 ? g.middle : g.small) |= Mask{1} << i;
    }
    return g;
}

/// TwoTier (PORT-PAD3): for a chip without small cores, where the others do nothing, and only there: bb:DrawRec and the
/// game's thread, the two longest, on any core, everything else off the fast ones.
enum class Mode : int { Off, On, JobsWide, HelpersSmall, NoFast, FastOnly, TwoTier };
/// Whether a mode does something on a chip.
inline bool Fits(Mode mode, const Groups& g) {
    return mode == Mode::TwoTier ? g.Two() : mode != Mode::Off && g.Three();
}

/// The mode of a name; -1: none.
inline int ModeOf(std::string_view name) {
    constexpr std::string_view names[] = {"off", "on", "jobs_wide", "helpers_small", "no_fast", "fast_only", "two_tier"};
    for (int i = 0; i < 7; ++i) {
        if (name == names[i]) return i;
    }
    return -1;
}

enum Role : int { Other, Draw, Game, Job, Prepare, Light, Main, NumRoles }; ///< Main: the game's own thread

/// A thread's part by its name (15 characters, as Linux keeps it); `game`: the process's first thread, which runs the game.
inline Role RoleOf(std::string_view name, bool game) {
    const auto starts = [&](std::string_view with) { return name.substr(0, with.size()) == with; };
    if (game) return Main;
    if (starts("shadPS4:GpuComm") || starts("bb:VkRecorder")) return Game;
    if (name == "bb:DrawRec") return Draw;
    if (starts("job_update") || starts("job_render")) return Job;
    if (starts("bb:DrawPrep")) return Prepare;
    // Not here, as they work hard at times (loading, movies, new shaders): job_resource, job_release, the movie decoders,
    // CRI FS Data Dec, bb:PsoCompile, bb:Copy.
    constexpr std::string_view light[] = {"CRI Server Mana", "CRI Audio",     "CRI FS File",     "CRI FS Memory",
                                          "PxWorker",        "SceFios",       "pakDevFileSync",  "FileSeqThread",
                                          "SceNpCpp",        "bb:Present",    "shadPS4:Present", "bb:window",
                                          "bb:Thermal",      "bb:MemWatch",   "bb:Place",        "bb:DrawScan"};
    for (const auto& l : light) {
        if (starts(l)) return Light;
    }
    return Other;
}

/// The cores of a part within `allowed` (never 0 unless that is). What a choice of the player's leaves nothing of gives way:
/// drawing to the middle cores, the rest to all that are allowed.
inline Mask CoresOf(Role role, Mode mode, const Groups& g, Mask allowed) {
    if (!Fits(mode, g)) return allowed;
    const Mask small = g.small & allowed, middle = g.middle & allowed, fast = g.fast & allowed;
    const auto first = [](Mask a, Mask b, Mask c) { return a ? a : b ? b : c; };
    switch (role) {
    case Draw:
        if (mode == Mode::NoFast) return first(middle, allowed, 0);
        return mode == Mode::FastOnly ? first(fast, middle, allowed) : first(fast | middle, allowed, 0);
    case Main:
        if (mode == Mode::TwoTier) return first(fast | middle, allowed, 0);
        [[fallthrough]];
    case Game:
        return first(middle, allowed, 0);
    case Job:
        return mode == Mode::JobsWide ? first(small | middle, allowed, 0) : first(middle, allowed, 0);
    case Prepare:
        return mode == Mode::HelpersSmall ? first(small, middle, allowed) : first(middle, allowed, 0);
    case Light:
        if (mode == Mode::HelpersSmall) return first(small, middle, allowed);
        [[fallthrough]];
    default:
        return first(small | middle, allowed, 0);
    }
}

/// What is asked of the system, so that a test can stand in for it.
struct System {
    Mask (*read)(int tid);             ///< the cores a thread may run on now; 0: it is gone
    bool (*write)(int tid, Mask cores); ///< false: refused (in the background these cores are not the app's)
    std::string (*name)(int tid);
    std::vector<int> (*threads)();
    int process; ///< the process's first thread
};

/// The placement of every thread: puts them where they belong and counts how often the system had moved one.
class Placement {
public:
    System system{};
    Groups groups;
    Mask allowed = 0;
    Mode mode = Mode::Off;
    bool own_draw = false, own_comm = false; ///< these two are pinned by hand and not ours
    std::atomic<Mask> wanted[NumRoles]{};       ///< each part's cores now
    std::atomic<unsigned> put_back[NumRoles]{}; ///< since they were last told
    std::map<int, Mask> placed;                 ///< thread: the cores it had once it was placed

    /// After a change of the groups, the mode or the allowed cores.
    void Choose() {
        for (int r = 0; r < NumRoles; ++r) {
            wanted[r].store(CoresOf(Role(r), mode, groups, allowed), std::memory_order_relaxed);
        }
        placed.clear();
    }
    /// -1: not ours.
    [[nodiscard]] int RoleOfThread(int tid, const std::string& name) const {
        if ((own_draw && name == "bb:DrawRec") || (own_comm && name.starts_with("shadPS4:GpuComm"))) return -1;
        const Role role = RoleOf(name, tid == system.process);
        return role == Other && name == system.name(system.process) ? Game : role; // without a name of its own
    }
    void One(int tid, const std::string& name) {
        const int role = RoleOfThread(tid, name);
        if (role < 0) return;
        const Mask want = wanted[role].load(std::memory_order_relaxed), has = system.read(tid);
        if (has == 0 || want == 0) return;
        const auto it = placed.find(tid);
        if (has == want) {
            placed[tid] = has;
            return;
        }
        if (it != placed.end() && has != it->second) put_back[role].fetch_add(1, std::memory_order_relaxed);
        // Asked again also where the system gave only a part of it: in the background that part is small cores, and the
        // thread would stay there when the app is back.
        if (system.write(tid, want)) placed[tid] = system.read(tid);
    }
    void All() {
        std::map<int, Mask> ended = placed;
        for (const int tid : system.threads()) {
            ended.erase(tid);
            if (const std::string name = system.name(tid); !name.empty()) One(tid, name);
        }
        for (const auto& [tid, cores] : ended) placed.erase(tid);
    }
    /// The calling thread by itself, up to a thousand times a second.
    void Self(int role) {
        const Mask want = wanted[role].load(std::memory_order_relaxed), has = system.read(0);
        struct Made {
            Mask want = 0, got = 0;
            unsigned rest = 0;
        };
        static thread_local Made made;
        if (want == 0 || has == want || (made.want == want && made.got == has)) return;
        if (made.rest != 0) {
            --made.rest;
        } else if (system.write(0, want)) {
            made = {want, system.read(0), 0};
            put_back[role].fetch_add(1, std::memory_order_relaxed);
        } else {
            made.rest = 100;
        }
    }
};

/// The calling thread got `name`: placed at once.
void NoteThreadName(const char* name);
/// cpu_place of graphics.state; empty: as started. False: no such mode.
bool SetMode(const std::string& name);
/// The cores the player allows (thor_cpus changed while the game runs); 0: all.
void SetAllowed(Mask cores);

inline std::atomic<bool> holding{false}; ///< there is a placement to hold
void KeepNow();

/// For a loop of our own: the calling thread back on its cores when the system gave it others (the Thor's performance
/// service does so with the busiest threads). Looks at most once a millisecond; a coarse clock read otherwise.
inline void Keep() {
    if (!holding.load(std::memory_order_relaxed)) {
        return;
    }
    static thread_local long long next_ns = 0;
#ifdef CLOCK_MONOTONIC_COARSE
    constexpr clockid_t clock = CLOCK_MONOTONIC_COARSE;
#else
    constexpr clockid_t clock = CLOCK_MONOTONIC;
#endif
    timespec now{};
    clock_gettime(clock, &now);
    const long long now_ns = now.tv_sec * 1000000000LL + now.tv_nsec;
    if (now_ns >= next_ns) {
        next_ns = now_ns + 1000000;
        KeepNow();
    }
}

} // namespace BbPlace

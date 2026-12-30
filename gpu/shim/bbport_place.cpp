// SPDX-License-Identifier: GPL-2.0-or-later
// bbport: puts the threads on the cores bbport_place.h names. A thread is placed when it gets its name; the threads with a
// loop of ours look after themselves (Keep), and bb:Place looks at all of them every four seconds: Android gives them all
// cores again when the app changes between foreground and background, and the Thor's performance service while it plays.
#include "bbport_place.h"

#ifdef __linux__
#include <dirent.h>
#include <pthread.h>
#include <sched.h>
#include <unistd.h>

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>

#include "bbport_live.h"
#include "bbport_threads.h"
#include "bbport_title.h"

namespace BbPlace {
namespace {
struct State {
    std::mutex lock;
    std::condition_variable wake;
    Placement placement;
    Mask all = 0;
    Mode started = Mode::Off;
    bool drawing = false; ///< bb:DrawRec is there: whatever counts cores at the start has counted them
};
State& S() {
    static State state;
    return state;
}
thread_local int my_role = -2; ///< -2: not looked at yet; -1: not ours

Mask Read(int tid) {
    cpu_set_t set;
    CPU_ZERO(&set);
    if (sched_getaffinity(tid, sizeof(set), &set) != 0) return 0;
    Mask mask = 0;
    for (int c = 0; c < 64; ++c) {
        if (CPU_ISSET(c, &set)) mask |= Mask{1} << c;
    }
    return mask;
}
bool Write(int tid, Mask mask) {
    cpu_set_t set;
    CPU_ZERO(&set);
    for (int c = 0; c < 64; ++c) {
        if (mask >> c & 1) CPU_SET(c, &set);
    }
    return sched_setaffinity(tid, sizeof(set), &set) == 0;
}
std::string Text(Mask mask) {
    std::string out;
    for (int c = 0; c < 64; ++c) {
        if (mask >> c & 1) out += (out.empty() ? "" : ",") + std::to_string(c);
    }
    return out;
}
std::string NameOf(int tid) {
    char path[48], name[32] = "";
    std::snprintf(path, sizeof(path), "/proc/self/task/%d/comm", tid);
    if (std::FILE* const f = std::fopen(path, "r")) {
        if (std::fgets(name, sizeof(name), f)) name[std::strcspn(name, "\n")] = 0;
        std::fclose(f);
    }
    return name;
}

std::vector<int> Threads() {
    std::vector<int> out;
    if (DIR* const tasks = opendir("/proc/self/task")) {
        while (const dirent* const entry = readdir(tasks)) {
            if (const int tid = std::atoi(entry->d_name); tid > 0) out.push_back(tid);
        }
        closedir(tasks);
    }
    return out;
}

void Loop();
/// bb:Place, once (State::lock held).
void StartLoop() {
    static bool started = false;
    if (!started) {
        started = true;
        std::thread(Loop).detach();
    }
}

/// The mode or the allowed cores changed (State::lock held).
void Changed() {
    State& s = S();
    Placement& p = s.placement;
    p.Choose();
    if (!s.drawing || !(p.groups.Three() || p.groups.Two())) return;
    p.All();
    if (p.mode != Mode::Off) StartLoop(); // PORT-PAD3: on a chip with two kinds of cores not before it is asked for
    holding.store(p.mode != Mode::Off, std::memory_order_release);
    if (p.mode == Mode::Off) {
        std::printf("Placement: off, every thread on cores %s\n", Text(p.allowed).c_str());
    } else {
        const auto cores = [&](Role r) { return Text(p.wanted[r].load(std::memory_order_relaxed)); };
        std::printf("Placement: drawing on cores %s; the game's thread %s; commands and recording %s; job workers %s; draw preparation %s; "
                    "sound, files, showing %s; the others %s (%zu threads)\n",
                    cores(Draw).c_str(), cores(Main).c_str(), cores(Game).c_str(), cores(Job).c_str(), cores(Prepare).c_str(),
                    cores(Light).c_str(), cores(Other).c_str(), p.placed.size());
    }
    s.wake.notify_all();
}

void Loop() {
    pthread_setname_np(pthread_self(), "bb:Place");
    State& s = S();
    Placement& p = s.placement;
    std::unique_lock lk{s.lock};
    for (int round = 1;; ++round) {
        if (p.mode == Mode::Off) {
            s.wake.wait(lk);
            continue;
        }
        s.wake.wait_for(lk, std::chrono::seconds(4));
        if (p.mode == Mode::Off) continue;
        p.All();
        if (round % 15 == 0) { // about once a minute
            unsigned all = 0, drawing = 0;
            for (int r = 0; r < NumRoles; ++r) {
                const unsigned n = p.put_back[r].exchange(0, std::memory_order_relaxed);
                all += n;
                if (r == Draw) drawing = n;
            }
            if (all) {
                std::printf("Placement: put back %u times in the last minute after the system gave a thread other cores "
                            "(bb:DrawRec %u)\n",
                            all, drawing);
            }
        }
    }
}

/// The chip's groups and the player's choice, once.
void Init() {
    static std::once_flag once;
    std::call_once(once, [] {
        State& s = S();
        Placement& p = s.placement;
        p.system = {Read, Write, NameOf, Threads, int(getpid())};
        const long count = sysconf(_SC_NPROCESSORS_CONF);
        std::vector<std::uint64_t> clocks;
        for (long c = 0; c < count && c < 64; ++c) {
            char path[80];
            std::snprintf(path, sizeof(path), "/sys/devices/system/cpu/cpu%ld/cpufreq/cpuinfo_max_freq", c);
            unsigned long long khz = 0;
            if (std::FILE* const f = std::fopen(path, "r")) {
                if (std::fscanf(f, "%llu", &khz) != 1) khz = 0;
                std::fclose(f);
            }
            clocks.push_back(khz);
            s.all |= Mask{1} << c;
        }
        p.groups = GroupsOf(clocks);
        if (const char* const only = std::getenv("BB_THOR_CPUS")) {
            for (const int c : BbLive::Cpus(only)) {
                if (c < 64) p.allowed |= Mask{1} << c;
            }
        }
        p.allowed &= s.all;
        if (!p.allowed) p.allowed = s.all;
        const char* const asked = std::getenv("BB_CPU_PLACE");
        const int mode = ModeOf(asked ? asked : "");
        s.started = mode >= 0 ? Mode(mode) : title_is_bloodborne() ? Mode::Off : Mode::On;
        const auto set = [](const char* env) {
            const char* const v = std::getenv(env);
            return v && *v;
        };
        p.own_draw = set("BB_DRAWREC_CPUS");
        p.own_comm = set("BB_GPUCOMM_CPUS");
        if (p.groups.Two() && s.started != Mode::TwoTier) { // PORT-PAD3
            std::printf("Placement: off, this chip has middle and fast cores only (cpu_place=two_tier is for it)\n");
            s.started = Mode::Off;
        } else if (!Fits(s.started, p.groups) && s.started != Mode::Off) {
            bool known = !clocks.empty();
            for (const auto c : clocks) known = known && c != 0;
            std::printf("Placement: off, %s\n",
                        known && s.started == Mode::TwoTier ? "cpu_place=two_tier is for chips without small cores"
                        : known ? "this chip has no small, middle and fast cores" : "the cores' top clocks cannot be read");
            s.started = Mode::Off;
        }
        p.mode = s.started;
    });
}
} // namespace

void NoteThreadName(const char* name) {
    if (!name) return;
    State& s = S();
    Placement& p = s.placement;
    const bool draw = !std::strcmp(name, "bb:DrawRec");
    if (draw) {
        Init();
        BbThreads::Available(); // counted now at the latest, before any thread has fewer cores
    }
    std::scoped_lock lk{s.lock};
    if (p.system.process == 0) return; // before the renderer: placed with all the others when bb:DrawRec comes
    const int tid = int(gettid());
    my_role = p.RoleOfThread(tid, name);
    if (draw && !s.drawing) {
        s.drawing = true;
        if (p.groups.Three() || p.groups.Two()) {
            if (p.mode != Mode::Off) Changed();
            if (p.groups.Three()) StartLoop();
        }
    } else if (s.drawing && p.mode != Mode::Off) {
        p.One(tid, name);
    }
}

void KeepNow() {
    Placement& p = S().placement;
    if (my_role == -2) { // named before the renderer was there
        char name[32] = "";
        pthread_getname_np(pthread_self(), name, sizeof(name));
        my_role = p.RoleOfThread(int(gettid()), name);
    }
    if (my_role >= 0) p.Self(my_role);
}

bool SetMode(const std::string& name) {
    const int mode = ModeOf(name);
    if (mode < 0 && !name.empty()) return false;
    Init();
    State& s = S();
    std::scoped_lock lk{s.lock};
    if (mode > 0 && !Fits(Mode(mode), s.placement.groups)) return false;
    if (!s.placement.groups.Three() && !s.placement.groups.Two()) return true;
    const Mode next = name.empty() ? s.started : Mode(mode);
    // PORT-PAD3: nothing was placed on such a chip and nothing is to be: its threads are left alone.
    if (s.placement.groups.Two() && next == Mode::Off && s.placement.mode == Mode::Off) return true;
    s.placement.mode = next;
    Changed();
    return true;
}

void SetAllowed(Mask cores) {
    Init();
    State& s = S();
    std::scoped_lock lk{s.lock};
    s.placement.allowed = cores & s.all ? cores & s.all : s.all;
    if (s.placement.mode != Mode::Off) Changed();
}

} // namespace BbPlace
#else
namespace BbPlace {
void NoteThreadName(const char*) {}
void KeepNow() {}
bool SetMode(const std::string& name) { return name.empty() || ModeOf(name) >= 0; }
void SetAllowed(Mask) {}
} // namespace BbPlace
#endif

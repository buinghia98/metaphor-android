// SPDX-License-Identifier: GPL-2.0-or-later

#include "bbport_sample.h"
#include "bbport_timeline.h"

#ifdef __linux__

#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <filesystem>
#include <link.h>
#include <memory>
#include <sched.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <thread>
#include <ucontext.h>
#include <unistd.h>

namespace BbSample {
namespace {

struct Record {
    std::uint32_t slot;
    std::uint32_t cpu;
    std::atomic<std::uint32_t> frames; ///< 0 until the record is whole
    std::array<std::uint64_t, MaxFrames> pc;
};
constexpr std::uint32_t Capacity = 80000;
std::atomic<Record*> records{nullptr};
std::atomic<std::uint32_t> used{0};
pid_t process = 0;

int Signal() {
    return SIGRTMIN + 11; // SIGPROF is BB_SAMPLE_THREAD's (runtime_kernel.c)
}

void Handler(int, siginfo_t* info, void* context) {
    Record* all = records.load(std::memory_order_acquire);
    if (!all || info->si_code != SI_TIMER) {
        return;
    }
    const int saved = errno;
    const std::uint32_t at = used.fetch_add(1, std::memory_order_relaxed);
    if (at < Capacity) {
#if defined(__aarch64__)
        const auto& m = static_cast<ucontext_t*>(context)->uc_mcontext;
        const std::uint64_t pc = m.pc, fp = m.regs[29], sp = m.sp;
#else
        const auto& m = static_cast<ucontext_t*>(context)->uc_mcontext;
        const std::uint64_t pc = m.gregs[REG_RIP], fp = m.gregs[REG_RBP], sp = m.gregs[REG_RSP];
#endif
        Record& record = all[at];
        record.slot = static_cast<std::uint32_t>(info->si_value.sival_int);
        record.cpu = static_cast<std::uint32_t>(sched_getcpu());
        const int n = Walk(pc, fp, sp, record.pc.data(), MaxFrames,
                           [](std::uint64_t address, std::uint64_t* out) {
                               iovec local{out, 16}, remote{reinterpret_cast<void*>(address), 16};
                               return syscall(SYS_process_vm_readv, process, &local, 1, &remote, 1,
                                              0) == 16;
                           });
        record.frames.store(static_cast<std::uint32_t>(n), std::memory_order_release);
    }
    errno = saved;
}

struct Thread {
    pid_t tid;
    std::string name;
    timer_t timer{};
    bool armed = false;
    double cpu_ms = 0;
};

/// The CPU clock of another thread of this process (what pthread_getcpuclockid returns).
clockid_t ThreadClock(pid_t tid) {
    return static_cast<clockid_t>((~static_cast<unsigned>(tid) << 3) | 6);
}

double CpuMs(pid_t tid) {
    timespec t{};
    return clock_gettime(ThreadClock(tid), &t) == 0 ? t.tv_sec * 1e3 + t.tv_nsec / 1e6 : 0;
}

/// The threads whose name starts with one of the comma separated prefixes.
std::vector<Thread> Find(const std::string& wanted) {
    std::vector<Thread> found;
    DIR* dir = opendir("/proc/self/task");
    if (!dir) {
        return found;
    }
    while (const dirent* entry = readdir(dir)) {
        const pid_t tid = static_cast<pid_t>(std::atoi(entry->d_name));
        if (tid <= 0) {
            continue;
        }
        char name[32]{};
        if (FILE* f = std::fopen((std::string{"/proc/self/task/"} + entry->d_name + "/comm").c_str(),
                                 "r")) {
            if (std::fgets(name, sizeof(name), f)) {
                name[std::strcspn(name, "\n")] = 0;
            }
            std::fclose(f);
        }
        for (std::size_t from = 0; from < wanted.size();) {
            std::size_t to = wanted.find(',', from);
            to = to == std::string::npos ? wanted.size() : to;
            if (to > from && std::strncmp(name, wanted.c_str() + from, to - from) == 0) {
                found.push_back({tid, name});
                break;
            }
            from = to + 1;
        }
    }
    closedir(dir);
    return found;
}

int AddModule(dl_phdr_info* info, size_t, void* out) {
    std::uint64_t end = 0;
    for (int i = 0; i < info->dlpi_phnum; ++i) {
        const auto& header = info->dlpi_phdr[i];
        if (header.p_type == PT_LOAD && (header.p_flags & PF_X)) {
            end = std::max<std::uint64_t>(end, header.p_vaddr + header.p_memsz);
        }
    }
    if (end) {
        static_cast<std::vector<Module>*>(out)->push_back(
            {info->dlpi_addr, info->dlpi_addr + end,
             info->dlpi_name && *info->dlpi_name ? info->dlpi_name : "bb-probe"});
    }
    return 0;
}

void Run(const std::string& out_path, double seconds, long hz, const std::string& wanted) {
    auto buffer = std::make_unique<Record[]>(Capacity);
    std::vector<Thread> threads = Find(wanted);
    used.store(0);
    records.store(buffer.get(), std::memory_order_release);
    for (std::size_t i = 0; i < threads.size(); ++i) {
        Thread& thread = threads[i];
        sigevent event{};
        event.sigev_notify = SIGEV_THREAD_ID;
        event.sigev_signo = Signal();
        event.sigev_value.sival_int = static_cast<int>(i);
#ifdef sigev_notify_thread_id
        event.sigev_notify_thread_id = thread.tid;
#else
        event._sigev_un._tid = thread.tid;
#endif
        if (timer_create(ThreadClock(thread.tid), &event, &thread.timer) != 0) {
            std::printf("Sample: no timer for %s (%s)\n", thread.name.c_str(), std::strerror(errno));
            continue;
        }
        const long ns = 1'000'000'000L / hz;
        const itimerspec period{{ns / 1'000'000'000L, ns % 1'000'000'000L},
                                {ns / 1'000'000'000L, ns % 1'000'000'000L}};
        thread.cpu_ms = -CpuMs(thread.tid);
        thread.armed = timer_settime(thread.timer, 0, &period, nullptr) == 0;
    }
    std::this_thread::sleep_for(std::chrono::duration<double>(seconds));
    for (Thread& thread : threads) {
        if (thread.armed) {
            thread.cpu_ms += CpuMs(thread.tid);
            timer_delete(thread.timer);
        }
    }
    // A signal already on its way still finds the buffer: it is freed only after a pause.
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    records.store(nullptr, std::memory_order_release);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    std::vector<Module> modules;
    dl_iterate_phdr(&AddModule, &modules);
    std::vector<std::vector<Stack>> stacks(threads.size());
    std::vector<std::vector<std::uint32_t>> cpus(threads.size());
    const std::uint32_t total = std::min(used.load(), Capacity);
    for (std::uint32_t i = 0; i < total; ++i) {
        const Record& record = buffer[i];
        const std::uint32_t n = record.frames.load(std::memory_order_acquire);
        if (n && record.slot < stacks.size()) {
            stacks[record.slot].emplace_back(record.pc.begin(), record.pc.begin() + n);
            cpus[record.slot].push_back(record.cpu);
        }
    }
    FILE* f = std::fopen(out_path.c_str(), "w");
    if (!f) {
        std::printf("Sample: cannot write %s\n", out_path.c_str());
        return;
    }
    std::fprintf(f, "# bbsample 1 seconds=%.1f hz=%ld taken=%u dropped=%u\n", seconds, hz, total,
                 used.load() - total);
    for (std::size_t i = 0; i < modules.size(); ++i) {
        std::fprintf(f, "M\t%zu\t%s\n", i, modules[i].path.c_str());
    }
    for (std::size_t i = 0; i < threads.size(); ++i) {
        std::fputs(Format(threads[i].name, threads[i].cpu_ms, stacks[i], modules).c_str(), f);
        if (!cpus[i].empty()) {
            std::fputs(FormatCpus(cpus[i]).c_str(), f);
        }
    }
    std::fclose(f);
    std::printf("Sample: %u samples of %zu threads written to %s\n", total, threads.size(),
                out_path.c_str());
}

} // namespace

void Start(const char* user_dir) {
    const char* on = std::getenv("BB_CPU_SAMPLE");
    const bool sampling = !(on && on[0] == '0');
    if (!user_dir || !*user_dir) {
        return;
    }
    process = getpid();
    struct sigaction action{};
    action.sa_sigaction = &Handler;
    action.sa_flags = SA_SIGINFO | SA_RESTART | SA_ONSTACK;
    sigemptyset(&action.sa_mask);
    if (sampling && sigaction(Signal(), &action, nullptr) != 0) {
        return;
    }
    std::thread([dir = std::string{user_dir}, sampling] {
        const auto number = [](const char* name, double fallback) {
            const char* value = std::getenv(name);
            const double parsed = value ? std::atof(value) : 0;
            return parsed > 0 ? parsed : fallback;
        };
        const double seconds = std::min(number("BB_CPU_SAMPLE_SECONDS", 10), 60.0);
        const long hz = static_cast<long>(std::clamp(number("BB_CPU_SAMPLE_HZ", 499), 1.0, 4000.0));
        const char* names = std::getenv("BB_CPU_SAMPLE_THREADS");
        const std::string wanted =
            names && *names ? names : "bb:DrawRec,shadPS4:GpuComm,bb:VkRecorder,bb:DrawPrep";
        // bbport_timeline.h: BB_TIMELINE=<file> once after a delay, else <user>/timeline.go.
        const char* once = std::getenv("BB_TIMELINE");
        const double length = std::min(number("BB_TIMELINE_SECONDS", 5), 60.0);
        double delay = number("BB_TIMELINE_START", 30);
        const auto record = [length](const std::string& path) {
            BbTimeline::Arm();
            std::this_thread::sleep_for(std::chrono::duration<double>(length));
            const auto count = BbTimeline::Dump(path.c_str());
            std::printf("Timeline: %llu events written to %s\n", (unsigned long long)count,
                        path.c_str());
            std::fflush(stdout);
        };
        for (;;) {
            std::this_thread::sleep_for(std::chrono::seconds(1));
            std::error_code error;
            if (once && *once && (delay -= 1) <= 0) {
                record(once);
                once = nullptr;
            }
            if (std::filesystem::remove(dir + "/timeline.go", error)) {
                record(dir + "/timeline.txt");
            }
            if (sampling && std::filesystem::remove(dir + "/sample.go", error)) {
                Run(dir + "/sample.txt", seconds, hz, wanted);
                std::fflush(stdout);
            }
        }
    }).detach();
}

} // namespace BbSample

#else

namespace BbSample {
void Start(const char*) {}
} // namespace BbSample

#endif

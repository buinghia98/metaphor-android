// SPDX-License-Identifier: GPL-2.0-or-later
// The levers of docs/mt/cpu-power.md: the hint's honest target (bbport_power.h), the blocks used again (bbport_blocks.h)
// and the nap of the drawing thread (vk_nap.h): with a producer that hands over work and at times waits for it, nothing is
// left lying, nobody waits for the end of a nap, and the worker is woken less often.
#undef NDEBUG
#include <cassert>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <random>
#include <thread>
#include <vector>

#include "bbport_blocks.h"
#include "bbport_power.h"
#include "video_core/renderer_vulkan/vk_nap.h"

namespace {
using namespace std::chrono_literals;

/// BbWait::Event without a futex.
struct Event {
    std::mutex lock;
    std::condition_variable cv;
    unsigned seq = 0;
    template <typename Done>
    bool Wait(Done&& done, std::int64_t timeout_ns = 0) {
        const auto end = std::chrono::steady_clock::now() + std::chrono::nanoseconds(timeout_ns);
        std::unique_lock lk{lock};
        while (!done()) {
            const unsigned seen = seq;
            const auto moved = [&] { return seq != seen; };
            if (timeout_ns > 0) {
                if (!cv.wait_until(lk, end, moved)) return done();
            } else {
                cv.wait(lk, moved);
            }
        }
        return true;
    }
    void Notify() {
        {
            std::scoped_lock lk{lock};
            ++seq;
        }
        cv.notify_all();
    }
};

void Target() {
    using namespace BbPower;
    constexpr std::int64_t ms = 1'000'000, s = 1000 * ms;
    ChipTime chip_time;
    assert(chip_time.Ns(1 * s) == 0);
    chip_time.Note(22.0, 1 * s);
    assert(chip_time.Ns(1 * s) == 22 * ms);
    chip_time.Note(26.0, 1 * s + 100 * ms);
    assert(chip_time.Ns(2 * s) == 23 * ms); // smoothed
    chip_time.Note(0.0, 2 * s);
    chip_time.Note(5000.0, 2 * s); // not a frame
    assert(chip_time.Ns(2 * s) == 23 * ms && chip_time.Ns(5 * s) == 0); // too old
    chip_time.Note(12.0, 9 * s);
    assert(chip_time.Ns(9 * s) == 12 * ms); // begins anew
    // The chip limits: its time. A limit of 30: the limit's. The processor limits (short chip time): the limit's, so that
    // more clock is still asked for. Not known: the limit's.
    assert(HonestTarget(16'666'666, 23 * ms) == 23 * ms - 23 * ms / 20);
    assert(HonestTarget(33'333'333, 23 * ms) == 33'333'333);
    assert(HonestTarget(16'666'666, 10 * ms) == 16'666'666 && HonestTarget(16'666'666, 0) == 16'666'666);
    assert(!WorthTelling(20 * ms, 20 * ms + ms / 2) && WorthTelling(20 * ms, 21 * ms) && WorthTelling(20 * ms, 19 * ms));
}

void Blocks() {
    using namespace BbBlocks;
    Pool pool;
    std::size_t size = 5000;
    std::byte* const a = pool.Take(size);
    assert(size == 8192 && reinterpret_cast<std::uintptr_t>(a) % 64 == 0);
    const auto t0 = Pool::Clock::now();
    pool.Give(a, size, t0);
    assert(pool.Kept() == 8192);
    std::size_t again = 8192, other = 8193;
    std::byte* const b = pool.Take(other);
    assert(other == 16384 && b != a && pool.Take(again) == a && pool.Kept() == 0);
    pool.Give(a, 8192, t0);
    pool.Give(b, 16384, t0 + 1s);
    pool.Give(pool.Take(other), other, t0 + 5500ms); // a is old by now, b was just used
    assert(pool.Kept() == 16384);
    for (int i = 0; i < 40; ++i) {
        std::size_t mb = 1 << 20;
        pool.Give(static_cast<std::byte*>(::operator new(mb, std::align_val_t{64})), mb, t0 + 6s);
    }
    assert(pool.Kept() <= Pool::Limit);
    std::size_t none = 4096;
    pool.Give(pool.Take(none), none, t0 + 60s); // everything else is given back
    assert(pool.Kept() == 4096);

    Array<std::uint32_t> cleared{1000, false}, used{1000, true}, empty{0, true};
    for (std::size_t i = 0; i < 1000; ++i) assert(cleared[i] == 0);
    assert(!cleared.Reused() && used.Reused() && used.size() == 1000 && empty.data() == nullptr && empty.size() == 0);
    std::memset(used.data(), 7, 4000);
    const auto* const where = used.data();
    used = {500, false}; // the old one ends with the temporary
    assert(used.size() == 500 && used[499] == 0);
    Array<std::uint32_t> next{900, true};
    assert(next.data() == where);
    Array<std::uint32_t> moved = std::move(next);
    assert(moved.data() == where && next.data() == nullptr);
    // Submissions made on one thread and ended on another.
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([t] {
            std::mt19937 random{unsigned(t)};
            for (int i = 0; i < 5000; ++i) {
                Array<std::uint32_t> x{random() % 20000 + 1, true};
                x[0] = x[x.size() - 1] = unsigned(t);
                assert(x[0] == unsigned(t) && x[x.size() - 1] == unsigned(t));
            }
        });
    }
    for (auto& t : threads) t.join();
}

/// The draw pipe's hand-over in small, with its order of steps (vk_draw_pipe.h).
unsigned Pipe(int nap_us, int rounds) {
    Vulkan::Nap<Event> nap;
    Event progress;
    std::atomic<unsigned long> published{0}, consumed{0};
    std::atomic<unsigned> wake{0}, woken{0};
    std::atomic<bool> sleeping{false}, stop{false};
    std::thread worker([&] {
        unsigned long at = 0;
        while (!stop) {
            unsigned long available = published.load();
            bool rested = false;
            while (available == at && !stop) {
                if (nap_us > 0 && !rested) {
                    rested = true;
                    nap.Rest(nap_us, [&] { return stop.load(); });
                    available = published.load();
                    continue;
                }
                const unsigned seen = wake.load();
                sleeping = true;
                if (published.load() == at && !stop) wake.wait(seen);
                sleeping = false;
                available = published.load();
            }
            at = available;
            consumed = at;
            progress.Notify();
        }
    });
    std::mt19937 random{3};
    unsigned long head = 0;
    auto longest = 0ns;
    for (int i = 0; i < rounds; ++i) {
        published = ++head;
        if (sleeping) {
            ++wake;
            ++woken;
            wake.notify_one();
        }
        if (random() % 50 == 0) { // waits for the work (Drain)
            const auto start = std::chrono::steady_clock::now();
            if (nap_us > 0) nap.Hurry();
            progress.Wait([&] { return consumed.load() == head; });
            longest = std::max(longest, std::chrono::nanoseconds(std::chrono::steady_clock::now() - start));
        } else if (random() % 4 == 0) {
            std::this_thread::sleep_for(std::chrono::microseconds(random() % 60));
        }
    }
    if (nap_us > 0) nap.Hurry();
    progress.Wait([&] { return consumed.load() == head; });
    stop = true;
    ++wake;
    wake.notify_one();
    nap.Hurry();
    worker.join();
    if (nap_us >= 1'000'000) assert(longest < 900ms); // nobody waited for the end of a nap
    return woken;
}
} // namespace

int main() {
    Target();
    Blocks();
    const unsigned now = Pipe(0, 20000), rested = Pipe(300, 20000);
    Pipe(5'000'000, 2000); // a nap of 5 s: only Hurry ends it
    std::printf("work for %d packets: woken %u times, with naps of 300 us %u\n", 20000, now, rested);
    assert(rested * 2 < now);
    std::printf("PASS\n");
}

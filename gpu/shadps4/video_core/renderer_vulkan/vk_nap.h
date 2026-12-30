// SPDX-License-Identifier: GPL-2.0-or-later
// bbport: a thread that ran out of work rests a moment before it asks to be woken (wake_batch_us). The drawing thread
// slept and was woken for the next draw about 42 times a frame on the Thor, a system call on both sides each time and a
// core that never rests; what arrives during the nap is taken in one go. Whoever waits for the work ends the nap (Hurry).
// (tests/test_power.cpp)
#pragma once

#include <atomic>
#include <cstdint>

namespace Vulkan {

/// Event: BbWait::Event's Wait(done, timeout) and Notify().
template <typename Event>
class Nap {
public:
    /// The worker, when it found nothing to do. It has to look for work again after this, and before it sleeps for real.
    template <typename Stop>
    void Rest(int us, Stop&& stop) {
        event.Wait([&] { return hurry.load(std::memory_order_seq_cst) || stop(); }, std::int64_t(us) * 1000);
        // Forgotten before the worker looks for work: what the one in a hurry had handed over before is seen then.
        hurry.exchange(false, std::memory_order_seq_cst);
    }
    /// Whoever waits for the worker, after it handed over the work.
    void Hurry() {
        hurry.store(true, std::memory_order_seq_cst);
        event.Notify();
    }

private:
    Event event;
    std::atomic<bool> hurry{false};
};

} // namespace Vulkan

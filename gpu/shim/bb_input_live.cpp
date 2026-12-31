// SPDX-License-Identifier: GPL-2.0-or-later
#include "bb_input_live.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string_view>
#include <thread>
#include <utility>
#include "bb_framegen_scene.h"
#include "bb_input_timing.h"
#include "bbport_live.h"
#include "bbport_title.h"
#include "video_core/renderer_vulkan/vk_frame_latency.h"

namespace BbInput {
namespace {
std::mutex mutex;
Timing timing;

double NowMs() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
/// Without a word on it: on for Metaphor, whose reads it is made for (one for each frame), off for every other title.
/// 0 off, 1 on, 2 to 99 on with so many ms in reserve, 100 and more: so many ms less 100 after the frame before was taken (to measure).
int Mode() {
    static const int started = [] {
        const char* env = std::getenv("BB_INPUT_TIMING");
        return env && *env ? std::atoi(env) : std::string_view{runtime_title()->key} == "metaphor" ? 1 : 0;
    }();
    const int live = BbLive::input_timing.load(std::memory_order_relaxed);
    return live >= 0 ? live : started;
}
} // namespace

bool On() {
    return Mode() > 0;
}

void NoteWait(std::int64_t ns) {
    std::scoped_lock lock{mutex};
    timing.Waited(ns / 1e6);
}

void NoteSubmit() {
    std::scoped_lock lock{mutex};
    timing.Submitted();
}

namespace {
thread_local std::int64_t blocked{};
}

void NoteBlocked(std::int64_t ns) {
    blocked += ns;
}

std::int64_t TakeBlocked() {
    return std::exchange(blocked, 0);
}

void NoteTaken(std::int64_t blocked_ns, std::int64_t slot_wait_ns, bool drawn, bool film) {
    // A film's planes are written on its own beat: the game's work must keep its place against it (bb_film_order.h).
#ifdef __ANDROID__
    film = film || BbFramegen::MoviePlaying(); // (that one only while frames are generated)
#endif
    const int mode = Mode();
    double phase, whole;
    {
        std::scoped_lock lock{mutex};
        timing.SetReserve(mode > 1 && mode < 100 ? mode : Timing::Margin);
        if (!drawn) timing.Ready(-1.0);
        timing.Taken(NowMs(), blocked_ns / 1e6, slot_wait_ns / 1e6, film || mode <= 0 || mode >= 100);
        phase = timing.Phase();
        whole = timing.Whole();
    }
    Vulkan::FrameLatency::Trace('J', drawn, std::int64_t(phase * 1000), std::int64_t(whole * 1000));
}

void WaitForRead() {
    const int mode = Mode();
    if (mode <= 0) return;
    double ms;
    {
        std::scoped_lock lock{mutex};
        ms = timing.Before(NowMs(), mode >= 100 ? mode - 100.0 : -1.0);
    }
    if (ms > 0.2) std::this_thread::sleep_for(std::chrono::duration<double, std::milli>(ms));
    std::scoped_lock lock{mutex};
    timing.Read(NowMs());
}

} // namespace BbInput

extern "C" void bbgpu_before_pad_read(void) {
    BbInput::WaitForRead();
}

extern "C" int bbgpu_low_latency(void) {
    return BbInput::On() ? 1 : 0;
}

// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <chrono>
#include <atomic>
#include <deque>
#include <functional>

#include "common/debug.h"
#include "common/polyfill_thread.h"
#include "core/libraries/videoout/video_out.h"

#include <condition_variable>
#include <cstdlib>
#include <mutex>
#include <queue>

namespace Vulkan {
struct Frame;
}

namespace Libraries::VideoOut {

struct VideoOutPort {
    SceVideoOutResolutionStatus resolution;
    std::array<VideoOutBuffer, MaxDisplayBuffers> buffer_slots;
    std::array<u64, MaxDisplayBuffers> buffer_labels; // should be contiguous in memory
    static_assert(sizeof(buffer_labels[0]) == 8u);
    std::array<BufferAttributeGroup, MaxDisplayBufferGroups> groups;
    FlipStatus flip_status;
    SceVideoOutVblankStatus vblank_status;
    std::vector<Kernel::OrbisKernelEqueue> flip_events;
    std::vector<Kernel::OrbisKernelEqueue> vblank_events;
    std::mutex vo_mutex;
    std::mutex port_mutex;
    std::condition_variable vo_cv;
    std::condition_variable vblank_cv;
    int flip_rate = 0;
    int prev_index = -1;
    // bbport: flips submitted but not yet processed by the present thread, per buffer. The flip
    // label of a buffer may only be reset while no newer flip of that buffer is in flight,
    // otherwise (A,B,A) resets the label the GPU already wrote for the second A flip.
    std::array<std::atomic<u32>, MaxDisplayBuffers> flips_in_flight{};
    // metaphor-aot, under vo_mutex. A flip counts as in flight from its submission, and the same
    // submission may begin by waiting for the label of its own buffer: the reset that wait needs
    // was skipped because of the flip behind it, and both waited forever. The skipped reset is
    // kept here and done when the command stream waits for the label (it has not written it again
    // then). labels_written: flips whose label the GPU has set and that are not processed yet.
    std::array<bool, MaxDisplayBuffers> reset_owed{};
    std::array<u32, MaxDisplayBuffers> labels_written{};
    bool is_open = false;
    bool is_hdr = false;

    s32 FindFreeGroup() const {
        s32 index = 0;
        while (index < groups.size() && groups[index].is_occupied) {
            index++;
        }
        return index;
    }

    bool IsVoLabel(const u64* address) const {
        const u64* start = &buffer_labels[0];
        const u64* end = &buffer_labels[MaxDisplayBuffers - 1];
        return address >= start && address <= end;
    }

    void WaitVoLabel(const u64* address, auto&& pred) {
        std::unique_lock lk{vo_mutex};
        vo_cv.wait(lk, [&] {
            SettleLocked(address);
            return pred();
        });
    }

    /// The command stream waits for this label: a reset that was put off is done now.
    void SettleVoLabel(const u64* address) {
        if (IsVoLabel(address)) {
            std::scoped_lock lk{vo_mutex};
            SettleLocked(address);
        }
    }

    /// The GPU has set the label of this buffer (end-of-pipe flip): a reset still owed was for
    /// the value before it.
    void NoteLabelWritten(u32 index) {
        std::scoped_lock lk{vo_mutex};
        reset_owed[index] = false;
        ++labels_written[index];
    }

    /// The flip of `index` is processed.
    void NoteFlipProcessed(u32 index, bool eop) {
        std::scoped_lock lk{vo_mutex};
        if (eop && labels_written[index] != 0) {
            --labels_written[index];
        }
        flips_in_flight[index].fetch_sub(1);
    }

    /// Another buffer is shown: the label of `index` is free, now or when it is waited for.
    void ReleaseLabel(u32 index) {
        static const bool old_way = [] {
            const char* env = std::getenv("BB_FLIP_LABEL_OWED"); // 0: as before, for comparison
            return env && env[0] == '0';
        }();
        std::scoped_lock lk{vo_mutex};
        if (flips_in_flight[index].load() == 0) {
            buffer_labels[index] = 0;
            reset_owed[index] = false;
        } else if (!old_way && labels_written[index] == 0) {
            reset_owed[index] = true;
        }
        vo_cv.notify_one();
    }

    void SignalVoLabel() {
        std::scoped_lock lk{vo_mutex};
        vo_cv.notify_one();
    }

private:
    void SettleLocked(const u64* address) {
        const auto index = static_cast<std::size_t>(address - buffer_labels.data());
        if (index < MaxDisplayBuffers && reset_owed[index]) {
            reset_owed[index] = false;
            buffer_labels[index] = 0;
        }
    }

public:
    [[nodiscard]] int NumRegisteredBuffers() const {
        return std::count_if(buffer_slots.cbegin(), buffer_slots.cend(),
                             [](auto& buffer) { return buffer.group_index != -1; });
    }
};

struct ServiceThreadParams {
    u32 unknown;
    bool set_priority;
    u32 priority;
    bool set_affinity;
    u64 affinity;
};

class VideoOutDriver {
public:
    VideoOutDriver(u32 width, u32 height);
    ~VideoOutDriver();

    int Open(const ServiceThreadParams* params);
    void Close(s32 handle);

    VideoOutPort* GetPort(s32 handle);

    int RegisterBuffers(VideoOutPort* port, s32 startIndex, void* const* addresses, s32 bufferNum,
                        const BufferAttribute* attribute);
    int UnregisterBuffers(VideoOutPort* port, s32 attributeIndex);
    int ChangeBufferAttribute(VideoOutPort* port, s32 bufferIndex,
                              const BufferAttribute* attribute);

    bool SubmitFlip(VideoOutPort* port, s32 index, s64 flip_arg, bool is_eop = false);

private:
    struct Request {
        Vulkan::Frame* frame;
        Vulkan::Frame* generated = nullptr; ///< bbport: frame generation, shown half a frame first
        VideoOutPort* port;
        s64 flip_arg;
        s32 index;
        bool eop;
        s64 blocked = 0; ///< PORT-PAD3: bb_input_live.h
        std::chrono::steady_clock::time_point queued{};

        operator bool() const noexcept {
            return frame != nullptr;
        }
    };

    void Flip(const Request& req);
    void DrawBlankFrame(); // Video port out not open
    void DrawLastFrame();  // Used when there is no flip request
    void SubmitFlipInternal(VideoOutPort* port, s32 index, s64 flip_arg, bool is_eop = false);
    void PresentThread(std::stop_token token);
    /// bbport: runs presenter work (acquire, blit, vkQueuePresent) off the vblank thread, in
    /// order. Acquire and present block while the GPU is the bottleneck (much longer on NVIDIA);
    /// on the vblank thread that delayed the guest's vblank events and its frame timing jumped.
    /// The presenter's frame pool still bounds how far the GPU command thread runs ahead.
    void SwapThread(std::stop_token token);
    void RunPresenter(std::function<void()> work, bool if_idle = false);

    std::mutex swap_mutex;
    std::condition_variable_any swap_cv;
    std::deque<std::function<void()>> swap_queue;
    bool swap_busy = false;
    bool separate_swap = true;
    std::jthread swap_thread; ///< before present_thread: destroyed after it

    std::mutex mutex;
    std::condition_variable request_cv; ///< bbport: a flip was queued (immediate flips)
    VideoOutPort main_port{};
    std::jthread present_thread;
    std::queue<Request> requests;
};

} // namespace Libraries::VideoOut

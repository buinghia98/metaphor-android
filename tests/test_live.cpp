// SPDX-License-Identifier: GPL-2.0-or-later
// gpu/shim/bbport_live.h: what of the app's graphics.state is applied to the running game, and when; and the pacing of
// submissions switched while it runs.
#undef NDEBUG
#include <cassert>
#include <cstdio>

#include "bbport_live.h"
#include "bbport_settings.h"
#include "video_core/renderer_vulkan/bb_effects.h"
#include "video_core/renderer_vulkan/vk_submit_pace.h"

int main() {
    using namespace BbLive;
    assert(Parse("a=1\nb=x y\nend=1\n").size() == 2);
    assert(Parse("").empty() && Parse("a=1\n").empty() && Parse("a=1\nend=1").empty() && Parse("a=1\nb=2\nen").empty());
    assert(Parse("junk\n=3\na=\nend=1\n").size() == 1);
    assert(TextureSkip("full", true) == 0 && TextureSkip("half", false) == 1 && TextureSkip("quarter", false) == 2);
    assert(TextureSkip("auto", true) == 1 && TextureSkip("auto", false) == 0 && TextureSkip("?", false) == -1);

    Follower f;
    const std::string start = "preset=3\nshow_fps=0\nend=1\n", changed = "preset=1\nshow_fps=0\nend=1\n";
    f.Start(start);
    assert(f.Read(start).empty() && f.Read(start).empty()); // as started: nothing
    assert(f.Read(changed).empty());                        // seen once: not yet
    Values v = f.Read(changed);
    assert(v.size() == 1 && v["preset"] == "1");
    assert(f.Read(changed).empty());                        // applied once
    assert(f.Read("preset=2\nshow_fps=1\n").empty());       // half written: nothing changes
    assert(f.Read("preset=2\nshow_fps=1\n").empty());
    assert(f.Read("").empty() && f.Read(changed).empty() && f.Read(changed).empty());
    assert(f.Read(start).empty());
    v = f.Read(start);
    assert(v.size() == 1 && v["preset"] == "3");            // put back

    // A key added by hand to the running game's file (the upscaler's diagnosis switches) is applied, once.
    Follower hand;
    hand.Start(start);
    assert(hand.Read(start).empty());
    const std::string added = "preset=3\nshow_fps=0\njitter=0\nend=1\n";
    assert(hand.Read(added).empty());
    Values more = hand.Read(added);
    assert(more.size() == 1 && more["jitter"] == "0" && hand.Read(added).empty());

    // The line removed again: told once, with an empty value. A key the game started with is not.
    const std::string removed = "preset=3\nend=1\n";
    assert(hand.Read(removed).empty());
    Values back = hand.Read(removed);
    assert(back.size() == 1 && back.contains("jitter") && back["jitter"].empty());
    assert(hand.Read(removed).empty());

    // Submissions within the frame, off and on while running; also when started off.
    const auto idle = [] { return false; };
    SubmitPace::Pace on{SubmitPace::Settings::From(nullptr, nullptr, nullptr, true)};
    SubmitPace::Pace off{SubmitPace::Settings::From("0", nullptr, nullptr, true)};
    for (int i = 0; i < 2000; ++i) on.Draw(3000, 1), off.Draw(3000, 1);
    assert(on.Due(idle) && !off.Due(idle));
    SubmitPace::live_on = 0;
    assert(!on.Due(idle));
    SubmitPace::live_on = 1;
    assert(on.Due(idle) && off.Due(idle));
    // "Effects": which anti-aliasing draws are left out.
    namespace Fx = Vulkan::Effects;
    assert(Fx::Parse("full") == Fx::Full && Fx::Parse("reduced") == Fx::Reduced && Fx::Parse("low") == Fx::Low);
    assert(Fx::Parse("1") == -1);
    assert(!Fx::LeaveOutSmaa(Fx::Full, true, false, true) && !Fx::LeaveOutSmaa(Fx::Reduced, false, false, true));
    assert(Fx::LeaveOutSmaa(Fx::Reduced, true, false, true) && Fx::LeaveOutSmaa(Fx::Low, false, false, true));
    Fx::live = Fx::Low;
    assert(Fx::Current() == Fx::Low);
    Fx::live = Fx::Full;
    assert(Fx::Current() == Fx::Full);
    // The app writes "taau" for what the runtime calls "taa".
    assert(BbSettings::UpscalerFromName("taau") == BbSettings::UpscalerTaa &&
           BbSettings::UpscalerFromName("taa") == BbSettings::UpscalerTaa &&
           BbSettings::UpscalerFromName("gsr2") == BbSettings::UpscalerGsr2 &&
           BbSettings::UpscalerFromName("sgsr1") == BbSettings::UpscalerSgsr1 &&
           BbSettings::UpscalerFromName("off") == BbSettings::UpscalerOff &&
           BbSettings::UpscalerFromName("x") == -1);
    assert(Size("1280x720") == (1280ull << 32 | 720) && Size("2560x1440") != 0);
    assert(Size("") == 0 && Size("1280") == 0 && Size("0x0") == 0 && Size("99999x720") == 0 && Size("1280x720x") == 0);

    assert(Cpus("3-7") == (std::vector<int>{3, 4, 5, 6, 7}) && Cpus("0,6,7").size() == 3);
    assert(Cpus("").empty() && Cpus("a").empty() && Cpus("7-3").empty() && Cpus("1,").empty() && Cpus("2000").empty());

    // The frame limit switched 30, 60, 40, 120, 30 while frames are shown: the change is taken between two frames, no
    // frame follows another sooner than the faster of the two periods or later than the slower, and the time the game
    // counts from frame to frame is the wall clock's.
    using namespace std::chrono;
    Slots slots;
    steady_clock::time_point now{seconds(100)};
    const auto period = [](int fps) { return nanoseconds(1000000000 / fps); };
    const auto tick = microseconds(200);
    fps_wanted = 30;
    assert(Commit() && !Commit() && fps_limit == 30);
    slots.period = period(30);
    slots.next = now;
    const steady_clock::time_point begin = now;
    steady_clock::time_point shown = now - period(30);
    nanoseconds game{0};
    int before = 30;
    for (const int fps : {30, 60, 40, 120, 30}) {
        fps_wanted = fps;
        if (Commit()) slots.Change(period(fps));
        const auto until = now + seconds(1);
        int frames = 0;
        while (now < until) {
            if (slots.Due(now)) {
                const nanoseconds step = now - shown;
                if (now != begin) {
                    game += step;
                    const nanoseconds low = period(frames == 0 ? std::max(before, fps) : fps) - tick - tick;
                    const nanoseconds high = period(frames == 0 ? std::min(before, fps) : fps) + tick + tick;
                    assert(step >= low && step <= high);
                }
                shown = now;
                slots.Took(now);
                ++frames;
            }
            now += tick;
        }
        assert(frames >= fps - 1 && frames <= fps + 1);
        before = fps;
    }
    assert(game == shown - begin);
    assert(VblankHz(30) == 60 && VblankHz(40) == 120 && VblankHz(90) == 90 && VblankHz(120) == 120);
    std::puts("PASS: live settings");
    return 0;
}

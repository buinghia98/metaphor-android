// SPDX-License-Identifier: GPL-3.0-or-later
// Mac test of gpu/shim/bb_framegen_pace.h: pacing, movie/gap state, the flow-scale guard, the movie probe.
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>
#include "bb_framegen_pace.h"

using namespace BbFramegen;

static int failures;
#define CHECK(x) do { if (!(x)) { std::printf("line %d: %s\n", __LINE__, #x); ++failures; } } while (0)

struct Run {
    Pacer pacer;
    double now = 0;
    Decision At(double interval, double target, unsigned mult = 2, double hz = 60, bool movie = false) {
        now += interval;
        return pacer.Next(now, target, mult, hz, movie);
    }
};

static void NativeRhythm() {
    Rhythm r;
    CHECK(r.Next(true));
    for (int i = 1; i < Rhythm::Most; ++i) CHECK(r.Next(false)); // a few refusals keep the rhythm
    CHECK(!r.Next(false));
    CHECK(!r.Next(true));
    CHECK(!r.Next(false)); // one good frame is not enough
    CHECK(!r.Next(true) && !r.Next(true) && r.Next(true));
    for (int i = 0; i < 100; ++i) CHECK(r.Next(i % 5 != 0)); // scattered refusals never stop it
    CHECK(!r.Stop());
    CHECK(!r.Next(true) && !r.Next(true) && r.Next(true));
}

static void Targets() {
    CHECK(TargetFps(0, 0) == 60);
    CHECK(TargetFps(1, 0) == 30);
    CHECK(TargetFps(0, 30) == 30);
    CHECK(TargetFps(0, 40) == 40);
    CHECK(TargetFps(1, 60) == 30); // the game asks for 30
    CHECK(TargetFps(0, 120) == 120);
}

static void Counts() {
    CHECK(GeneratedCount(2, 30, 60, 0) == 1);
    CHECK(GeneratedCount(2, 60, 60, 1) == 0);
    CHECK(GeneratedCount(2, 60, 120, 0) == 1);
    CHECK(GeneratedCount(4, 30, 120, 0) == 3);
    CHECK(GeneratedCount(4, 40, 120, 0) == 2);
    CHECK(GeneratedCount(4, 60, 120, 0) == 1);
    CHECK(GeneratedCount(4, 30, 60, 0) == 1);
    CHECK(GeneratedCount(2, 40, 60, 0) == 0);
    CHECK(GeneratedCount(2, 90, 120, 0) == 0);
    CHECK(GeneratedCount(0, 30, 120, 0) == 0);
}

static void Steady() {
    Run r;
    for (unsigned i = 0; i < Pacer::Warmup; ++i) {
        const Decision d = r.At(33.3, 30);
        CHECK(d.feed && d.count == 0);
    }
    const Decision d = r.At(33.3, 30);
    CHECK(d.feed && d.count == 1);
    CHECK(std::fabs(d.spacing_ms - 16.65) < 0.1);
    // x4 on 120 Hz: three frames, 8.3 ms apart.
    Run q;
    Decision e;
    for (int i = 0; i < 10; ++i) e = q.At(33.3, 30, 4, 120);
    CHECK(e.count == 3 && std::fabs(e.spacing_ms - 8.3) < 0.1);
}

static void GapsAndMovies() {
    Run r;
    for (int i = 0; i < 10; ++i) r.At(33.3, 30);
    // A stutter: nothing is made across it, nor for the three frames after.
    Decision d = r.At(250, 30);
    CHECK(d.feed && d.count == 0);
    for (unsigned i = 0; i < Pacer::Settle; ++i) CHECK(r.At(33.3, 30).count == 0);
    CHECK(r.At(33.3, 30).count == 1);
    // A loading screen of seconds: the history fills again first.
    CHECK(r.At(3000, 30).count == 0);
    for (unsigned i = 1; i < Pacer::Warmup; ++i) CHECK(r.At(33.3, 30).count == 0);
    // (the three settle frames run after the warm-up)
    for (unsigned i = 0; i < Pacer::Settle; ++i) CHECK(r.At(33.3, 30).count == 0);
    CHECK(r.At(33.3, 30).count == 1);
    // A movie: the framegen is left alone, then warms up again.
    d = r.At(33.3, 30, 2, 60, true);
    CHECK(!d.feed && d.count == 0);
    for (unsigned i = 0; i < Pacer::Warmup; ++i) {
        d = r.At(33.3, 30);
        CHECK(d.feed && d.count == 0);
    }
    CHECK(r.At(33.3, 30).count == 1);
    // The game goes to 60 on a 60 Hz screen: off at once; back to 30: on after the warm-up.
    d = r.At(16.7, 60);
    CHECK(!d.feed);
    for (int i = 0; i < 20; ++i) r.At(16.7, 60);
    for (unsigned i = 0; i < Pacer::Warmup; ++i) CHECK(r.At(33.3, 30).count == 0);
    CHECK(r.At(33.3, 30).count == 1);
    // A change from 60 to 30 real frames is followed, not taken for gaps.
    Run s;
    for (int i = 0; i < 20; ++i) s.At(16.7, 0, 2, 120);
    for (int i = 0; i < 8; ++i) d = s.At(33.3, 0, 2, 120);
    CHECK(d.count == 1 && std::fabs(d.spacing_ms - 16.65) < 0.1);
}

static void Handover() {
    CHECK(FirstHandMs(100, 90, 16) == 106);  // one spacing after the last one
    CHECK(FirstHandMs(100, 0, 16) == 100);   // long ago: at once
    CHECK(FirstHandMs(100, 99, 16) == 115);
    CHECK(FirstHandMs(100, 130, 16) == 116); // never more than a spacing away
}

static void GuardSteps() {
    Guard guard;
    float flow = 0.75f;
    std::vector<float> steps;
    int floor = 0;
    double fps = 16;
    for (int i = 0; i < 24 * 200; ++i) { // every step helps, the goal of 30 stays out of reach
        const auto r = guard.Frame(1000.0 / fps, 30, flow);
        if (r.flow > 0) steps.push_back(flow = r.flow), fps *= 1.08;
        floor += r.at_floor;
    }
    CHECK(steps.size() == 6 && steps.front() == 0.65f && steps.back() == 0.25f);
    CHECK(floor == 1);
    // The game itself is slow: the first step brings nothing, no other follows.
    Guard slow_game;
    flow = 0.5f;
    int count = 0;
    floor = 0;
    for (int i = 0; i < 24 * 200; ++i) {
        const auto r = slow_game.Frame(1000.0 / (i % 2 ? 24.2 : 23.8), 60, flow);
        if (r.flow > 0) flow = r.flow, ++count;
        floor += r.at_floor;
    }
    CHECK(count == 1 && flow == 0.4f && floor == 1);
    Guard fine;
    for (int i = 0; i < 3000; ++i) CHECK(fine.Frame(1000.0 / 29.9, 30, 0.75f).flow == 0);
    // Slow seconds that do not follow each other do not count.
    Guard broken;
    for (int s = 0; s < 40; ++s) {
        for (int i = 0; i < 25 * 3; ++i) CHECK(broken.Frame(40, 30, 0.75f).flow == 0);
        broken.Interrupt();
    }
}

static void Movie() {
    const auto chunk = [](std::vector<unsigned char>& out, const char* magic, unsigned size) {
        const unsigned char head[] = {static_cast<unsigned char>(magic[0]), static_cast<unsigned char>(magic[1]),
                                      static_cast<unsigned char>(magic[2]), static_cast<unsigned char>(magic[3]),
                                      0, 0, static_cast<unsigned char>(size >> 8), static_cast<unsigned char>(size),
                                      0, 0x18};
        out.insert(out.end(), head, head + sizeof head);
        out.insert(out.end(), size + 8 - sizeof head, 0x11);
    };
    std::vector<unsigned char> video(100, 0);
    chunk(video, "@SFV", 504);
    chunk(video, "@SFA", 200);
    CHECK(HasMovieVideo(video.data(), video.size()));
    CHECK(HasMovieVideo(video.data(), 100 + 40)); // the follower is beyond the block
    std::vector<unsigned char> audio;
    chunk(audio, "@SFA", 504);
    CHECK(!HasMovieVideo(audio.data(), audio.size()));
    std::vector<unsigned char> text(5000, '@');
    CHECK(!HasMovieVideo(text.data(), text.size()));
    std::vector<unsigned char> wrong;
    chunk(wrong, "@SFV", 504);
    wrong.insert(wrong.end(), 64, 0x22);
    wrong.resize(600);
    CHECK(!HasMovieVideo(wrong.data(), wrong.size())); // no chunk follows
    CHECK(!HasMovieVideo(video.data(), 0));
}

/// Ten minutes at 30: frames come on the limiter's beat, one in 200 comes 12 ms late, a thread wakes 0.1 ms late, and a
/// frame is not taken before the last one is handed over. The rate holds, and the wait of one late frame is worn off.
static void NativeDue() {
    const double period = 1000.0 / 30.0, spacing = period / 2;
    double due = 0, free_at = 0, late = 0, worst_end = 0;
    for (int i = 0; i < 18000; ++i) {
        const double comes = i * period + (i % 200 == 100 ? 12.0 : 0.0);
        const double now = std::max(comes, free_at);
        const double first = NextDueMs(now, due, spacing);
        CHECK(first >= now && first <= now + spacing);
        due = first + spacing;
        free_at = due + 0.1;
        late = due - i * period - spacing;
        if (i > 200 && i % 200 == 99) worst_end = std::max(worst_end, late);
    }
    CHECK(worst_end < 3.0);
    CHECK(free_at < 18000 * period + 5.0);
}

int main() {
    NativeRhythm();
    NativeDue();
    Targets();
    Counts();
    Steady();
    GapsAndMovies();
    Handover();
    GuardSteps();
    Movie();
    std::printf(failures ? "FAILED (%d)\n" : "all pacing tests passed\n", failures);
    return failures != 0;
}

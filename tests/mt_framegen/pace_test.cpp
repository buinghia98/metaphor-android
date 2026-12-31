// SPDX-License-Identifier: GPL-3.0-or-later
// Mac test of gpu/shim/bb_framegen_pace.h: pacing, movie/gap state, the flow-scale guard, the movie probe.
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>
#include "bb_film_order.h"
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

/// A film in two sets of planes under the limit of 30: `pictures` a frame, `due` is when a picture comes in the frame (0 to
/// 1). A frame looks for a picture at its start and chooses the set to draw at 0.4: between the two it draws the set before
/// it is filled. The set is then in use, and the next picture comes in only two frames later (seen on the device).
struct FilmResult {
    int moves{}, last{}, backwards{}, held{}, missing{};
};
static FilmResult FilmRun(double due, double pictures, bool move, int frames = 3600, std::uint64_t draws = 9) {
    BbFilm::Watch watch;
    BbFilm::Beat beat;
    FilmResult out;
    std::uint32_t filled[2] = {0, 0}, now = 100;
    int content[2] = {-1, -1}, taken = 0, next = 0, shown = -1, busy = 0;
    double start = 0.0;
    for (int i = 0; i < frames; ++i, ++now) {
        const double jitter = (i * 7919 % 13 - 6) / 100.0;
        const auto ready = [&](double at) { return int(std::floor((start + jitter + at) * pictures - due)); };
        const bool copy = ready(0.0) >= taken && i >= busy;
        if (copy) {
            content[next] = ready(0.0);
            filled[next] = now;
            taken = content[next] + 1;
            next ^= 1;
            watch.Filled(now);
        } else {
            ++out.missing;
        }
        const bool early = !copy && i >= busy && ready(0.4) >= taken;
        if (early) busy = i + 3;
        const int draw = early ? next : next ^ 1;
        watch.Drawn(filled[draw]);
        const auto seen = watch.Next(now + 1);
        if (BbFilm::GivesWay(seen, draws)) {
            ++out.held;
        } else {
            if (content[draw] < shown) ++out.backwards;
            shown = content[draw];
        }
        const double part = beat.Next(seen);
        if (move && part > 0) start += part, ++out.moves, out.last = i;
        start += 1.0;
    }
    return out;
}

/// What a frame brought, from the recordings of the device: "." a new picture, "-" none, "S" none and the older set drawn.
static int Moves(const char* frames, int* first = nullptr) {
    BbFilm::Beat beat;
    int moves = 0;
    for (int i = 0; frames[i]; ++i) {
        if (beat.Next({true, frames[i] == '.', frames[i] == 'S'}) > 0 && moves++ == 0 && first) *first = i;
    }
    return moves;
}

static void Films() {
    BbFilm::Watch still; // no film: nothing is ever held back
    still.Drawn(5);
    CHECK(!still.Next(6).stale);
    BbFilm::Watch w;
    w.Filled(10), w.Drawn(10);
    CHECK(w.Next(11).fresh);
    w.Filled(11), w.Drawn(11);
    CHECK(!w.Next(12).stale);
    w.Drawn(10);
    CHECK(w.Next(13).stale); // the set before
    w.Drawn(11);
    CHECK(!w.Next(14).stale); // the last one again
    CHECK(!w.Next(15).stale); // nothing said: as before
    w.Drawn(10), w.Drawn(11);
    CHECK(!w.Next(16).stale); // one of the planes is of the last picture
    w.Drawn(10);
    CHECK(!w.Next(60).film); // the film is over
    // The release's film at its bad place, 150 frames as recorded: moved within the first second.
    int first = 0;
    CHECK(Moves("..-..-.-..S--....S--..S--..S--.....S--..S--..S--..S--.........S--........S--.......S--..S--....S--...S--...S--..S--.-"
                "..-.-..-.-......S--...S--..S--..S", &first) >= 1);
    CHECK(first < 40);
    // The developers' logos, a film's start, the loop after it: one older set at a change of film or a hitch.
    CHECK(Moves(".........................................S-----------------.--.........S--............................") == 0);
    CHECK(Moves("..........................................S-------------------..-..-..................................") == 0);
    CHECK(Moves(".........S--.......................................................................................") == 0);
    CHECK(Moves("..-..-.-.-.......S--...............................................................................") == 0);
    CHECK(Moves("........................S-------------................S--..........................................") == 0);
    // 24 and 25 a second with the older set in every gap: no place is better.
    BbFilm::Beat even, five;
    for (int i = 0; i < 3000; ++i) {
        CHECK(even.Next({true, i % 5 != 4, i % 5 == 4}) == 0.0);
        CHECK(five.Next({true, i % 6 != 5, i % 6 == 5}) == 0.0);
    }
    // A film that no place helps: not for ever.
    BbFilm::Beat bad;
    int moves = 0;
    for (int i = 0; i < 20000; ++i) moves += bad.Next({true, i % 3 == 0, i % 3 == 1}) > 0;
    CHECK(moves == BbFilm::Beat::Tries);
    // A good place that is lost after minutes (a hitch of the game) is looked for again, each time.
    BbFilm::Beat seldom;
    moves = 0;
    for (int i = 0; i < 20000; ++i) moves += seldom.Next({true, i % 2000 < 1970 || i % 2000 > 1980 || i % 3 == 0, i % 2000 >= 1970 && i % 2000 <= 1980 && i % 3 == 1}) > 0;
    CHECK(moves == 10);

    // Two minutes of a film at each rate, wherever it starts.
    for (const auto& [name, rate] : std::initializer_list<std::pair<const char*, double>>{
             {"23.976", 0.7992}, {"24", 0.8}, {"25", 25.0 / 30}, {"29.97", 0.999}, {"30", 1.0}, {"60", 2.0}}) {
        int most = 0, last = 0, held = 0, missing = 0, without = 0;
        for (double due = 0.0; due < 1.0; due += 0.05) {
            const FilmResult r = FilmRun(due, rate, true), still = FilmRun(due, rate, false);
            CHECK(r.backwards == 0);
            most = std::max(most, r.moves), last = std::max(last, r.last);
            held = std::max(held, r.held), missing = std::max(missing, r.missing), without = std::max(without, still.missing);
        }
        std::printf("film of %s at limit 30: at most %d moves, the last at frame %d; held %d, without a picture %d (never moved: %d)\n",
                    name, most, last, held, missing, without);
        CHECK(most <= BbFilm::Beat::Tries);
        if (rate == 1.0) CHECK(most >= 1 && last < 120 && missing < 40 && without > 900);
        if (rate == 2.0) CHECK(most == 0 && held == 0);
    }
    // The hold: a menu over a film of 24 a second keeps its frames, but for the first seconds; the film alone is held; a
    // film of 30 is held with an interface too.
    CHECK(FilmRun(0.3, 0.8, true, 3600, 60).held <= BbFilm::Watch::Slower / 4);
    CHECK(FilmRun(0.3, 0.8, true, 3600, 9).backwards == 0);
    CHECK(FilmRun(0.2, 1.0, true, 3600, 60).backwards == 0);
}

int main() {
    Films();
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

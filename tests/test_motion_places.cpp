// SPDX-License-Identifier: GPL-2.0-or-later
// PORT-PAD3: equal meshes told apart by their place (no game, Vulkan device or window).
#undef NDEBUG
#include <bit>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <limits>
#include <map>
#include <utility>
#include <vector>
#include "video_core/renderer_vulkan/motion_places.h"

using namespace Vulkan::Motion;

static Places::World At(float x, float z = 0, float turn = 1) {
    Places::World w{};
    w[0] = std::bit_cast<uint32_t>(turn);
    w[3] = std::bit_cast<uint32_t>(x);
    w[11] = std::bit_cast<uint32_t>(z);
    return w;
}

// The history as ObjectMotion keeps it: vertices stored by number and turn, loaded by them in the next frame. Counts what
// got its own last vertices, none, or another thing's.
struct Scene {
    Places places;
    std::map<std::pair<uint64_t, int>, int> stored, storing;
    std::map<uint64_t, int> turns;
    int own = 0, none = 0, wrong = 0;
    void Next(float seconds) {
        places.NextFrame(seconds);
        stored.swap(storing);
        storing.clear();
        turns.clear();
    }
    void Count() { own = none = wrong = 0; }
    Places::Found Draw(int thing, const Places::Key& key, const Places::World& world, bool skinned) {
        const auto found = places.Find(key, world, skinned);
        if (skinned || (found.known && !found.rest)) {
            const std::pair<uint64_t, int> at{found.object, turns[found.object]++};
            const auto load = stored.find(at);
            ++(load == stored.end() ? none : load->second == thing ? own : wrong);
            storing[at] = thing;
        }
        return found;
    }
};

// Metaphor's hero, 1100 units a second, from standing; `pattern`: the frames' times over and over.
static void Runs(std::vector<float> pattern, float speed, int lost, float clock = 0) {
    const Places::Key hero{.shader = 5, .indices = 6, .index_count = 1200, .instances = 1};
    for (const bool skinned : {false, true}) {
        Scene scene;
        float x = 0;
        for (int i = 0; i < 5; ++i) {
            scene.Draw(1, hero, At(x), skinned);
            scene.Next(pattern[0]);
        }
        for (int run = 0; run < 3; ++run) { // run, stop, run
            scene.Count();
            for (int i = 0; i < 40; ++i) {
                const float dt = pattern[i % pattern.size()];
                if (i || run) scene.Next(dt * (i % 2 ? 1 + clock : 1 - clock)); // (our clock is not the game's)
                scene.Draw(1, hero, At(x += speed * dt), skinned);
            }
            if (scene.own < 40 - lost || scene.wrong) {
                std::printf("runs %.0f at %.0f ms: %d own, %d none, %d wrong\n", speed, pattern[0] * 1000, scene.own, scene.none, scene.wrong);
            }
            assert(scene.own >= 40 - lost && !scene.wrong);
            for (int i = 0; i < 5; ++i) {
                scene.Next(pattern[0]);
                assert(scene.Draw(1, hero, At(x), skinned).rest);
            }
        }
        // One picture shown twice does not stop a runner.
        for (int i = 0; i < 6; ++i) {
            scene.Next(pattern[0]);
            scene.Draw(1, hero, At(x += speed * pattern[0]), skinned);
        }
        scene.Next(pattern[0]);
        scene.Draw(1, hero, At(x), skinned);
        scene.Next(pattern[0]);
        assert(scene.Draw(1, hero, At(x += speed * pattern[0]), skinned).known);
    }
}

// Things at rest in a row that come into view and leave it, `a_frame` at a time, drawn forwards or backwards.
static void Turning(float apart, int a_frame, bool backwards, bool skinned) {
    const Places::Key post{.shader = 8, .indices = 9, .index_count = 90, .instances = 1};
    Scene scene;
    for (int frame = 0; frame < 60; ++frame) {
        if (frame) scene.Next(1.0f / 30);
        const int from = frame * a_frame;
        for (int k = 0; k < 12; ++k) {
            const int n = from + (backwards ? 11 - k : k);
            const auto found = scene.Draw(n, post, At(n * apart), skinned);
            assert(!found.known || found.rest || n >= from + 12 - a_frame); // seen before: at rest
        }
    }
    if (scene.wrong) {
        std::printf("row %.1f apart, %d a frame, backwards %d, skinned %d: %d own, %d none, %d wrong, %llu withdrawn\n", apart, a_frame, backwards, skinned,
                    scene.own, scene.none, scene.wrong, (unsigned long long)scene.places.stats.withdrawn);
    }
    assert(!scene.wrong);
}

static void Equals() {
    const Places::Key walker{.shader = 9, .indices = 7, .index_count = 900, .instances = 1};
    const float dt = 1.0f / 30;
    // Two that cross 5 apart and part, in either order; then the one drawn first leaves the view.
    for (const bool swapped : {false, true}) {
        for (const float speed : {150.0f, 1100.0f}) {
            Scene scene;
            uint64_t ids[2]{};
            const auto both = [&](int i) {
                for (int k = 0; k < 2; ++k) {
                    const int n = swapped ? 1 - k : k;
                    const float x = (n ? 1 : -1) * (400.0f - speed * dt * i);
                    ids[n] = scene.Draw(n, walker, At(x, n * 5.0f), true).object;
                }
            };
            const int frames = int(800 / (speed * dt));
            for (int i = 0; i < frames; ++i) {
                if (i) scene.Next(dt);
                both(i);
            }
            assert(ids[0] != ids[1] && !scene.wrong);
            scene.Next(dt);
            const float x = -(400.0f - speed * dt * frames);
            assert(scene.Draw(0, walker, At(x), true).object == ids[0] && !scene.wrong);
        }
    }
    // One comes out from behind something where an equal walks (the review's S2), drawn before it: the first picture may be
    // wrong, no later one, and each has a number of its own for good.
    Scene scene;
    for (int i = 0; i < 40; ++i) {
        if (i) scene.Next(dt);
        if (i == 11) scene.Count();
        uint64_t late = 0;
        if (i >= 10) late = scene.Draw(2, walker, At(5.0f * i - 12 - 9.0f * (i - 10)), true).object;
        const auto old = scene.Draw(1, walker, At(5.0f * i), true).object;
        assert(late != old);
    }
    assert(!scene.wrong);
    scene.Next(dt);
    scene.Draw(1, walker, At(5.0f * 40), true);
    assert(!scene.wrong);
    // Equals with one matrix (their vertices are in the world already) are told by their turn.
    Scene one;
    for (int i = 0; i < 2; ++i) {
        if (i) one.Next(dt);
        one.Draw(1, walker, At(0), true);
        one.Draw(2, walker, At(0), true);
    }
    assert(one.own == 2 && !one.wrong);
    // They are reported when their vertex buffers differ; the same thing drawn twice is not.
    Places equal;
    for (int i = 0; i < 2; ++i) {
        if (i) equal.NextFrame();
        assert(!equal.Find(walker, At(0), true, 11).shared);
        assert(!equal.Find(walker, At(0), true, 11).shared);
        assert(equal.Find(walker, At(0), true, 12).shared == (i > 0));
    }
}

// A sprint with one jolt of 50 to 120 ms. Our clock shows it one frame before the game's long step, with it or one frame
// after it, with or without a short time behind it; straight on and turning by half a circle a second. No frame is lost.
static void Jolts() {
    const Places::Key hero{.shader = 5, .indices = 6, .index_count = 1200, .instances = 1};
    int lost = 0, runs = 0;
    for (const float rate : {60.0f, 30.0f, 26.0f, 20.0f}) {
        for (int ms = 50; ms <= 120; ms += 5) {
            for (int run = 0; run < 48; ++run) {
                const float frame = 1 / rate, jolt = ms / 1000.0f, speed = run & 1 ? 1100 : 1300, turn = run & 2 ? 3.1416f : 0;
                const bool skinned = run & 4, catches_up = run & 8;
                const int clock = 9 + run / 16;
                Places places;
                float x = 0, z = 0, angle = 0;
                for (int i = 0; i < 24; ++i) {
                    const float game = i == 10 ? jolt : frame;
                    if (i) places.NextFrame(i == clock ? jolt : catches_up && i == clock + 1 ? std::max(2 * frame - jolt, 0.004f) : frame);
                    angle += turn * game;
                    x += speed * game * std::cos(angle);
                    z += speed * game * std::sin(angle);
                    lost += !places.Find(hero, At(x, z), skinned).known && i > 3;
                }
                ++runs;
            }
        }
    }
    if (lost) std::printf("jolts: %d frames lost in %d sprints\n", lost, runs);
    assert(!lost);
}

// Equals that walk one behind the other, or side by side, or towards each other, with a jolt every eighth frame: nobody
// gets another one's vertices.
static void JoltedEquals() {
    const Places::Key walker{.shader = 9, .indices = 7, .index_count = 900, .instances = 1};
    for (int run = 0; run < 48; ++run) {
        const float apart = run & 1 ? 60 : 90, speed = run & 2 ? 150 : 250;
        const bool backwards = run & 4, facing = run & 8;
        const int clock = run / 16;
        Scene scene;
        float way = 0;
        for (int i = 0; i < 80; ++i) {
            if (i) scene.Next(i % 8 == 3 + clock ? 0.1f : 1.0f / 30);
            way += speed * (i % 8 == 4 ? 0.1f : 1.0f / 30);
            for (int k = 0; k < 6; ++k) {
                const int n = backwards ? 5 - k : k;
                if (i > 40 && n == 2) continue; // (leaves the view)
                scene.Draw(n, walker, facing && n % 2 ? At(2000 - way, n * apart) : At(way + n * apart, facing ? n * apart : 0), true);
            }
        }
        if (scene.wrong) std::printf("jolted equals, run %d: %d own, %d none, %d wrong\n", run, scene.own, scene.none, scene.wrong);
        assert(!scene.wrong && scene.none <= 6);
    }
}

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    for (const float fps : {20.0f, 26.0f, 30.0f, 60.0f}) {
        Runs({1 / fps}, 1100, 2);
        Runs({1 / fps}, 150, 2);
        Runs({1 / fps}, 2500, 3); // (a cart twice as fast as he)
    }
    Runs({1 / 30.0f, 1 / 30.0f, 1 / 30.0f, 0.084f}, 1100, 2);
    Runs({0.025f, 0.042f}, 1100, 2);
    Runs({1 / 30.0f}, 1100, 2, 0.3f);
    Runs({1 / 20.0f}, 1100, 2, 0.3f);
    for (const float apart : {12.0f, 35.1f, 60.0f, 100.0f, 300.0f}) {
        for (const int a_frame : {1, 2, 5}) {
            for (const bool backwards : {false, true}) {
                Turning(apart, a_frame, backwards, false);
                // (Skinned ones nearer than a first step, 15 a frame at 30: a newcomer drawn before its neighbour may
                // get that one's vertices in its first frame. Bodies do not stand so close.)
                if (apart > 15) Turning(apart, a_frame, backwards, true);
            }
        }
    }
    Equals();
    Jolts();
    JoltedEquals();

    const Places::Key pole{.shader = 1, .indices = 2, .index_count = 300, .instances = 1};
    Places places;
    const auto a = places.Find(pole, At(0)), b = places.Find(pole, At(500)), c = places.Find(pole, At(1000));
    assert(!a.known && !b.known && a.object && a.object != b.object && b.object != c.object);

    // The first one leaves the view: the others stay who they are and at rest. By their turn both would "move" 500.
    places.NextFrame();
    auto b1 = places.Find(pole, At(500)), c1 = places.Find(pole, At(1000));
    assert(b1.rest && c1.rest && b1.object == b.object && c1.object == c.object);

    // It comes back, first in turn: new, not its neighbour; and drawn in another order nothing changes.
    places.NextFrame();
    const auto a2 = places.Find(pole, At(0)), c2 = places.Find(pole, At(1000)), b2 = places.Find(pole, At(500));
    assert(!a2.known && !a2.rest && a2.object != b.object && b2.object == b.object && c2.object == c.object);
    assert(b2.rest && c2.rest && places.stats.refused == 1);

    // Two walkers of one mesh, 60 apart, 8 a frame; one more comes in between turns and before them.
    const Places::Key walker{.shader = 9, .indices = 7, .index_count = 900, .instances = 1};
    places.NextFrame();
    const auto w1 = places.Find(walker, At(0, 100)), w2 = places.Find(walker, At(60, 100));
    for (int i = 1; i < 20; ++i) {
        places.NextFrame();
        if (i > 9) places.Find(walker, At(-300.0f, 100));
        const auto n2 = places.Find(walker, At(60 + 8.0f * i, 100)), n1 = places.Find(walker, At(8.0f * i, 100));
        assert(n1.object == w1.object && n2.object == w2.object && !n1.rest && n1.known && n2.known);
    }
    // One stops, one turns on the spot.
    places.NextFrame();
    assert(places.Find(walker, At(8.0f * 19, 100)).rest);
    const auto turned = places.Find(walker, At(60 + 8.0f * 19, 100, 0.5f));
    assert(turned.known && !turned.rest && turned.object == w2.object);

    // Something fast (100 a frame) once it is known to be; a long frame doubles its step.
    const Places::Key cart{.shader = 3, .indices = 4, .index_count = 60, .instances = 1};
    float x = 0, step = 30;
    uint64_t object = places.Find(cart, At(x)).object;
    for (; step < 100; step *= 1.4f) {
        places.NextFrame();
        const auto n = places.Find(cart, At(x += step));
        assert(n.known && n.object == object);
    }
    places.NextFrame();
    assert(places.Find(cart, At(x + 2 * step)).object == object);

    // Another mesh is another thing; a frame left out forgets; a broken matrix is new.
    places.NextFrame();
    assert(!places.Find({.shader = 3, .indices = 5, .index_count = 60, .instances = 1}, At(x)).known);
    places.NextFrame();
    places.NextFrame();
    assert(!places.Find(cart, At(x)).known);
    places.NextFrame();
    const auto broken = places.Find(cart, At(std::numeric_limits<float>::quiet_NaN()));
    assert(!broken.known && !broken.rest);
    std::puts("Motion places: PASS (rest, leaving, coming, order, walkers, speed, slow frames, jolts, rows, crossing, numbers)");
}

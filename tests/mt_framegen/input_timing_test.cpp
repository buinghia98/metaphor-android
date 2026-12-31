// SPDX-License-Identifier: GPL-2.0-or-later
// PORT-PAD3: bb_input_timing.h against a model of the game: one thread reads the pad and makes the next frame, a second one
// hands it over, the command thread records it, the chip draws it, the frame limit takes it. Times as measured on the Pad 3.
// What the command thread waits for the chip is in the model but not told to the controller, as in the game (bb_input_live.h).
#include <cstdio>
#include <random>
#include <vector>
#include "bb_framegen_pace.h"
#include "bb_input_timing.h"

namespace {
struct Scene {
    const char* name;
    double game, record, chip, between; ///< ms: the update, recording, drawing, the generated picture
    bool queue;                         ///< two finished frames may wait for their slots (a menu)
};
struct Result {
    double fps, latency;
    int late;
};

Result Run(const Scene& s, bool on, double noise, int hitch_every, unsigned seed, double reserve = BbInput::Timing::Margin,
           int reads = 1, double apart = 0.0) {
    std::mt19937 random{seed};
    std::normal_distribution<double> normal{0.0, noise};
    BbInput::Timing timing;
    timing.SetReserve(reserve);
    const int n = 1800;
    const double limit = 1000.0 / 30.0;
    std::vector<double> read(n), made(n), over(n), recorded(n), drawn(n), taken(n);
    std::vector<double> game_wait(n), blocked(n), slot_wait(n);
    double next_slot = 0, sum = 0;
    int counted = 0, told = 0, handed = 0, late = 0;
    const auto at = [](const std::vector<double>& v, int i) { return i < 0 ? 0.0 : v[i]; };
    for (int i = 0; i < n; ++i) {
        const double call = std::max(at(made, i - 1), at(over, i - 2)) + 0.1;
        // What happened up to this call.
        while (handed < i && (over[handed] <= call || (told < i && taken[told] <= call && told >= handed))) {
            timing.Waited(game_wait[handed++]);
            timing.Submitted();
        }
        while (told < i && taken[told] <= call) {
            if (drawn[told] > taken[told]) timing.Ready(-1.0);
            timing.Taken(taken[told], 0.0, slot_wait[told], !on);
            ++told;
        }
        read[i] = call + timing.Before(call);
        timing.Read(read[i]);
        double again = read[i];
        for (int k = 1; k < reads; ++k) {
            again += apart;
            again += timing.Before(again);
            timing.Read(again);
        }
        again -= (reads - 1) * apart; // (the time between the reads is part of the update)
        made[i] = again + std::max(2.0, s.game + normal(random)) + (hitch_every && i % hitch_every == hitch_every - 1 ? 50.0 : 0.0);
        const double start = std::max(at(over, i - 1) + 0.05, made[i]);
        game_wait[i] = std::max(0.0, at(recorded, i - 1) - start);
        const double begin = start + game_wait[i];
        over[i] = begin + 3.5;
        double reached = begin + std::max(4.0, s.record + normal(random));
        if (i >= 2) reached = std::max(reached, taken[i - 2] + (s.queue ? 1.0 : s.record / 2));
        blocked[i] = std::max(0.0, at(drawn, i - 1) - reached);
        recorded[i] = reached + blocked[i];
        drawn[i] = std::max(std::max(at(drawn, i - 1), begin + 0.3 * s.record) + s.chip + s.between + normal(random) / 2, recorded[i] + 2.0);
        taken[i] = std::max(recorded[i], next_slot);
        slot_wait[i] = taken[i] - recorded[i];
        next_slot = taken[i] - next_slot < 2.0 ? next_slot + limit : taken[i] + limit;
        if (i > 600) {
            sum += std::max(taken[i], drawn[i]) - read[i];
            late += taken[i] - taken[i - 1] > limit + 8.0;
            ++counted;
        }
    }
    return {1000.0 * (n - 601) / (taken[n - 1] - taken[600]), sum / counted, late};
}
} // namespace

int main() {
    const Scene scenes[] = {{"at the chip's limit", 13, 16, 31.5, 4.5, false},
                            {"room to spare", 13, 16, 20, 3.0, false},
                            {"just enough", 13, 16, 27, 4.0, false},
                            {"slow processor", 24, 22, 20, 3.0, false},
                            {"a menu", 6, 8, 4, 0.0, true}};
    int failed = 0;
    for (const double noise : {0.3, 1.5}) {
        for (const int hitch : {0, 97}) {
            for (const Scene& s : scenes) {
                const Result off = Run(s, false, noise, hitch, 7), on = Run(s, true, noise, hitch, 7);
                // The frames that stood in line hid a late one of the game (50 ms here); without them each is seen, once. That
                // is the price of it, so the test says it: never more than one or two for each, three where the chip has nothing to catch up with.
                const int hitches = hitch ? 1200 / hitch : 0;
                const bool ok = on.latency < off.latency - 8.0 && on.late <= off.late + (s.chip + s.between > 33.3 ? hitches * 3 : hitches * 3 / 2) &&
                                on.fps > off.fps * (hitch ? 0.985 : 0.999);
                std::printf("%-20s noise %.1f hitch %2d: %.2f fps %.1f ms %d late -> %.2f fps %.1f ms %d late%s\n", s.name, noise,
                            hitch, off.fps, off.latency, off.late, on.fps, on.latency, on.late, ok ? "" : "  FAILED");
                failed += !ok;
            }
        }
    }
    // More than one read a frame (not seen in Metaphor): only the first waits, no frame may be lost.
    for (const double apart : {0.05, 6.0}) {
        for (const int reads : {2, 5}) {
            for (const Scene& s : scenes) {
                const double gap = std::min(apart, s.game / reads);
                const Result off = Run(s, false, 1.0, 0, 7, 5.0, reads, gap), on = Run(s, true, 1.0, 0, 7, 5.0, reads, gap);
                const bool ok = on.fps > off.fps * 0.995 && on.latency < off.latency + 1.0;
                std::printf("%d reads a frame, %.2f ms apart, %-20s %.2f fps %.1f ms -> %.2f fps %.1f ms%s\n", reads, gap, s.name, off.fps,
                            off.latency, on.fps, on.latency, ok ? "" : "  FAILED");
                failed += !ok;
            }
        }
    }
    for (const double reserve : {5.0, 15.0, 25.0, 40.0}) {
        const Result r = Run(scenes[1], true, 1.0, 97, 7, reserve);
        std::printf("reserve %.0f: %.1f ms, %d late\n", reserve, r.latency, r.late);
    }
    // Pictures that pile up before the screen: one is left out and the pile is gone; where leaving out does not help
    // (the pile is the chip's work) the tries become rare; never below the target, never when off.
    const auto drained = [](int pile, bool helps, int most) {
        BbFramegen::Drain drain;
        int left = 0;
        for (int i = 0; i < 18000; ++i) {
            if (drain.Skip(unsigned(pile), most)) {
                ++left;
                pile -= helps;
            }
        }
        return left;
    };
    std::printf("left out in 10 minutes: pile of 4 %d, no use %d, at the target %d, off %d\n", drained(4, true, 2), drained(3, false, 2),
                drained(2, true, 2), drained(4, true, 0));
    failed += drained(4, true, 2) != 2 || drained(3, false, 2) > 20 || drained(2, true, 2) || drained(4, true, 0);
    // After a time of useless tries and a calm one, a pile that can be helped is helped at once.
    {
        BbFramegen::Drain drain;
        for (int i = 0; i < 18000; ++i) drain.Skip(3, 2);
        for (int i = 0; i < 700; ++i) failed += drain.Skip(2, 2);
        int waits = 0;
        while (waits < 5000 && !drain.Skip(4, 2)) ++waits;
        std::printf("after a calm time a pile stands for %d cycles\n", waits);
        failed += waits > 60;
    }
    if (failed) return 1;
    std::printf("input timing: passed\n");
}

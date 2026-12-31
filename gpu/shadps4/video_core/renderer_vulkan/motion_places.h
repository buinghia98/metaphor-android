// SPDX-License-Identifier: GPL-2.0-or-later
// PORT-PAD3: which object of the last frame a title's draw is, by where it stands (tests/test_motion_places.cpp).
//
// Equal meshes (lamp posts, flags, hedges, passers-by) are drawn with the same program and the same indices. Counted
// by their turn, one leaving the view makes every later one its neighbour: a thing at rest then seems to move and gets
// its neighbour's last vertices, a vector hundreds of pixels long. The matrix local to world tells them apart: the
// same matrix last frame, whatever its turn, is a thing at rest (the camera's vector is exact for it). Else the nearest one,
// if that is as near as something moving can have been and no other thing took it; a thing that comes into view
// beside its equals has none.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#include "video_core/renderer_vulkan/motion_history.h"

namespace Vulkan::Motion {

class Places {
public:
    using World = std::array<uint32_t, 16>; ///< local to world, rows times a column vector
    using Key = History::GateKey;           ///< (its occurrence stays 0)

    // World units are centimetres. By time, not by frame: Metaphor's hero sprints at about 1100 a second, 36 a frame at 30
    // frames a second, 42 at 26 and over 90 in a long frame.
    // A step is taken at once when it is no longer than the last one and Start together, or twice the last one (a long
    // frame). A longer one is only noted, and believed when it comes again in the next frame: a sprint from standing is
    // followed from its second frame on, at any rate of frames, and a figure beside its equal is not taken for it.
    static constexpr float Start = 450.0f;  ///< a second (15 a frame at 30)
    static constexpr float Rigid = 1200.0f; ///< a second: the first step of a thing whose equals keep no vertices at rest: a
                                            ///< wrong past gives it none, and is withdrawn when the frame ends
    static constexpr float Guess = 3600.0f; ///< a second: a longer step is not noted
    // Our clock and the game's are not in step: after a jolt the long step may come one frame before or after the long
    // time. So the speed is the mean of up to three frames, the limits go by the longest of the last three, and what is
    // followed may be further on along its own way, as far as it gets in Jolt.
    static constexpr float Jolt = 0.13f; ///< seconds

    struct Found {
        uint64_t object = 0; ///< the same number as long as it is followed, never 0
        bool rest = false;   ///< the matrix is last frame's
        bool known = false;  ///< it was there last frame
        bool shared = false; ///< at rest, and a draw with other vertex buffers had its very matrix in this frame
    };
    struct Stats {
        uint64_t draws{}, rest{}, moved{}, fresh{}, refused{}, equals{};
        uint64_t confirmed{}; ///< of `moved`: a refused step that came again
        uint64_t taken{};     ///< nearest ones left out, because another thing had them
        uint64_t withdrawn{}; ///< a past that proved to stand where it stood
        float farthest = 0;   ///< the longest step taken for a movement
    } stats;

    /// `skinned`: its vertices are kept in every frame, at rest too. `buffers`: its vertex buffers, for Found::shared only.
    Found Find(const Key& key, const World& world, bool skinned = false, uint64_t buffers = 0) {
        ++stats.draws;
        const float at[3] = {Float(world[3]), Float(world[7]), Float(world[11])};
        const uint32_t* first = previous_first.find(key);
        uint32_t same = 0, near = 0, ahead = 0, seen = 0, others = 0, ways = 0; // index + 1
        float nearest = 0, closest = 0;
        bool guessed = false, taken = false;
        for (uint32_t i = first ? *first : 0; i; i = previous[i - 1].next) {
            const Seen& s = previous[i - 1];
            ++others;
            if (s.world == world) {
                same = i;
                break;
            }
            float straight = 0, led = 0, last = 0, along = 0, stride = 0;
            for (int k = 0; k < 3; ++k) {
                const float d = at[k] - s.at[k], by = s.speed[k] * seconds;
                straight += d * d;
                led += (d - by) * (d - by);
                last += by * by;
                along += d * s.step[0][k];
                stride += s.step[0][k] * s.step[0][k];
            }
            const float way = stride > 0 ? std::clamp(along / std::sqrt(stride), 0.0f, s.pace * Jolt) : 0;
            const float off = std::sqrt(std::max(straight - (stride > 0 ? 2 * way * along / std::sqrt(stride) - way * way : 0), 0.0f)); // from its way
            straight = std::sqrt(straight);
            led = std::sqrt(led);
            last = std::sqrt(last);
            // From where its speed leads, or (what stops or turns) from its place. A guessed speed must come again.
            const float distance = s.guess ? led : std::min(straight, led);
            const float most = s.guess                  ? std::max(0.5f * last, 0.5f * Start * reach)
                               : !skinned && last == 0 ? Rigid * reach
                                                       : std::max(Start * reach + last, 2.0f * last);
            const bool other = s.taker && !(current[s.taker - 1].world == world);
            if (distance <= most || (s.guess && straight <= Start * reach)) { // (false for what is not a number)
                if (other) {
                    taken = true;
                } else if (!near || distance < nearest) {
                    near = i;
                    nearest = distance;
                    guessed = s.guess;
                }
            } else if (!other && !s.guess && s.steps && off <= 0.5f * (std::min(Start, s.pace) * seconds + way)) {
                ahead = i;
                ++ways;
            } else if (!other && straight <= Guess * reach && (!seen || straight < closest)) {
                seen = i; // too far to be taken for it, unless it goes on so
                closest = straight;
            }
        }
        stats.equals += others > 1;
        if (!near && ways == 1) near = ahead; // (only when none is where it should be, and there is no choice)
        Seen now{.world = world, .at = {at[0], at[1], at[2]}};
        Found found;
        if (same) {
            Seen& s = previous[same - 1];
            found = {s.object, true, true, s.stayed && s.buffers != buffers};
            s.stayed = true;
            s.buffers = buffers;
            now.still = uint8_t(std::min(s.still + 1, 2));
            if (now.still < 2 && !s.guess) { // (one picture shown twice does not stop a runner)
                std::copy(s.speed, s.speed + 3, now.speed);
                std::copy(&s.step[0][0], &s.step[0][0] + 6, &now.step[0][0]);
                now.steps = s.steps;
                now.pace = s.pace;
            }
            ++stats.rest;
        } else if (near) {
            Seen& s = previous[near - 1];
            found = {s.object, false, true};
            s.taker = uint32_t(current.size() + 1);
            now.from = near;
            stats.farthest = std::max(stats.farthest, Went(now, s));
            stats.confirmed += guessed;
            ++stats.moved;
        } else {
            // (one with the very matrix of another new one shares its number from the start: their turn tells them apart)
            const uint32_t* now_first = current_first.find(key);
            for (uint32_t i = now_first ? *now_first : 0; i && !found.object; i = current[i - 1].next) {
                if (current[i - 1].world == world) found.object = current[i - 1].object;
            }
            if (!found.object) found.object = ++objects;
            if (seen) {
                now.from = seen;
                now.guess = true;
                Went(now, previous[seen - 1]);
            }
            ++(others ? stats.refused : stats.fresh);
        }
        stats.taken += taken && !near && !same;
        now.object = found.object;
        uint32_t& head = current_first[key];
        now.next = head;
        current.push_back(now);
        head = uint32_t(current.size());
        return found;
    }

    /// `frame_seconds`: from the start of the frame that ends to the start of the one that begins.
    void NextFrame(float frame_seconds = 1.0f / 30.0f) {
        // Only now is it known who stood still: what was taken for the past of another thing and is where it was, is not
        // it. (Poles that come into view one after the other would else hand a number on.)
        for (Seen& s : current) {
            if (s.from && previous[s.from - 1].stayed) {
                if (!s.guess) {
                    s.object = ++objects;
                    ++stats.withdrawn;
                }
                s.guess = false;
                std::fill(s.speed, s.speed + 3, 0.0f);
                s.steps = 0;
                s.pace = 0;
            }
        }
        previous.swap(current);
        previous_first.swap(current_first);
        current.clear();
        current_first.clear();
        times[2] = times[1];
        times[1] = times[0];
        times[0] = seconds = std::clamp(frame_seconds, 1.0f / 120.0f, 0.13f);
        reach = std::min(std::max({times[0], times[1], times[2]}), 0.1f);
    }

private:
    struct Seen {
        World world{};
        float at[3]{}, speed[3]{}; ///< a second
        float step[2][3]{};        ///< its last ones, the newest first
        uint8_t steps = 0;         ///< how many of them count
        float pace = 0;            ///< a second, the fastest it lately was
        uint64_t object = 0;
        uint64_t buffers = 0; ///< of the last draw that found it at rest
        uint32_t next = 0;   ///< of the same key: index + 1
        uint32_t from = 0;   ///< its past in `previous`: index + 1
        uint32_t taker = 0;  ///< the last one in `current` whose past it is: index + 1
        uint8_t still = 0;   ///< frames without a change, up to 2
        bool stayed = false; ///< it is in `current` with the same matrix
        bool guess = false;  ///< `speed` is from a thing too far away to be sure
    };
    float Went(Seen& now, const Seen& past) const {
        float length = 0;
        const int before = now.guess ? 0 : past.steps;
        const float time = times[0] + (before > 0 ? times[1] : 0) + (before > 1 ? times[2] : 0);
        for (int k = 0; k < 3; ++k) {
            const float d = now.at[k] - past.at[k];
            now.speed[k] = (d + (before > 0 ? past.step[0][k] : 0) + (before > 1 ? past.step[1][k] : 0)) / time;
            now.step[1][k] = past.step[0][k];
            now.step[0][k] = d;
            length += d * d;
        }
        now.steps = uint8_t(std::min(before + 1, 2));
        now.pace = std::max(std::hypot(now.speed[0], now.speed[1], now.speed[2]), before ? 0.8f * past.pace : 0.0f);
        return std::sqrt(length);
    }
    static float Float(uint32_t bits) {
        float f;
        std::memcpy(&f, &bits, sizeof(f));
        return f;
    }
    struct Hash {
        size_t operator()(const Key& key) const {
            uint64_t h = 0;
            const auto mix = [&](uint64_t v) { h ^= v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2); };
            mix(key.shader); mix(key.geometry); mix(key.indices); mix(key.index_count); mix(key.instances); mix(key.first_instance);
            return size_t(h);
        }
    };
    std::vector<Seen> previous, current;
    FlatMap<Key, uint32_t, Hash> previous_first, current_first;
    uint64_t objects = 0;
    float seconds = 1.0f / 30.0f; ///< from the last frame to this one
    float times[3] = {seconds, seconds, seconds}, reach = seconds; ///< the last three, and the longest
};

} // namespace Vulkan::Motion

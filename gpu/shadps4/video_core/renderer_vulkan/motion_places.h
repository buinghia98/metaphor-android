// SPDX-License-Identifier: GPL-2.0-or-later
// PORT-PAD3: which object of the last frame a title's draw is, by where it stands (tests/test_motion_places.cpp).
//
// Equal meshes (lamp posts, flags, hedges, passers-by) are drawn with the same program and the same indices. Counted
// by their turn, one leaving the view makes every later one its neighbour: a thing at rest then seems to move and gets
// its neighbour's last vertices, a vector hundreds of pixels long. The matrix local to world tells them apart: the
// same matrix last frame, whatever its turn, is a thing at rest (the camera's vector is exact for it). Else the nearest one,
// if that is as near as something moving can have been; a thing that comes into view beside its equals has none.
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

    /// World units (centimetres) a thing may have gone in a frame when nothing is known of its speed; else its last
    /// step again, within the larger of this and twice that step.
    static constexpr float Step = 40.0f;

    struct Found {
        uint64_t object = 0; ///< the same number as long as it is followed, never 0
        bool rest = false;   ///< the matrix is last frame's
        bool known = false;  ///< it was there last frame
    };
    struct Stats {
        uint64_t draws{}, rest{}, moved{}, fresh{}, refused{}, equals{};
        float farthest = 0; ///< the longest step taken for a movement
    } stats;

    Found Find(const Key& key, const World& world) {
        ++stats.draws;
        const float at[3] = {Float(world[3]), Float(world[7]), Float(world[11])};
        const uint32_t* first = previous_first.find(key);
        const Seen* same = nullptr;
        const Seen* near = nullptr;
        float nearest = 0, best = 0;
        uint32_t others = 0;
        for (uint32_t i = first ? *first : 0; i; i = previous[i - 1].next) {
            const Seen& s = previous[i - 1];
            ++others;
            if (s.world == world) {
                same = &s;
                break;
            }
            float straight = 0, led = 0, speed = 0;
            for (int k = 0; k < 3; ++k) {
                const float d = at[k] - s.at[k];
                straight += d * d;
                led += (d - s.step[k]) * (d - s.step[k]);
                speed += s.step[k] * s.step[k];
            }
            // (from its place, for what stops or turns, or from where its last step leads)
            const float distance = std::sqrt(std::min(straight, led));
            if (near && !(distance < nearest)) continue;
            near = &s;
            nearest = distance;
            best = std::max(Step, 2.0f * std::sqrt(speed));
        }
        stats.equals += others > 1;
        Seen now{.world = world, .at = {at[0], at[1], at[2]}};
        Found found;
        if (same) {
            found = {same->object, true, true};
            ++stats.rest;
        } else if (near && nearest <= best) { // (false for what is not a number)
            found = {near->object, false, true};
            float length = 0;
            for (int k = 0; k < 3; ++k) {
                now.step[k] = at[k] - near->at[k];
                length += now.step[k] * now.step[k];
            }
            stats.farthest = std::max(stats.farthest, std::sqrt(length));
            ++stats.moved;
        } else {
            found = {++objects, false, false};
            ++(near ? stats.refused : stats.fresh);
        }
        now.object = found.object;
        uint32_t& head = current_first[key];
        now.next = head;
        current.push_back(now);
        head = uint32_t(current.size());
        return found;
    }

    void NextFrame() {
        previous.swap(current);
        previous_first.swap(current_first);
        current.clear();
        current_first.clear();
    }

private:
    struct Seen {
        World world{};
        float at[3]{}, step[3]{};
        uint64_t object = 0;
        uint32_t next = 0; ///< of the same key: index + 1
    };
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
};

} // namespace Vulkan::Motion

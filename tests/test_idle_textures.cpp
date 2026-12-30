// SPDX-License-Identifier: GPL-2.0-or-later
// video_core/texture_cache/bb_idle_textures.h: which textures go, how fast, and that a scene which needs
// more than the limit does not remove and load for ever.
#undef NDEBUG
#include <cassert>
#include <cstdio>
#include <list>
#include <vector>

#include "video_core/texture_cache/bb_idle_textures.h"

using BbIdle::Policy;
constexpr std::uint64_t MiB = Policy::MiB, S = 1'000'000'000ull;

// A cache as the collector sees it: images with their last use, the longest unused first.
struct Cache {
    struct Image {
        int id;
        std::uint64_t used_at;
    };
    Policy policy;
    std::list<Image> lru; // oldest first
    std::vector<bool> there = std::vector<bool>(4000, false);
    std::uint64_t other = 2048 * MiB, size = 4 * MiB, now = S;
    int loads = 0;

    std::uint64_t Used() const {
        return other + lru.size() * size;
    }
    void Use(int id) {
        if (there[id]) {
            for (auto it = lru.begin(); it != lru.end(); ++it) {
                if (it->id == id) {
                    it->used_at = now;
                    lru.splice(lru.end(), lru, it);
                    return;
                }
            }
        }
        there[id] = true;
        ++loads;
        policy.Made(Policy::Key(id + 1, size), now);
        lru.push_back({id, now});
    }
    void Collect() {
        auto allowed = policy.Now(Used(), now);
        const std::uint64_t idle = policy.Idle() * S;
        while (allowed.images && allowed.bytes && !lru.empty() && now - lru.front().used_at >= idle) {
            const Image image = lru.front();
            lru.pop_front();
            there[image.id] = false;
            policy.Removed(Policy::Key(image.id + 1, size), size, now);
            --allowed.images;
            allowed.bytes -= std::min(allowed.bytes, size);
        }
    }
    // One second: the frame's images used (once: they stay at the back), the collector 30 times.
    void Second(int from, int to) {
        for (int i = from; i < to; ++i) Use(i);
        for (int f = 0; f < 30; ++f) {
            now += S / 30;
            Collect();
        }
    }
};

int main() {
    // Under the limit nothing goes, however old.
    {
        Cache c;
        c.policy.limit = 3584 * MiB;
        c.Second(0, 300); // 2048 + 1200 MiB
        for (int s = 0; s < 200; ++s) c.Second(0, 1);
        assert(c.policy.removed == 0);
    }
    // Over it: the longest unused go first, a few a frame, until a little below; what is in use stays.
    {
        Cache c;
        c.policy.limit = 3584 * MiB;
        for (int s = 0; s < 500; ++s) { // 500 images, one more each second: 4048 MiB
            c.Use(s);
            c.now += S / 100;
        }
        for (int i = 0; i < 20; ++i) c.Second(400, 500);
        assert(c.policy.removed == 0); // not yet 30 s unused
        for (int i = 0; i < 11; ++i) c.Second(400, 500);
        assert(c.policy.removed > 0 && c.there[499] && c.there[400] && !c.there[0]);
        for (int i = 0; i < 30; ++i) c.Second(400, 500);
        assert(c.Used() <= c.policy.limit && c.Used() + c.size > c.policy.limit);
        for (int i = 0; i < 500; ++i) assert(c.there[i] || i < 400);
        for (int i = 1; i < 400; ++i) assert(!(c.there[i - 1] && !c.there[i])); // oldest first
    }
    // The rate: never more than 4 in a frame.
    {
        Policy p;
        p.limit = 100 * MiB;
        std::uint32_t taken = 0;
        for (int i = 0; i < 20; ++i) {
            auto a = p.Now(1000 * MiB, S + i * 100'000);
            while (a.images) p.Removed(taken++, MiB, S + i * 100'000), --a.images;
        }
        assert(taken == Policy::PerFrame);
        assert(p.Now(1000 * MiB, 2 * S).images == Policy::PerFrame);
    }
    // A frame that needs more than the limit: all of it is in use, nothing is removed, nothing loads again.
    {
        Cache c;
        c.policy.limit = 3000 * MiB;
        c.Second(0, 600); // 4448 MiB in use every frame
        const int loads = c.loads;
        for (int s = 0; s < 600; ++s) c.Second(0, 600);
        assert(c.policy.removed == 0 && c.loads == loads);
    }
    // Two places seen in turn, 45 s each, together over the limit: at 30 s the other one is removed and comes
    // back; the idle time grows until it stays, and then nothing is loaded again.
    {
        Cache c;
        c.policy.limit = 3000 * MiB;
        const auto round = [&] {
            for (int s = 0; s < 45; ++s) c.Second(0, 300);
            for (int s = 0; s < 45; ++s) c.Second(300, 600);
        };
        for (int i = 0; i < 5; ++i) round();
        assert(c.policy.returned > 0);
        assert(c.policy.Idle() >= 60);
        for (int i = 0; i < 10; ++i) round();
        int quiet = 0;
        for (int i = 0; i < 10; ++i) {
            const int before = c.loads;
            round();
            quiet += c.loads == before;
        }
        std::printf("two places: %d of 10 late rounds load nothing, %llu removed, %llu came back, idle %u s\n", quiet,
                    (unsigned long long)c.policy.removed, (unsigned long long)c.policy.returned, c.policy.Idle());
        assert(quiet >= 7); // now and then the idle time is tried lower again
    }
    // The driver goes on counting freed images (they leave room in its blocks), and images are destroyed two frames
    // after their removal. On what is really in use, the clean-up takes what is above the mark and leaves the rest.
    {
        Policy p;
        p.limit = 3584 * MiB;
        const std::uint64_t device = 3900 * MiB, blocks = 2000 * MiB, each = 4 * MiB;
        std::uint64_t allocated = 1960 * MiB, now = S;
        std::vector<std::uint64_t> waiting = {0, 0}; // removed one and two frames ago
        int idle_images = 300, frames = 0;
        for (; frames < 600; ++frames, now += S / 30) {
            allocated -= waiting[0];
            waiting = {waiting[1], 0};
            for (int call = 0; call < 8; ++call) { // the collector runs several times a frame
                auto a = p.Now(Policy::InUse(device, blocks, allocated, waiting[0] + waiting[1]), now);
                while (a.images && a.bytes && idle_images) {
                    p.Removed(std::uint64_t(idle_images--), each, now);
                    waiting[1] += each;
                    --a.images;
                    a.bytes -= std::min(a.bytes, each);
                }
            }
        }
        const std::uint64_t in_use = Policy::InUse(device, blocks, allocated, waiting[0] + waiting[1]);
        assert(in_use <= p.limit && in_use + each > p.limit); // at the mark, not below it by a whole image
        assert(idle_images == 300 - int(p.removed) && idle_images > 200);
        assert(p.removed == 69);                              // 3860 MiB in use, 276 above the mark
        assert(Policy::InUse(100, 50, 40, 200) == 0);
    }
    // Off.
    {
        Policy p;
        p.limit = 0;
        assert(p.Now(~0ull >> 1, S).images == 0);
    }
    std::puts("PASS: idle textures");
}

// c++ -std=c++20 -O2 -Igpu/shadps4 tests/test_draw_sort.cpp -o out/test_draw_sort
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <random>
#include "video_core/renderer_vulkan/vk_draw_sort.h"

using namespace BbDrawSort;

#define CHECK(x)                                                                                   \
    do {                                                                                           \
        if (!(x)) {                                                                                \
            std::printf("FAIL line %d: %s\n", __LINE__, #x);                                       \
            std::exit(1);                                                                          \
        }                                                                                          \
    } while (0)

static size_t Changes(const std::vector<Item>& items, const std::vector<uint32_t>& order) {
    size_t changes = 0;
    for (size_t i = 1; i < order.size(); ++i) {
        changes += items[order[i]].pipeline != items[order[i - 1]].pipeline;
    }
    return changes;
}

int main() {
    const auto item = [](uint64_t pipe, float x, float z, uint64_t sig = 1) {
        return Item{pipe, sig, {{x, 0, z}, {x + 1, 1, z + 0.1f}, true}};
    };
    // Apart on screen: grouped. Overlapping at one depth: kept.
    std::vector<Item> a{item(1, 0, 0), item(2, 2, 0), item(1, 4, 0), item(2, 6, 0)};
    CHECK((Order(a, true) == std::vector<uint32_t>{0, 2, 1, 3}));
    a[2].extent = a[1].extent;
    CHECK((Order(a, true) == std::vector<uint32_t>{0, 1, 3, 2}));
    // Same pixels, different depths: only with the same signature.
    a = {item(1, 0, 0), item(2, 2, 0), item(1, 2, 0.5f)};
    CHECK((Order(a, true) == std::vector<uint32_t>{0, 2, 1}));
    a[2].signature = 2;
    CHECK((Order(a, true) == std::vector<uint32_t>{0, 1, 2}));
    CHECK((Order(a, false) == std::vector<uint32_t>{0, 2, 1}));
    a[2] = item(1, 2, 0.5f);
    a[1].extent.known = false;
    CHECK((Order(a, true) == std::vector<uint32_t>{0, 1, 2}));
    a = {item(1, 0, 0), item(2, 2, 0), item(1, 4, 0)};
    a[1].view = 1; // another viewport: nothing is known
    CHECK((Order(a, true) == std::vector<uint32_t>{0, 1, 2}));

    // Projection: w = z; behind the eye: unknown.
    const std::array<std::array<float, 4>, 4> m{
        {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 0, 1}, {0, 0, 1, 0}}};
    const Extent e = Project(m, {-1, -1, 2}, {1, 1, 4}, 0, 0, 0);
    CHECK(e.known && e.low[0] == -0.5f && e.high[0] == 0.5f && e.low[2] == 0.25f);
    CHECK(!Project(m, {-1, -1, -1}, {1, 1, 4}, 0, 0, 0).known);

    // Random stretches: every pair that changed places was allowed to; time for 725 draws.
    std::mt19937 rng{7};
    std::uniform_real_distribution<float> at{-1, 1}, size{0.01f, 0.4f};
    double worst = 0;
    size_t before = 0, after = 0;
    for (int round = 0; round < 200; ++round) {
        std::vector<Item> items(725);
        for (auto& it : items) {
            it.pipeline = rng() % 57;
            it.signature = rng() % 3;
            it.extent.known = rng() % 20 != 0;
            for (int c = 0; c < 3; ++c) {
                it.extent.low[c] = at(rng);
                it.extent.high[c] = it.extent.low[c] + size(rng);
            }
        }
        const auto start = std::chrono::steady_clock::now();
        const auto order = Order(items, true);
        worst = std::max(worst, std::chrono::duration<double, std::micro>(
                                    std::chrono::steady_clock::now() - start)
                                    .count());
        std::vector<uint32_t> place(items.size(), ~0u);
        for (uint32_t i = 0; i < order.size(); ++i) place[order[i]] = i;
        for (size_t i = 0; i < items.size(); ++i) {
            CHECK(place[i] != ~0u);
            for (size_t j = i + 1; j < items.size(); ++j) {
                if (place[i] > place[j]) CHECK(CanSwap(items[i], items[j]));
            }
        }
        std::vector<uint32_t> given(items.size());
        for (uint32_t i = 0; i < given.size(); ++i) given[i] = i;
        before += Changes(items, given);
        after += Changes(items, order);
    }
    std::printf("draw sort: ok (random: changes %zu -> %zu a stretch, 725 draws in at most %.0f us)\n",
                before / 200, after / 200, worst);
}

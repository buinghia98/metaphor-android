// SPDX-License-Identifier: GPL-2.0-or-later
// What the graphics toolkit's fill shaders are taken for (video_core/renderer_vulkan/fill_shader.h) and the clear color
// that writes their words (vk_fill_color.h). No GPU; the Vulkan headers only:
//   c++ -std=c++20 -Igpu/shadps4 tests/test_fill_shader.cpp -o out/fill-shader-test && out/fill-shader-test
#undef NDEBUG
#include <cassert>
#include <cmath>
#include <cstdio>
#include <limits>
#include "video_core/renderer_vulkan/fill_shader.h"
#include "video_core/renderer_vulkan/vk_fill_color.h"

using namespace Vulkan;
using namespace Vulkan::FillShader;

static void Recognition() {
    assert(KindOf(0x025fcec3) == Kind::Direct && KindOf(0x6998fb69) == Kind::Masked);
    assert(KindOf(0x5afe0e08) == Kind::Modulo && !KindOf(0x025fcec4) && !KindOf(0));

    const std::uint32_t same[5] = {7, 7, 7, 7, 7};
    int asked = 0;
    std::uint64_t asked_words = 0;
    bool current = true;
    const auto readable = [&](std::uint64_t words) {
        ++asked;
        asked_words = words;
        return current;
    };
    const auto decide = [&](Kind kind, std::uint32_t count, std::uint32_t second, const std::uint32_t* source,
                            std::uint64_t words, std::uint32_t stride = 4, std::uint64_t target = 4096,
                            std::uint32_t groups = 16) {
        return Decide(kind, count, second, target, groups, source, words, stride, readable);
    };
    const auto one = [](const Fill& f, std::uint64_t size, std::uint32_t word) {
        return !f.reject && f.size == size && f.word_count == 1 && f.words[0] == word;
    };

    // Direct: the second constant is the value; there is no source.
    assert(one(decide(Kind::Direct, 1024, 0xdeadbeef, nullptr, 0, 0), 4096, 0xdeadbeef) && asked == 0);
    assert(one(decide(Kind::Direct, 1, 0, nullptr, 0, 0), 4, 0));

    // Masks 0, 1 and 3: one, two and four source words, all equal: one word.
    for (std::uint32_t mask : {0u, 1u, 3u}) {
        assert(one(decide(Kind::Masked, 100, mask, same, 5), 400, 7) && asked_words == mask + 1);
        assert(one(decide(Kind::Modulo, 100, mask + 1, same, 5), 400, 7) && asked_words == mask + 1);
    }
    assert(one(decide(Kind::Modulo, 100, 3, same, 3), 400, 7));

    // Unequal words: a pattern of 2 or 4, in the source's order; of 3 it is refused. Words behind it do not count.
    const std::uint32_t mixed[5] = {1, 2, 3, 4, 9};
    for (std::uint32_t length : {2u, 4u}) {
        for (Kind kind : {Kind::Masked, Kind::Modulo}) {
            const Fill f = decide(kind, 100, kind == Kind::Masked ? length - 1 : length, mixed, 5);
            assert(!f.reject && f.word_count == length);
            for (std::uint32_t i = 0; i < length; ++i) {
                assert(f.words[i] == mixed[i]);
            }
        }
    }
    const std::uint32_t late[4] = {7, 7, 7, 8};
    assert(decide(Kind::Masked, 100, 3, late, 4).word_count == 4);
    assert(decide(Kind::Modulo, 100, 3, mixed, 5).reject == 25 && decide(Kind::Masked, 100, 2, mixed, 5).reject == 25);
    const std::uint32_t tail[3] = {7, 7, 8};
    assert(one(decide(Kind::Masked, 100, 1, tail, 3), 400, 7));

    // An empty source reads as 0, and nothing of it is looked at.
    asked = 0;
    assert(one(decide(Kind::Masked, 100, 3, nullptr, 0), 400, 0));
    assert(one(decide(Kind::Modulo, 100, 0, nullptr, 0), 400, 0) && asked == 0);

    // Too long, longer than the source, no length, another stride.
    assert(decide(Kind::Masked, 100, 4, same, 5).reject == 24 && decide(Kind::Modulo, 100, 5, same, 5).reject == 24);
    assert(decide(Kind::Masked, 100, 0xffffffffu, same, 5).reject == 24);
    assert(decide(Kind::Modulo, 100, 0, same, 5).reject == 24);
    assert(decide(Kind::Masked, 100, 3, same, 3).reject == 24 && decide(Kind::Modulo, 100, 2, same, 1).reject == 24);
    assert(decide(Kind::Masked, 100, 0, same, 5, 16).reject == 24 && asked == 0);
    // Source words that the GPU changed are not read.
    current = false;
    assert(decide(Kind::Masked, 100, 0, nullptr, 5).reject == 24 && asked == 1);
    current = true;

    // The count against the target and the dispatch.
    for (Kind kind : {Kind::Direct, Kind::Masked, Kind::Modulo}) {
        assert(decide(kind, 0, 1, same, 5).reject == 23);
        assert(!decide(kind, 1024, 1, same, 5).reject);
        assert(decide(kind, 1025, 1, same, 5, 4, 4096, 17).reject == 23); // larger than the target
        assert(!decide(kind, 129, 1, same, 5, 4, 4096, 3).reject);
        assert(decide(kind, 129, 1, same, 5, 4, 4096, 2).reject == 23); // too few groups
        assert(!decide(kind, 128, 1, same, 5, 4, 4096, 2).reject);
        assert(decide(kind, 1, 1, same, 5, 4, 4096, 0).reject == 23);
    }
    assert(decide(Kind::Direct, 0x40000000u, 1, nullptr, 0, 0).reject == 23); // 4 GiB: no 32-bit wrap to 0
}

static void Halves() {
    for (std::uint32_t bits = 0; bits < 65536; ++bits) {
        const float got = HalfToFloat(std::uint16_t(bits));
        const int exponent = bits >> 10 & 31, mantissa = bits & 1023;
        const bool negative = bits & 0x8000;
        assert(std::signbit(got) == negative);
        if (exponent == 31) {
            if (mantissa) {
                assert(std::isnan(got) && (std::bit_cast<std::uint32_t>(got) & 0x7fffff) == std::uint32_t(mantissa) << 13);
            } else {
                assert(std::isinf(got));
            }
            continue;
        }
        const float magnitude = exponent ? std::ldexp(float(1024 + mantissa), exponent - 25) : std::ldexp(float(mantissa), -24);
        assert(got == (negative ? -magnitude : magnitude));
    }
}

static void Colors() {
    const auto color = [](vk::Format format, std::initializer_list<std::uint32_t> words) {
        return FillColor(format, std::span<const std::uint32_t>{words.begin(), words.size()});
    };
    const auto is = [](const std::optional<vk::ClearColorValue>& c, float r, float g, float b, float a) {
        return c && c->float32[0] == r && c->float32[1] == g && c->float32[2] == b && c->float32[3] == a;
    };
    const auto half = vk::Format::eR16G16B16A16Sfloat;
    assert(is(color(half, {0, 0x3c000000}), 0, 0, 0, 1));
    assert(is(color(half, {0x3c003c00}), 1, 1, 1, 1));
    // Negative halves (-1, -2) and denormals (the smallest, the largest, negative).
    assert(is(color(half, {0xc000bc00, 0x80010001}), -1, -2, std::ldexp(1.0f, -24), -std::ldexp(1.0f, -24)));
    assert(is(color(half, {0x83ff03ff}), std::ldexp(1023.0f, -24), -std::ldexp(1023.0f, -24), std::ldexp(1023.0f, -24),
              -std::ldexp(1023.0f, -24)));
    // Infinities and NaNs in any channel; a pattern of four words is longer than a pixel.
    for (std::uint32_t bad : {0x7c00u, 0xfc00u, 0x7e00u}) {
        assert(!color(half, {bad}) && !color(half, {bad << 16}));
        assert(!color(half, {0, bad}) && !color(half, {0, bad << 16}));
    }
    assert(!color(half, {0, 1, 0, 1}));

    const auto rgba8 = vk::Format::eR8G8B8A8Unorm;
    assert(is(color(rgba8, {0xff804000}), 0.0f, 64.0f / 255.0f, 128.0f / 255.0f, 1.0f));
    assert(is(color(rgba8, {0x000000ff}), 1.0f, 0.0f, 0.0f, 0.0f));
    assert(!color(rgba8, {1, 2}));

    const auto r32 = vk::Format::eR32Sfloat;
    assert(is(color(r32, {std::bit_cast<std::uint32_t>(0.5f)}), 0.5f, 0, 0, 1));
    assert(is(color(r32, {std::bit_cast<std::uint32_t>(-3.25f)}), -3.25f, 0, 0, 1));
    assert(!color(r32, {0x7f800000}) && !color(r32, {0xff800000}) && !color(r32, {0x7fc00000}));
    assert(!color(r32, {0x3f800000, 0x40000000}));

    // Zero is zero in any format; anything else in a format not listed is not guessed.
    for (vk::Format other : {vk::Format::eB8G8R8A8Unorm, vk::Format::eR32Uint, vk::Format::eUndefined}) {
        assert(is(color(other, {0}), 0, 0, 0, 0) && is(color(other, {0, 0, 0, 0}), 0, 0, 0, 0));
        assert(!color(other, {1}) && !color(other, {0, 1}) && !color(other, {0, 0, 0, 1}));
    }
}

int main() {
    Recognition();
    Halves();
    Colors();
    std::puts("PASS: fill shader recognition, half floats, clear colors");
}

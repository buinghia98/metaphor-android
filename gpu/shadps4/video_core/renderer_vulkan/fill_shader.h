// SPDX-FileCopyrightText: Copyright 2026 bbport contributors
// SPDX-License-Identifier: GPL-2.0-or-later
// What the fill shaders of Rasterizer::IsComputeFill (vk_rasterizer.cpp) write: the part of the recognition that needs no
// GPU, so that tests/test_fill_shader.cpp can check it.
#pragma once

#include <array>
#include <cstdint>
#include <optional>

namespace Vulkan::FillShader {

enum class Kind {
    Direct, ///< target[i] = value; constants: count, value
    Masked, ///< target[i] = source[i & mask]; constants: count, mask
    Modulo, ///< target[i] = source[i % length]; constants: count, length
};

inline std::optional<Kind> KindOf(std::uint64_t pgm_hash) {
    switch (pgm_hash) {
    case 0x025fcec3:
        return Kind::Direct;
    case 0x6998fb69:
        return Kind::Masked;
    case 0x5afe0e08:
        return Kind::Modulo;
    default:
        return std::nullopt;
    }
}

struct Fill {
    int reject;                         ///< 0, or why it is not a fill (the numbers of RejectClear)
    std::uint64_t size;                 ///< bytes written from the start of the target
    std::array<std::uint32_t, 4> words; ///< repeated over them
    std::uint32_t word_count;           ///< 1, 2 or 4 of words
};

/// The dispatch as a fill of a repeated pattern. count and second are the two constants, groups is the dispatch's width in
/// groups of 64 threads. source, source_words and source_stride describe the source buffer of the kinds that have one;
/// readable(words) says whether the processor's copy of its first words is current, and is asked before any of them is read.
template <typename Readable>
Fill Decide(Kind kind, std::uint32_t count, std::uint32_t second, std::uint64_t target_bytes, std::uint32_t groups,
            const std::uint32_t* source, std::uint64_t source_words, std::uint32_t source_stride, Readable&& readable) {
    Fill fill{0, std::uint64_t(count) * 4, {second}, 1};
    if (fill.size == 0 || fill.size > target_bytes || std::uint64_t(groups) * 64 < count) {
        fill.reject = 23;
        return fill;
    }
    if (kind == Kind::Direct) {
        return fill;
    }
    if (source_words == 0) {
        fill.words[0] = 0; // reads outside a buffer give 0
        return fill;
    }
    const std::uint64_t length = kind == Kind::Masked ? std::uint64_t(second) + 1 : second;
    if (length == 0 || length > 4 || length > source_words || source_stride != 4 || !readable(length)) {
        fill.reject = 24;
        return fill;
    }
    for (std::uint64_t i = 0; i < length; ++i) {
        fill.words[i] = source[i];
        if (fill.words[i] != fill.words[0]) {
            fill.word_count = std::uint32_t(length);
        }
    }
    if (fill.word_count == 3) {
        fill.reject = 25;
    }
    return fill;
}

} // namespace Vulkan::FillShader

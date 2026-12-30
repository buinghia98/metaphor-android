// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <array>
#include <bit>
#include <cstdint>
#include <optional>
#include <span>
#include <vulkan/vulkan.hpp>

namespace Vulkan {

/// An IEEE half as a float, exact (infinities and NaNs too: they are not used as clear colors, see below).
inline float HalfToFloat(std::uint16_t half) {
    const std::uint32_t sign = std::uint32_t(half & 0x8000) << 16;
    const std::uint32_t exponent = half >> 10 & 31, mantissa = half & 1023;
    if (exponent == 0) {
        const float value = float(mantissa) / 16777216.0f; // 2^-24
        return sign ? -value : value;
    }
    return std::bit_cast<float>(sign | (exponent == 31 ? 0x7f800000u : (exponent + 112) << 23) | mantissa << 13);
}

/// The clear color that writes the repeated 32-bit words `words` (1, 2 or 4) into an image of `format`; nothing
/// when that is not certain to give the same bits.
inline std::optional<vk::ClearColorValue> FillColor(vk::Format format, std::span<const std::uint32_t> words) {
    bool zero = true;
    for (const std::uint32_t word : words) {
        zero &= word == 0;
    }
    if (zero) {
        return vk::ClearColorValue{std::array<float, 4>{}};
    }
    const auto word = [&](std::uint32_t i) { return words[i % words.size()]; };
    switch (format) {
    case vk::Format::eR16G16B16A16Sfloat: {
        if (words.size() > 2) {
            return {};
        }
        std::array<float, 4> color{};
        for (std::uint32_t i = 0; i < 4; ++i) {
            const auto half = std::uint16_t(word(i / 2) >> (i % 2 * 16));
            if ((half >> 10 & 31) == 31) {
                return {};
            }
            color[i] = HalfToFloat(half);
        }
        return vk::ClearColorValue{color};
    }
    case vk::Format::eR8G8B8A8Unorm: {
        if (words.size() != 1) {
            return {};
        }
        std::array<float, 4> color{};
        for (std::uint32_t i = 0; i < 4; ++i) {
            color[i] = float(words[0] >> (i * 8) & 255) / 255.0f;
        }
        return vk::ClearColorValue{color};
    }
    case vk::Format::eR32Sfloat: {
        const float value = std::bit_cast<float>(words[0]);
        if (words.size() != 1 || (words[0] >> 23 & 255) == 255) {
            return {};
        }
        return vk::ClearColorValue{std::array<float, 4>{value, 0.0f, 0.0f, 1.0f}};
    }
    default:
        return {};
    }
}

} // namespace Vulkan

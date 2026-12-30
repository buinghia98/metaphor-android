// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <optional>
#include <unordered_map>

/// bbport: notices when a mesh that has been drawn for a while suddenly gets a transform many times
/// longer along an axis than any before (docs/mt/stretched.md). One look-up for each G-buffer draw.
namespace BbAxisWatch {

using Matrix = std::array<std::uint32_t, 16>; ///< local to world, rows times a column vector

/// The length of each local axis in the world: the columns of the 3x3 part.
inline std::array<float, 3> Axes(const Matrix& world) {
    std::array<float, 3> axes{};
    for (int axis = 0; axis < 3; ++axis) {
        float sum = 0;
        for (int row = 0; row < 3; ++row) {
            const float v = std::bit_cast<float>(world[row * 4 + axis]);
            sum += v * v;
        }
        axes[axis] = std::sqrt(sum);
    }
    return axes;
}

struct Change {
    int axis;
    float before, now;
    std::uint32_t largest; ///< the bits of the axis' largest number: what to look for in memory
};

class Watch {
public:
    static constexpr std::uint32_t Settled = 60; ///< frames a mesh is seen before it is judged
    static constexpr float Times = 8.0f;
    static constexpr std::size_t Most = 8192;

    /// The mesh's transform in this frame; a value when it is out of all proportion to the past. The mesh
    /// is then known by its new size: one report for one change.
    std::optional<Change> See(std::uint64_t mesh, std::uint32_t frame, const Matrix& world) {
        if (meshes.size() >= Most && !meshes.contains(mesh)) {
            meshes.clear(); // another area long since
        }
        Known& known = meshes[mesh];
        const auto axes = Axes(world);
        std::optional<Change> change;
        for (int axis = 0; axis < 3; ++axis) {
            const float before = known.longest[axis], now = axes[axis];
            if (known.frames >= Settled && before > 1e-6f && !(now <= before * Times) && !change) {
                std::uint32_t largest = 0;
                for (int row = 0; row < 3; ++row) {
                    const std::uint32_t bits = world[row * 4 + axis];
                    if ((bits & 0x7FFFFFFF) > (largest & 0x7FFFFFFF)) largest = bits;
                }
                change = Change{axis, before, now, largest};
            }
            if (!(now <= before)) known.longest[axis] = now;
        }
        if (known.last != frame) {
            known.last = frame;
            ++known.frames;
        }
        return change;
    }

private:
    struct Known {
        std::array<float, 3> longest{};
        std::uint32_t frames = 0, last = ~0u;
    };
    std::unordered_map<std::uint64_t, Known> meshes;
};

} // namespace BbAxisWatch

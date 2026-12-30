// SPDX-License-Identifier: GPL-2.0-or-later
// bbport: simpler index lists for a mesh, with its own points. A C++ port of the edge pulling of
// the owner's mt-engine (crates/mt-data/src/simplify.rs, quadric error), without the thinning of
// small pieces, which needs new points. Pure (tests/test_mesh_lod.cpp).
#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace BbMeshLod {

using Position = std::array<float, 3>;

struct Level {
    float error = 0.0f; ///< measured: how far the mesh's own points are from this surface
    float limit = 0.0f; ///< nominal: what it was pulled with (a mean distance, mt-engine's)
    std::vector<uint16_t> indices; ///< of the same vertices, with the mesh's winding
};

/// `indices` (a triangle list) pulled together while the surface stays within `limit` (mesh
/// units). Borders weigh more and only go along themselves, no triangle folds over, and every
/// piece keeps some triangles. Points at the same place with the same `look` (a number for their
/// texture position, normal, colour...; empty: all alike) are one; where a place has two looks
/// (a seam), each side only goes to its own.
Level Simplify(std::span<const Position> points, std::span<const uint16_t> indices, float limit,
               std::span<const uint64_t> look = {});

/// Levels for growing limits, each at most 17/20 of the one before it, in order of size; empty
/// when nothing is won.
std::vector<Level> Levels(std::span<const Position> points, std::span<const uint16_t> indices,
                          std::span<const float> limits, std::span<const uint64_t> look = {});

/// Levels for a mesh that may be off by `allowed` units where it is drawn: limits of a quarter,
/// half, one and two times that, since the measured error comes out above the limit on curves.
std::vector<Level> Levels(std::span<const Position> points, std::span<const uint16_t> indices,
                          float allowed);

/// The share of triangles with two corners at one place.
float Degenerate(std::span<const Position> points, std::span<const uint16_t> indices);

/// A mesh is the part of its vertex buffer its indices name: often a small part of a large pool.
struct Compact {
    std::vector<uint16_t> original; ///< the buffer's index of each of the mesh's points
    std::vector<uint16_t> indices;  ///< the triangles by the mesh's points
};
Compact CompactIndices(std::span<const uint16_t> indices);

} // namespace BbMeshLod

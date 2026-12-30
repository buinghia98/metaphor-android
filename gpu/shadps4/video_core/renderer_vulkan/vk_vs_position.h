// SPDX-License-Identifier: GPL-2.0-or-later
// bbport: the matrix a vertex program applies to its position, proven from the program's own code.
// The GCN words are followed up to the position export with every vector register held as an
// affine function of one fetched attribute (its coefficients worked out from the constants of
// this draw). If all four outputs of the export are such functions of the same attribute,
// clip = M * (p, 1). Anything not understood makes the registers it writes unknown; a branch, a
// change of the execution mask, a vector memory access or an indirect move ends the attempt.
//
// The toolkit's two inverted-hull outline programs change the execution mask: they are proven by
// hand, for exactly their instructions (Signature). A vertex goes either to
// LocalToWorldViewProj * p, or to ViewProj * (World * p + n * d) with n of length one and
//   d = width * x * (1 - smoothstep(clamp((x - start) / 300))) [* a per-vertex factor in 0..1],
// x the distance to the eye times the field of view factor. d is never more than the largest
// x * (1 - S) there is, so the position is LocalToWorldViewProj * (p + q) with |q| bounded:
// the box grows by `grow`.
#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <vector>

#include "shader_recompiler/frontend/instruction.h"

namespace BbVsPosition {

using Matrix = std::array<std::array<float, 4>, 4>; ///< clip row c = M[c] . (x, y, z, 1)

/// An attribute the fetch shader loads: `count` components from vector register `vgpr` on.
struct Attribute {
    unsigned vgpr, count;
    bool unit = false; ///< every component is in -1..1 (a normalized format)
};

/// Reads `count` dwords of guest memory; false where they are not safe to read.
using Read = bool (*)(void* context, uint64_t address, uint32_t* out, unsigned count);

struct Result {
    Matrix matrix{};
    unsigned attribute = 0; ///< index of the attribute the position is made of
    /// What the position may be off `matrix * p` by, in the attribute's own units, along its
    /// axes: an object-space box grows by this on both sides (zero but for the outline hulls).
    std::array<float, 3> grow{};
};

/// The program's instructions up to its position export (decoded once for each program).
/// Empty when the words do not decode or there is no export.
std::vector<Shader::Gcn::GcnInst> Decode(const uint32_t* code);

/// Why not, for the counters (a literal); null when proven. `program` is Decode()'s, `user` the
/// draw's user data registers.
/// What a program's instructions up to its export are, as one number (the hand proofs' key).
uint64_t Signature(std::span<const Shader::Gcn::GcnInst> program);

const char* PositionMatrix(std::span<const Shader::Gcn::GcnInst> program,
                           std::span<const uint32_t> user, std::span<const Attribute> attributes,
                           Read read, void* context, Result& out);

} // namespace BbVsPosition

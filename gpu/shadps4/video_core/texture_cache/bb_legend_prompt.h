// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

/// bbport BB_BUTTON_LEGEND: the button at the speech bubble over a character's head in the field
/// (Metaphor, docs/mt/legend.md). It is no picture but two small meshes of one colour each in an
/// effect file: the sign and the dark disk around it, which has a hole of the sign's outline. They
/// are known by their index count, then by fingerprints of indices and corners, and drawn from
/// other corners, indices and another colour. The game's memory is never written.
namespace BbLegend {

enum class Style;
struct GameSet;

struct PromptMesh {
    std::vector<float> points;     ///< x, y, z each, in the space of the game's mesh
    std::vector<uint16_t> indices; ///< triangles
    std::array<float, 3> colour{}; ///< as the material holds it (the program sends its power 2.2)
};
struct PromptSet {
    std::array<PromptMesh, 2> parts; ///< sign, disk; no corners: there is none
};

/// The game's own (PlayStation) part: what a replacement has to fit in.
struct PromptKind {
    uint32_t indices, vertices;
    uint64_t index_print, point_print;
};
inline constexpr std::array<PromptKind, 2> PromptKinds{{
    {1050, 346, 0x3DE449C1CFEE6C4F, 0xAF2D4E7D172CF739},
    {2103, 634, 0xA58E8B3D5683954E, 0x0C27DF5873AD6951},
}};
/// The colour of the game's sign; the disk's is the same in every set.
inline constexpr std::array<float, 3> PromptSignColour{0.4509f, 0.7411f, 0.5098f};

/// All a draw of another mesh is asked.
constexpr bool MaybePrompt(uint32_t indices) {
    return indices == PromptKinds[0].indices || indices == PromptKinds[1].indices;
}
/// FNV-1a over the values of the indices (an odd last one left out), whatever their size.
uint64_t PromptIndexPrint(const void* indices, uint32_t count, bool wide);
/// The same over the first 12 bytes of each vertex.
uint64_t PromptPointPrint(const uint8_t* vertices, uint32_t count, uint32_t stride);
/// 0 the sign, 1 the disk, -1 another mesh.
int FindPrompt(const void* indices, uint32_t count, bool wide,
               std::span<const PromptKind, 2> kinds = PromptKinds);

/// Fits: counts within the game's part, whole triangles, corners that are there.
bool FitsPrompt(const PromptMesh& mesh, const PromptKind& kind);
/// Our own drawing: 'X' or 'Y' and the disk around it.
PromptSet DrawPrompt(char letter);
/// What this style shows: Xbox the game's own set if it was read, else our Y; Nintendo our X.
PromptSet MakePrompt(Style style, const GameSet* game);
/// The same for the set in force, made once; null for PlayStation.
const PromptSet* CurrentPrompt(Style style);

/// The replacement's index list at the length of the game's: triangles without area fill it up.
void WritePromptIndices(const PromptMesh& mesh, uint32_t count, uint16_t* out);
/// `kind.vertices` vertices of `stride` bytes: copies of the game's with the new positions at `at`.
void WritePromptVertices(const PromptMesh& mesh, const PromptKind& kind, const uint8_t* original,
                         uint32_t stride, uint32_t at, uint8_t* out);
/// Where `rgb` is the game's sign colour, as stored or to the power 2.2: the same of `to`.
bool ChangePromptColour(const std::array<float, 3>& to, float* rgb);

/// What became of the draws of the button since the last report, for each part: a part left as the
/// game's shows its triangle, and with the other part replaced both signs at once.
struct PromptTally {
    enum What : uint32_t {
        Replaced,
        Page,    ///< of these: marked as written by the GPU, a page of the mesh only
        Near,    ///< of these: bytes less than 256 beside it
        Over,    ///< of these: its own bytes (not seen; the prints would have to be right all the same)
        Unread,  ///< left: the memory is not mapped, or refused by the rule compared with
        Other,   ///< left: other corners than the file's (or no stream with them)
        Colour,  ///< replaced, its colour not found
        Count
    };
    std::array<std::array<uint32_t, Count>, 2> parts{};
    static constexpr What Worse(What a, What b) {
        return a > b ? a : b;
    }
    void Note(int part, What what) {
        ++parts[part][what];
    }
    /// The part of a draw whose indices could not be read: by its count alone.
    static constexpr int PartOf(uint32_t indices) {
        return indices == PromptKinds[0].indices ? 0 : 1;
    }
    bool Left() const {
        return parts[0][Unread] || parts[0][Other] || parts[1][Unread] || parts[1][Other];
    }
};

/// The meshes behind the sheet in bb-guide's file: "BBPRM1\0\0", then for sign and disk u32
/// corners, u32 indices, 3 floats of colour, the corners (3 floats each), the indices (u16).
/// False: not that, or it does not fit.
bool ReadPrompt(std::span<const uint8_t> data, PromptSet& set);

} // namespace BbLegend

// SPDX-License-Identifier: GPL-2.0-or-later
// bbport: a mark of the game's bytes a texture was uploaded from, kept with the image and compared now and then
// (TextureCache::CheckPictures, docs/mt/stale-textures.md): 64 pieces of 64 bytes spread over the whole texture, so
// that it costs the same for 16 KiB and for 16 MiB. It tells another texture from this one; a change of a few
// bytes between two pieces it does not see.
#pragma once

#include <cstdint>
#include <xxhash.h>

namespace BbPictureSource {

constexpr std::uint64_t Pieces = 64, Piece = 64;

/// The offset of piece `i`; the first is at the start, the last at the end. Only for size > Pieces * Piece.
constexpr std::uint64_t Offset(std::uint64_t size, std::uint64_t i) {
    return ((size - Piece) * i / (Pieces - 1)) & ~std::uint64_t{7};
}

/// Never 0 (0: no mark).
inline std::uint64_t Mark(const void* bytes, std::uint64_t size) {
    if (size <= Pieces * Piece) {
        return XXH3_64bits(bytes, size) | 1;
    }
    std::uint64_t mark = size;
    for (std::uint64_t i = 0; i < Pieces; ++i) {
        mark = XXH3_64bits_withSeed(static_cast<const char*>(bytes) + Offset(size, i), Piece, mark);
    }
    return mark | 1;
}

} // namespace BbPictureSource

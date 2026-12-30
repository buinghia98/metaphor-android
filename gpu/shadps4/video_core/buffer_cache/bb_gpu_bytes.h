// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "common/types.h"

/// bbport: whether the GPU wrote bytes of [address, address + size), for what reads the game's memory in place of the
/// GPU's copy (the mesh lists). The page tracker marks whole 4 KiB pages, so a static mesh beside a buffer the GPU
/// writes counted as written and got no simpler list; the buffer cache also keeps the exact ranges of its write
/// bindings (the only place pages are marked without guest memory in place). `page_marked`: the tracker says so;
/// `exact_known`: those ranges are all the GPU writes there are (copy mode).
namespace BbGpuBytes {

/// Around the bytes asked about: a shader writing a little past what it bound is still counted.
constexpr u64 Margin = 256;

template <typename Ranges>
bool Written(bool page_marked, bool exact_known, const Ranges& written, u64 address, u64 size) {
    if (!page_marked || !exact_known) return page_marked;
    const u64 from = address > Margin ? address - Margin : 0;
    return written.Intersects(from, address + size + Margin - from);
}

} // namespace BbGpuBytes

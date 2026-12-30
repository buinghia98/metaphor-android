// SPDX-License-Identifier: GPL-2.0-or-later
// buffer_cache/bb_gpu_bytes.h: a mesh that only shares a page with what the GPU writes is not "written"; one the GPU
// wrote any byte of (or just beside) is.
#undef NDEBUG
#include <cassert>
#include <cstdio>

#include "video_core/buffer_cache/bb_gpu_bytes.h"
#include "video_core/buffer_cache/range_set.h"

int main() {
    VideoCore::LockedRangeSet written;
    written.Add(0x10000, 0x800); // the first half of a page
    const auto asked = [&](u64 at, u64 size) { return BbGpuBytes::Written(true, true, written, at, size); };
    assert(asked(0x10000, 4) && asked(0x107ff, 1) && asked(0xf000, 0x2000) && asked(0xff00, 0x200));
    assert(asked(0x10800, 16) && asked(0x108ff, 1)); // within the margin
    assert(!asked(0x10900, 0x700) && !asked(0x10c00, 64) && !asked(0xf000, 0x800));
    // Not marked: not written. Where the exact ranges are not all there is, the page decides.
    assert(!BbGpuBytes::Written(false, true, written, 0x10000, 4));
    assert(BbGpuBytes::Written(true, false, written, 0x10c00, 64));
    // A later write over the mesh counts at once.
    written.Add(0x10c10, 4);
    assert(asked(0x10c00, 64));
    std::puts("gpu bytes: ok");
}

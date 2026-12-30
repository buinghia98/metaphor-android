// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>

namespace VideoCore {

/// Which bytes of a page the guest wrote since its "twin" (a copy of them) was made
/// (BB_GPU_WRITE_TWINS, buffer_cache.cpp). A byte that equals its twin counts as not written.
/// THAT IS A GUESS: a byte written again with the value it had looks the same. A download then puts
/// the GPU's byte over the guest's (docs/mt/heap.md: the zero top bytes of a pointer in a free
/// block became the top bytes of a float). Right only where the guest never stores a value that was
/// there before; so off for Metaphor.
enum class TwinRun { None, Unchanged, Changed };

/// func(begin, end, TwinRun) for the runs of [0, size), size > 0.
template <typename Func>
void ForEachRunAgainstTwin(const std::uint8_t* guest, const std::uint8_t* twin, std::size_t size,
                           Func&& func) {
    std::size_t run = 0;
    bool same = guest[0] == twin[0];
    for (std::size_t at = 1; at <= size; ++at) {
        const bool now_same = at < size && guest[at] == twin[at];
        if (at == size || now_same != same) {
            func(run, at, same ? TwinRun::Unchanged : TwinRun::Changed);
            run = at;
            same = now_same;
        }
    }
}

} // namespace VideoCore

// SPDX-License-Identifier: GPL-2.0-or-later
// PORT-PAD3: gpu/shim/bbport_arena_read.h: the tick a readback waits for, and which submissions make their writes visible
// to the processor. A model of the scheduler: a write is bound, any number of submissions go out before its command is
// recorded, readbacks come in the middle and at any time after.
#undef NDEBUG
#include <cassert>
#include <cstdio>
#include <set>

#include "bbport_arena_read.h"

int main() {
    using namespace BbArenaRead;
    int arenas = 0, presenter = 0;
    arena_scheduler = &arenas;
    for (const int start : {0, 1, 2}) {
        for (int between = 0; between < 6; ++between) {
            for (int later = 0; later < 4; ++later) {
                for (const bool readback_inside : {false, true}) {
                    mode = 0;
                    assert(!NoteGpuWrite(4) && !Covered(4));
                    written = false;
                    mode = start;
                    std::uint64_t current = 5, noted = 0;
                    std::set<std::uint64_t> visible;
                    const auto submit = [&] {
                        assert(!TakeHostBarrier(&presenter)); // another scheduler's submission takes none
                        if (TakeHostBarrier(&arenas)) visible.insert(current);
                        ++current;
                    };
                    const auto note = [&](std::uint64_t address, std::uint64_t size, std::uint64_t tick) {
                        assert(address == 0x1000 && size == 64 && tick >= noted);
                        assert(NoteGpuWrite(tick));
                        noted = tick;
                    };
                    assert(NoteGpuWrite(current) == (start != 0)); // the submission during which the mode changed
                    submit();
                    NoteGpuWrite(noted = current);
                    if (On()) open.Add(0x1000, 64, current);
                    for (int i = 0; i < between; ++i) {
                        submit();
                        if (readback_inside) open.Settle(current, false, note);
                    }
                    const std::uint64_t at = current; // here the command is recorded
                    assert(open.Any() == On());
                    // A readback before the packet ends (or on another way than its end) finds the write too.
                    if (readback_inside) {
                        open.Settle(current, false, note);
                        assert(!On() || (noted == at && open.Any()));
                    }
                    open.Settle(current, true, note);
                    assert(!open.Any());
                    for (int i = 0; i < later; ++i) submit();
                    assert(!Covered(4) && !Covered(5) && !Covered(0));
                    if (start == 0) {
                        assert(visible.empty() && !Covered(noted));
                        continue;
                    }
                    assert(noted == at && Covered(noted)); // the very submission, never one that nobody would send
                    while (current <= noted) submit();
                    assert(visible.contains(at));
                    const auto seen = visible.size();
                    submit(); // whatever was wanted is taken: no barrier without a write
                    submit();
                    assert(visible.size() <= seen + 1);
                    const auto after = visible.size();
                    submit();
                    assert(visible.size() == after);
                }
            }
        }
    }
    mode = 1;
    assert(!WriterWaits());
    mode = 2;
    assert(WriterWaits());
    mode = 0;
    assert(WriterWaits() && !On());
    direct.Note(4096, 12'000'000);
    direct.Note(4096, 2'000'000);
    assert(direct.count == 2 && direct.longest == 12'000'000 && direct.over10 == 1 && direct.bytes == 8192);
    std::printf("PASS\n");
}

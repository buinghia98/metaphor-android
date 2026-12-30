// SPDX-License-Identifier: GPL-2.0-or-later
// PORT-PAD3: gpu/shim/bbport_arena_read.h: which submission a readback waits for, and which submissions make their writes
// visible to the processor. A model of the scheduler: a write is bound, perhaps the submission goes out before its command
// is recorded, and the readback comes at any time after.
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
        for (int between = 0; between < 2; ++between) {
            for (int later = 0; later < 4; ++later) {
                mode = 0;
                NoteGpuWrite(4);
                assert(!Covered(4));
                host_barriers = 0;
                mode = start;
                std::uint64_t current = 5;
                std::set<std::uint64_t> visible;
                const auto submit = [&] {
                    assert(!TakeHostBarrier(&presenter)); // another scheduler's submission takes none
                    if (TakeHostBarrier(&arenas)) visible.insert(current);
                    ++current;
                };
                NoteGpuWrite(current); // the submission during which the mode changed
                submit();
                const std::uint64_t noted = current;
                NoteGpuWrite(noted);
                if (between) submit();
                const std::uint64_t written = current; // here the command is recorded
                for (int i = 0; i < later; ++i) submit();
                assert(!Covered(4) && !Covered(5) && Covered(noted) == (start != 0));
                if (start == 0) {
                    assert(visible.empty());
                    continue;
                }
                const auto wait = TickToWait(noted, current);
                assert(wait <= current && wait >= written); // can be reached; the write is done by then
                while (current <= wait) submit();
                assert(visible.contains(written));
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

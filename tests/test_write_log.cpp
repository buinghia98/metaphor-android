// c++ -std=c++20 -Igpu/shadps4 -Igpu/shim tests/test_write_log.cpp -o out/test_write_log
#include <cstdio>
#include "video_core/buffer_cache/bb_write_log.h"

int main() {
    auto& log = BbWriteLog::Get();
    {
        const BbWriteLog::Scope scope{"shader", 7};
        for (u32 frame = 10; frame < 20; ++frame) log.Note(0x1000, 0x100, frame);
    }
    log.Note(0x2000, 0x40, 5);
    log.Note(0x2000, 0x40, 5);
    const auto a = log.Over(0x1080, 4), b = log.Over(0x1100, 0x100), c = log.Over(0x1fff, 0x100);
    const bool ok = a.writes == 10 && a.frames == 10 && a.first == 10 && a.last == 19 &&
                    a.writer.program == 7 && b.writes == 0 && c.writes == 2 && c.frames == 1 &&
                    BbWriteLog::current.program == 0;
    std::printf("write log: %s\n", ok ? "ok" : "FAILED");
    return !ok;
}

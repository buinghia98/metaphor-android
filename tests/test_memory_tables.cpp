// SPDX-License-Identifier: GPL-3.0-or-later
// gpu/shim/bbport_memory_tables.h: a lazy table costs only what is written; memory goes back in tick order and never early;
// the address table grows by doubling up to the full size.
#include "bbport_memory_tables.h"
#include <cassert>
#include <sys/resource.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach/mach.h>
#endif

static std::size_t resident() {
#ifdef __APPLE__
    mach_task_basic_info info{};
    mach_msg_type_number_t n = MACH_TASK_BASIC_INFO_COUNT;
    task_info(mach_task_self(), MACH_TASK_BASIC_INFO, reinterpret_cast<task_info_t>(&info), &n);
    return info.resident_size;
#else
    long size = 0, rss = 0;
    std::FILE* f = std::fopen("/proc/self/statm", "r");
    assert(f && std::fscanf(f, "%ld %ld", &size, &rss) == 2);
    std::fclose(f);
    return std::size_t(rss) * std::size_t(sysconf(_SC_PAGESIZE));
#endif
}

struct Page {
    std::uint8_t write : 7, read : 1;
};

int main() {
    const std::size_t before = resident();
    BbMemory::LazyTable<Page> table{std::size_t{1} << 28}; // the page manager's: 256 MiB
    assert(table.size() == std::size_t{1} << 28);
    for (std::size_t i = 0; i < table.size(); i += 1 << 20) assert(table[i].write == 0 && table[i].read == 0);
    for (std::size_t i = 0; i < 2'000'000; ++i) table[0x1000000 + i].write = 3; // 8 GiB of guest pages
    assert(table[0x1000000].write == 3 && table[0x1000000 - 1].write == 0);
    const std::size_t grown = resident() - before;
    std::printf("256 MiB table, 2 million entries written: %zu KiB resident\n", grown >> 10);
    assert(grown < (std::size_t{16} << 20));

    BbMemory::RetireList<int> list;
    std::uint64_t done = 0;
    int given = 0;
    const auto take = [&] {
        list.Take([&](std::uint64_t tick) { return tick <= done; }, [&](int& item, std::uint64_t) {
            assert(item == given);
            ++given;
        });
    };
    list.Add(0, 10, 128);
    list.Add(1, 10, 256);
    list.Add(2, 11, 64);
    assert(list.WaitingBytes() == 448);
    for (done = 0; done < 12; ++done) { // the tick that retired it, and the next one, are not enough
        take();
        assert(given == 0);
    }
    done = 12;
    take();
    assert(given == 2 && list.WaitingBytes() == 64 && list.FreedBytes() == 384 && !list.Empty());
    done = 13;
    take();
    assert(given == 3 && list.Empty() && list.WaitingBytes() == 0 && list.FreedBytes() == 448);

    constexpr std::uint64_t MiB = 1 << 20;
    static_assert(BbMemory::GrownTable(64 * MiB, 1, 512 * MiB) == 64 * MiB);
    static_assert(BbMemory::GrownTable(64 * MiB, 64 * MiB, 512 * MiB) == 64 * MiB);
    static_assert(BbMemory::GrownTable(64 * MiB, 64 * MiB + 8, 512 * MiB) == 128 * MiB);
    static_assert(BbMemory::GrownTable(64 * MiB, 500 * MiB, 512 * MiB) == 512 * MiB);
    static_assert(BbMemory::GrownTable(512 * MiB, 600 * MiB, 512 * MiB) == 512 * MiB);
    std::puts("memory tables: ok");
}

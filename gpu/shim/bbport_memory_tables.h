// SPDX-License-Identifier: GPL-3.0-or-later
// Tables over the whole 40-bit guest address space that cost only what is used of them, and the list of
// GPU memory that goes back once the GPU is done with it (docs/mt/memory.md). No Vulkan here: tests/test_memory_tables.cpp.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <type_traits>
#include <utility>
#include <vector>
#include <sys/mman.h>

namespace BbMemory {

/// `count` zeroed elements in pages the kernel makes on the first write: a page never written costs nothing,
/// also when it is read. (A std::array or std::vector of this size is written in full when it is made.)
template <typename T>
class LazyTable {
    static_assert(std::is_trivially_destructible_v<T> && std::is_trivially_copyable_v<T>);

public:
    explicit LazyTable(std::size_t count_) : count{count_} {
#ifndef MAP_NORESERVE
#define MAP_NORESERVE 0
#endif
        void* mem = mmap(nullptr, count * sizeof(T), PROT_READ | PROT_WRITE,
                         MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        if (mem == MAP_FAILED) {
            std::fprintf(stderr, "STOP: no address space for a table of %zu bytes\n", count * sizeof(T));
            std::abort();
        }
        data_ = static_cast<T*>(mem);
    }
    ~LazyTable() {
        munmap(data_, count * sizeof(T));
    }
    LazyTable(const LazyTable&) = delete;
    LazyTable& operator=(const LazyTable&) = delete;

    T& operator[](std::size_t i) noexcept {
        return data_[i];
    }
    const T& operator[](std::size_t i) const noexcept {
        return data_[i];
    }
    [[nodiscard]] std::size_t size() const noexcept {
        return count;
    }

private:
    T* data_ = nullptr;
    std::size_t count;
};

/// Things the GPU may still use, each until a tick: Take gives back those whose tick the GPU has passed.
/// What replaced them was recorded in tick `now`; the draw that led to it may go on with the old one, also after
/// a submission in its middle (the next tick). So a thing goes when tick now + Margin is done.
template <typename T>
class RetireList {
public:
    static constexpr std::uint64_t Margin = 2;

    void Add(T item, std::uint64_t now, std::uint64_t bytes) {
        entries.push_back({std::move(item), now + Margin, bytes});
        waiting += bytes;
    }
    /// done(tick): whether the GPU has finished tick. give(item, bytes) for each that goes.
    template <typename Done, typename Give>
    void Take(Done&& done, Give&& give) {
        std::size_t gone = 0; // added in tick order: the first that has to wait ends it
        while (gone < entries.size() && done(entries[gone].tick)) {
            give(entries[gone].item, entries[gone].bytes);
            waiting -= entries[gone].bytes;
            freed += entries[gone].bytes;
            ++gone;
        }
        entries.erase(entries.begin(), entries.begin() + static_cast<std::ptrdiff_t>(gone));
    }
    [[nodiscard]] bool Empty() const noexcept {
        return entries.empty();
    }
    [[nodiscard]] std::uint64_t WaitingBytes() const noexcept {
        return waiting;
    }
    [[nodiscard]] std::uint64_t FreedBytes() const noexcept {
        return freed;
    }

private:
    struct Entry {
        T item;
        std::uint64_t tick, bytes;
    };
    std::vector<Entry> entries;
    std::uint64_t waiting = 0, freed = 0;
};

/// The size in bytes of the address table (one entry of 8 bytes for each block) that holds `end_bytes`: doubled
/// from `size` until it does, at most `full`.
[[nodiscard]] constexpr std::uint64_t GrownTable(std::uint64_t size, std::uint64_t end_bytes,
                                                 std::uint64_t full) noexcept {
    while (size < end_bytes && size < full) {
        size *= 2;
    }
    return std::min(size, full);
}

} // namespace BbMemory

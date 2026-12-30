// SPDX-License-Identifier: GPL-2.0-or-later
// bbport: large blocks of memory that are used again. Every submission of the game copied its commands twice and made a
// record for each draw, in new memory each time: 37,000 pages a second had to be mapped and cleared by the kernel on the
// Thor (docs/mt/cpu-power.md), then cleared again by us and overwritten. A block here keeps its pages and what was in it:
// the user writes all it reads. (tests/test_power.cpp)
#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstddef>
#include <memory>
#include <mutex>
#include <new>
#include <type_traits>
#include <utility>
#include <vector>

#include "bbport_power.h"

namespace BbBlocks {

class Pool {
public:
    using Clock = std::chrono::steady_clock;
    static constexpr std::size_t Limit = 32u << 20;  ///< bytes kept unused at most
    static constexpr auto Idle = std::chrono::seconds(5); ///< a block unused for so long is given back

    /// `size` is raised to the block's. Contents: anything.
    std::byte* Take(std::size_t& size) {
        const unsigned c = ClassOf(size);
        size = std::size_t{1} << c;
        {
            std::scoped_lock lk{lock};
            auto& list = classes[c];
            if (!list.empty()) {
                std::byte* const block = list.back().block;
                list.pop_back();
                kept -= size;
                return block;
            }
        }
        return static_cast<std::byte*>(::operator new(size, std::align_val_t{64}));
    }
    void Give(std::byte* block, std::size_t size, Clock::time_point now = Clock::now()) {
        std::vector<std::byte*> free;
        {
            std::scoped_lock lk{lock};
            if (kept + size > Limit) {
                free.push_back(block);
            } else {
                classes[ClassOf(size)].push_back({block, now});
                kept += size;
            }
            // The last given is taken first, so what lies at the front is what play no longer needs.
            for (unsigned c = 0; c < classes.size(); ++c) {
                auto& list = classes[c];
                std::size_t old = 0;
                while (old < list.size() && now - list[old].since > Idle) free.push_back(list[old++].block);
                kept -= old << c;
                list.erase(list.begin(), list.begin() + std::ptrdiff_t(old));
            }
        }
        for (std::byte* const b : free) ::operator delete(b, std::align_val_t{64});
    }
    [[nodiscard]] std::size_t Kept() {
        std::scoped_lock lk{lock};
        return kept;
    }

private:
    static unsigned ClassOf(std::size_t size) {
        return unsigned(std::bit_width(std::max<std::size_t>(size, 4096) - 1));
    }
    struct Entry {
        std::byte* block;
        Clock::time_point since;
    };
    std::mutex lock;
    std::array<std::vector<Entry>, 48> classes; ///< by the power of two
    std::size_t kept = 0;
};
/// Never destroyed: a submission may end after the exit handlers.
inline Pool& Shared() {
    static Pool& pool = *new Pool;
    return pool;
}

/// An array of plain values in a block of the pool (submit_reuse) or in memory of its own, cleared as before.
template <typename T>
class Array {
public:
    Array() = default;
    Array(std::size_t count_, bool reuse) : count{count_}, pooled{reuse && count_ != 0} {
        if (count == 0) return;
        if (pooled) {
            bytes = count * sizeof(T);
            block = Shared().Take(bytes);
        } else {
            own = std::make_unique<T[]>(count);
        }
    }
    Array(Array&& o) noexcept { *this = std::move(o); }
    Array& operator=(Array&& o) noexcept {
        std::swap(own, o.own);
        std::swap(block, o.block);
        std::swap(bytes, o.bytes);
        std::swap(count, o.count);
        std::swap(pooled, o.pooled);
        return *this;
    }
    ~Array() {
        if (block) Shared().Give(block, bytes);
    }
    [[nodiscard]] T* data() { return pooled ? reinterpret_cast<T*>(block) : own.get(); }
    [[nodiscard]] const T* data() const { return pooled ? reinterpret_cast<const T*>(block) : own.get(); }
    [[nodiscard]] std::size_t size() const { return count; }
    [[nodiscard]] bool Reused() const { return pooled; }
    T& operator[](std::size_t i) { return data()[i]; }
    const T& operator[](std::size_t i) const { return data()[i]; }

private:
    static_assert(std::is_trivially_destructible_v<T> && alignof(T) <= 64);
    std::unique_ptr<T[]> own;
    std::byte* block = nullptr;
    std::size_t bytes = 0, count = 0;
    bool pooled = false;
};

} // namespace BbBlocks

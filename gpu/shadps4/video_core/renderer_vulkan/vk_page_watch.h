// SPDX-License-Identifier: GPL-2.0-or-later
// bbport: watched pages shared by many owners (the meshes of BB_MESH_LOD and BB_CLUSTER_CULL):
// a page is protected when its first owner asks and let go when its last one does. The page
// manager counts watchers in a byte, so it is told once. Pure (tests/test_cluster_cull.cpp).
#pragma once

#include <cstdint>
#include <span>
#include <unordered_map>
#include <utility>

namespace BbPageWatch {

constexpr uint64_t Page = 4096;
using Range = std::pair<uint64_t, uint64_t>; ///< address and size, whole pages

class Pages {
public:
    /// `protect(page, on)` is called where a page's first owner comes or its last one goes.
    template <class Protect>
    void Watch(std::span<const Range> ranges, bool watch, Protect&& protect) {
        for (const auto& [from, size] : ranges) {
            for (uint64_t page = from; page < from + size; page += Page) {
                uint32_t& owners = count[page];
                if (watch) {
                    if (owners++ == 0) protect(page, true);
                } else if (--owners == 0) {
                    protect(page, false);
                    count.erase(page);
                }
            }
        }
    }
    [[nodiscard]] bool Watched(uint64_t address, uint64_t size) const {
        for (uint64_t page = address & ~(Page - 1); page < address + size; page += Page) {
            if (count.contains(page)) return true;
        }
        return false;
    }
    [[nodiscard]] size_t Size() const {
        return count.size();
    }

private:
    std::unordered_map<uint64_t, uint32_t> count;
};

/// Whether a write of [address, address + size) touches one of an owner's ranges.
inline bool Touches(std::span<const Range> ranges, uint64_t address, uint64_t size) {
    for (const auto& [from, length] : ranges) {
        if (from < address + size && address < from + length) return true;
    }
    return false;
}

} // namespace BbPageWatch

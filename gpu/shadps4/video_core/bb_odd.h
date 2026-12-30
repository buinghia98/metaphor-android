// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <atomic>
#include <cstdio>
#include <cstdlib>

/// bbport: a graphics state the renderer has no answer for. One odd draw must not end the game:
/// it is named (the first four times at each place) and the caller goes on with a fallback.
/// BB_STRICT_STATE=1 stops there as before (diagnostics).
namespace BbOdd {
inline bool Strict() {
    static const bool strict = [] {
        const char* env = std::getenv("BB_STRICT_STATE");
        return env && env[0] == '1';
    }();
    return strict;
}
} // namespace BbOdd

#define BB_ODD_STATE(what, value)                                                                  \
    do {                                                                                           \
        static std::atomic<unsigned> said{0};                                                      \
        if (said.fetch_add(1, std::memory_order_relaxed) < 4) {                                    \
            std::printf("GPU: odd state, going on with a fallback: %s (%llu) at %s:%d\n", what,    \
                        static_cast<unsigned long long>(value), __FILE_NAME__, __LINE__);          \
            std::fflush(stdout);                                                                   \
        }                                                                                          \
        if (BbOdd::Strict()) {                                                                     \
            std::abort();                                                                          \
        }                                                                                          \
    } while (false)

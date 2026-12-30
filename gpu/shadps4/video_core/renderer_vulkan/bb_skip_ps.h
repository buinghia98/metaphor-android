// SPDX-License-Identifier: GPL-2.0-or-later
// bbport (diagnostics): draws of the listed pixel shaders are left out, to find what paints a fault.
// BB_SKIP_PS=<hex,hex> at start; BB_SKIP_PS_FILE=<file> read about once a second, so the list can be
// changed while the game runs. tests/test_skip_ps.cpp.
#pragma once

#include <cstdint>
#include <string_view>
#include <vector>

namespace BbSkipPs {

/// The hashes of a list: hexadecimal numbers ("93937085", "0x93937085") with anything else between.
inline std::vector<uint64_t> Parse(std::string_view text) {
    std::vector<uint64_t> out;
    uint64_t value = 0;
    int digits = 0;
    for (size_t i = 0; i <= text.size(); ++i) {
        const char c = i < text.size() ? text[i] : ' ';
        const int d = c >= '0' && c <= '9'   ? c - '0'
                      : c >= 'a' && c <= 'f' ? c - 'a' + 10
                      : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                             : -1;
        if (d >= 0) {
            value = value << 4 | uint64_t(d);
            ++digits;
        } else if ((c == 'x' || c == 'X') && digits == 1 && value == 0) {
            digits = 0; // the "0x" before a number
        } else {
            if (digits >= 4) out.push_back(value);
            value = 0;
            digits = 0;
        }
    }
    return out;
}

} // namespace BbSkipPs

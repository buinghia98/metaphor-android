// SPDX-License-Identifier: GPL-2.0-or-later
// Running a unit whose entry check is taken (bbr_dirty[i] set), for wrapped units (guest_cpu_wrap in src/guest_cpu.h, docs/mt/heap.md).
// A unit starts by reading its byte of bbr_dirty[] and goes to bbr_dirty_entry when it is set. A wrapped unit's byte stays set, so every
// entry, direct calls too, comes to the wrapper; the wrapper then has to run the unit's own code past that check. Nothing is
// written: the few instructions of the check are read, their registers worked out, and the unit is entered behind them with those registers.
// Only where the check comes first (adrp, add, ldrb, cbnz): a unit that saves registers before it cannot be entered so and is refused.
#pragma once
#include <cstdint>
#include "guest_state.h"

namespace bbaot {
struct PastCheck {
    uint64_t entry = 0;      // where the unit goes on; 0: refused
    uint64_t x[8] = {};      // x8..x15 as the check leaves them
};

// `flag`: the unit's byte of bbr_dirty[]. The registers are those of a byte that reads 0.
inline PastCheck ParseCheck(const uint32_t* code, uint64_t flag) {
    PastCheck p;
    uint64_t value[8] = {};
    bool known[8] = {}, loaded = false;
    unsigned flag_reg = 0;
    for (unsigned i = 0; i < 8; ++i) {
        const uint32_t in = code[i];
        const uint64_t pc = reinterpret_cast<uint64_t>(code + i);
        const unsigned rd = in & 31, rn = (in >> 5) & 31;
        if ((in & 0x9f000000u) == 0x90000000u) {            // adrp
            if (rd < 8 || rd > 15) return {};
            int64_t pages = int64_t((in >> 5 & 0x7ffff) << 2 | (in >> 29 & 3));
            if (pages & (1 << 20)) pages -= 1 << 21;
            value[rd - 8] = (pc & ~uint64_t(0xfff)) + uint64_t(pages * 4096);
            known[rd - 8] = true;
        } else if ((in & 0xff800000u) == 0x91000000u) {     // add x, x, #imm{, lsl 12}
            if (rd < 8 || rd > 15 || rn < 8 || rn > 15 || !known[rn - 8]) return {};
            const uint64_t imm = in >> 10 & 0xfff;
            value[rd - 8] = value[rn - 8] + (in >> 22 & 1 ? imm << 12 : imm);
            known[rd - 8] = true;
        } else if ((in & 0xffc00000u) == 0x39400000u) {     // ldrb w, [x, #imm]
            if (loaded || rd < 8 || rd > 15 || rn < 8 || rn > 15 || !known[rn - 8]) return {};
            if (value[rn - 8] + (in >> 10 & 0xfff) != flag) return {};
            value[rd - 8] = 0;
            known[rd - 8] = true;
            flag_reg = rd;
            loaded = true;
        } else if ((in & 0xff000000u) == 0x35000000u) {     // cbnz w
            if (!loaded || rd != flag_reg) return {};
            for (unsigned k = 0; k < 8; ++k) p.x[k] = value[k];
            p.entry = pc + 4;
            return p;
        } else {
            return {};
        }
    }
    return {};
}

#if defined(__aarch64__)
inline void RunPastCheck(const PastCheck& p, GuestState* s) {
    register uint64_t x0 __asm__("x0") = reinterpret_cast<uint64_t>(s);
    register const uint64_t* x16 __asm__("x16") = p.x;
    register uint64_t x17 __asm__("x17") = p.entry;
    __asm__ volatile(
        "ldp x8, x9, [x16]\n ldp x10, x11, [x16, #16]\n ldp x12, x13, [x16, #32]\n ldp x14, x15, [x16, #48]\n blr x17\n"
        : "+r"(x0), "+r"(x16), "+r"(x17)
        :
        : "x1", "x2", "x3", "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x30", "cc", "memory", "v0", "v1",
          "v2", "v3", "v4", "v5", "v6", "v7", "v8", "v9", "v10", "v11", "v12", "v13", "v14", "v15", "v16", "v17", "v18", "v19", "v20", "v21", "v22",
          "v23", "v24", "v25", "v26", "v27", "v28", "v29", "v30", "v31");
}
#endif

// The other way, for any unit: its byte is cleared for the length of the call, so it is entered at its start as usual. A call of the same
// function by another thread meanwhile is not seen: only for functions that are called rarely (guest_cpu_wrap_rare).
inline void RunWithByteClear(uint8_t* flag, void (*unit)(GuestState*), GuestState* s) {
    __atomic_store_n(flag, uint8_t(0), __ATOMIC_RELEASE);
    unit(s);
    __atomic_store_n(flag, uint8_t(1), __ATOMIC_RELEASE);
}
}  // namespace bbaot

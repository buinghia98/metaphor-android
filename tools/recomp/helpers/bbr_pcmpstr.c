// SPDX-License-Identifier: GPL-3.0-or-later
// PCMPESTRI/M and PCMPISTRI/M (SSE4.2 and their VEX forms) up to IntRes2 and the flags, written from the definition in Intel's
// SDM, volume 2, section 4.1 "Imm8 control byte operation". Included by bbr_x87_all.c, so it is linked into every translated
// library; the lowering calls it for FEX's VPCMPESTRX / VPCMPISTRX ops (the front end makes ECX, XMM0, PF and AF from the result).
//   control: imm8 (bits 0-7); bit 8: REX.W / VEX.W of the explicit-length forms (RAX and RDX are 64-bit lengths)
//   result:  bits 0-15 IntRes2, bit 28 OF, bit 29 CF, bit 30 ZF, bit 31 SF
#include <stdint.h>

static int bbr_pcmp_element(uint64_t lo, uint64_t hi, int i, unsigned control) {
  const unsigned width = (control & 1) ? 16 : 8;
  const unsigned bit = (unsigned)i * width;
  const uint64_t raw = (bit < 64 ? lo >> bit : hi >> (bit - 64)) & ((1u << width) - 1);
  if (!(control & 2)) return (int)raw;
  return width == 8 ? (int)(int8_t)raw : (int)(int16_t)raw;
}

static uint32_t bbr_pcmp_core(uint64_t a_lo, uint64_t a_hi, int la, uint64_t b_lo, uint64_t b_hi, int lb, unsigned control) {
  const int n = (control & 1) ? 8 : 16;
  int a[16], b[16];
  for (int i = 0; i < n; ++i) { a[i] = bbr_pcmp_element(a_lo, a_hi, i, control); b[i] = bbr_pcmp_element(b_lo, b_hi, i, control); }
  uint32_t res = 0;
  switch ((control >> 2) & 3) {
  case 0: // equal any: b[j] is one of a's valid elements
    for (int j = 0; j < lb; ++j)
      for (int i = 0; i < la; ++i)
        if (a[i] == b[j]) { res |= 1u << j; break; }
    break;
  case 1: // ranges: b[j] lies in one of a's valid pairs
    for (int j = 0; j < lb; ++j)
      for (int i = 0; i + 1 < la; i += 2)
        if (b[j] >= a[i] && b[j] <= a[i + 1]) { res |= 1u << j; break; }
    break;
  case 2: // equal each: invalid against invalid is true, invalid against valid is false
    for (int j = 0; j < n; ++j) {
      const int va = j < la, vb = j < lb;
      if (va && vb ? a[j] == b[j] : va == vb) res |= 1u << j;
    }
    break;
  default: // equal ordered (substring a in b): a invalid is true, b invalid under a valid a is false
    for (int j = 0; j < n; ++j) {
      int all = 1;
      for (int i = 0; i < la && i + j < n; ++i)
        if (i + j >= lb || a[i] != b[i + j]) { all = 0; break; }
      if (all) res |= 1u << j;
    }
    break;
  }
  // polarity (bits 5:4): 01 negates all n bits, 11 only those of b's valid elements
  if (((control >> 4) & 3) == 1) res ^= (1u << n) - 1;
  if (((control >> 4) & 3) == 3) res ^= (1u << lb) - 1;
  uint32_t flags = 0;
  if (res & 1) flags |= 1u << 28;
  if (res) flags |= 1u << 29;
  if (lb < n) flags |= 1u << 30;
  if (la < n) flags |= 1u << 31;
  return res | flags;
}

// explicit length: |EAX| or |RAX|, saturated to the number of elements
static int bbr_pcmp_explicit(uint64_t reg, unsigned control) {
  const int64_t n = (control & 1) ? 8 : 16;
  const int64_t v = (control & 0x100) ? (int64_t)reg : (int64_t)(int32_t)(uint32_t)reg;
  if (v > n || v < -n) return (int)n;
  return (int)(v < 0 ? -v : v);
}

// implicit length: up to the first zero element
static int bbr_pcmp_implicit(uint64_t lo, uint64_t hi, unsigned control) {
  const int n = (control & 1) ? 8 : 16;
  int l = 0;
  while (l < n && bbr_pcmp_element(lo, hi, l, control & ~2u) != 0) ++l;
  return l;
}

uint32_t bbr_pcmpestr(uint64_t a_lo, uint64_t a_hi, uint64_t b_lo, uint64_t b_hi, uint64_t rax, uint64_t rdx, uint32_t control) {
  return bbr_pcmp_core(a_lo, a_hi, bbr_pcmp_explicit(rax, control), b_lo, b_hi, bbr_pcmp_explicit(rdx, control), control);
}

uint32_t bbr_pcmpistr(uint64_t a_lo, uint64_t a_hi, uint64_t b_lo, uint64_t b_hi, uint32_t control) {
  return bbr_pcmp_core(a_lo, a_hi, bbr_pcmp_implicit(a_lo, a_hi, control), b_lo, b_hi, bbr_pcmp_implicit(b_lo, b_hi, control), control);
}

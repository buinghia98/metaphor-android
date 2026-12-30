// SPDX-License-Identifier: GPL-3.0-or-later
// Runs x86 instructions through bb-recomp's lifter and AArch64 lowering, compiled in process on an Apple Silicon Mac, and compares
// with a plain C++ model of Intel's definition over random operands:
//   PCMPESTRI/M, PCMPISTRI/M (SSE and VEX, VEX.W0/W1), every imm8, register and memory operand: ECX, XMM0, all six flags
//   VMASKMOVPS/PD, VPMASKMOVD/Q, 128 and 256 bit, loads and stores, across a PROT_NONE page: masked-out elements are not touched
// Build and run: tests/run_recomp_x86_ops.sh <bb-recomp build dir>
#include "codegen.h"
#include "lifter.h"
#include "lower_llvm.h"

#include <llvm/ExecutionEngine/Orc/LLJIT.h>
#include <llvm/ExecutionEngine/Orc/ExecutionUtils.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/Target/TargetMachine.h>

#include <FEXCore/Core/CoreState.h>
#include <FEXCore/Core/X86Enums.h>

#include <csetjmp>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <random>
#include <sys/mman.h>
#include <unistd.h>
#include <vector>

using namespace llvm;
using FEXCore::Core::CPUState;

extern "C" uint32_t bbr_pcmpestr(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint32_t);
extern "C" uint32_t bbr_pcmpistr(uint64_t, uint64_t, uint64_t, uint64_t, uint32_t);

static sigjmp_buf g_out;
extern "C" void bbr_trap(CPUState*, uint64_t kind) { fprintf(stderr, "bbr_trap %llx\n", (unsigned long long)kind); siglongjmp(g_out, 1); }
static volatile sig_atomic_t g_inGuest = 0;
static void onFault(int sig, siginfo_t* si, void*) {
  if (!g_inGuest) { fprintf(stderr, "signal %d outside the guest code, address %p\n", sig, si->si_addr); _exit(3); }
  g_inGuest = 0;
  siglongjmp(g_out, 2);
}

// --------------------------------------------------------------------------------------------- JIT ------------
static std::unique_ptr<orc::LLJIT> g_jit;
static std::unique_ptr<TargetMachine> g_tm;
static std::unique_ptr<Lifter> g_lifter;
static ElfImage g_img; // base 0: guest addresses are host addresses
static uint8_t* g_code; static size_t g_used = 0;
using Fn = void (*)(CPUState*);

static void setup() {
  initLlvmTargets();
  g_jit = cantFail(orc::LLJITBuilder().create());
  orc::SymbolMap sm;
  auto sym = [&](const char* n, void* p) { sm[g_jit->mangleAndIntern(n)] = {orc::ExecutorAddr::fromPtr(p), JITSymbolFlags::Exported}; };
  sym("bbr_trap", (void*)&bbr_trap); sym("bbr_pcmpestr", (void*)&bbr_pcmpestr); sym("bbr_pcmpistr", (void*)&bbr_pcmpistr);
  static uint8_t dirty[4096]; sym("bbr_dirty", dirty);
  cantFail(g_jit->getMainJITDylib().define(orc::absoluteSymbols(std::move(sm))));
  g_jit->getMainJITDylib().addGenerator(cantFail(orc::DynamicLibrarySearchGenerator::GetForCurrentProcess(g_jit->getDataLayout().getGlobalPrefix())));
  TargetSpec ts; ts.aarch64 = true; ts.opt = 1;
  g_tm = makeTargetMachine(ts, true);
  g_code = (uint8_t*)mmap(nullptr, 16 << 20, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
  LiftOptions lo; lo.gapUnits = false; lo.multiblock = true;
  g_lifter = std::make_unique<Lifter>(g_img, lo);
}

static Fn compile(const std::vector<uint8_t>& bytes) {
  uint8_t* at = g_code + g_used;
  memcpy(at, bytes.data(), bytes.size());
  g_used += (bytes.size() + 63) & ~63ull;
  struct Sink : UnitSink {
    std::unique_ptr<LLVMContext> ctx = std::make_unique<LLVMContext>();
    std::unique_ptr<Module> mod = std::make_unique<Module>("t", *ctx);
    std::unique_ptr<UnitLowerer> ul;
    std::vector<std::string> unsup; int units = 0;
    void unit(uint64_t entry, bool, const void* ir, const UnitMeta& meta) override {
      LowerResult lr; ul->lower(entry, ir, &lr, &meta); ++units;
      for (auto& u : lr.unsupported) unsup.push_back(u);
    }
  } sink;
  // the host's object format (the translator's own target is Android ELF)
  sink.mod->setDataLayout(g_jit->getDataLayout());
  sink.mod->setTargetTriple(g_jit->getTargetTriple());
  LowerOptions o;
  o.fixedImageBase = true; o.aarch64 = true; o.hiddenUnits = false; o.calleeSaved = false; o.storeFlagsAtCalls = true;
  o.isKnownUnit = [](uint64_t) { return false; };
  sink.ul = std::make_unique<UnitLowerer>(*sink.ctx, *sink.mod, o);
  FuncResult fr;
  g_lifter->lift(Func{(uint64_t)at, (uint64_t)at + bytes.size()}, fr, nullptr, nullptr, nullptr, &sink);
  if (fr.status != LiftStatus::Clean || sink.units != 1 || !sink.unsup.empty()) {
    fprintf(stderr, "lift/lower failed: %s %s\n", fr.reason.c_str(), sink.unsup.empty() ? "" : sink.unsup[0].c_str());
    exit(1);
  }
  optimizeModule(*sink.mod, *g_tm, 1);
  cantFail(g_jit->addIRModule(orc::ThreadSafeModule(std::move(sink.mod), std::move(sink.ctx))));
  return cantFail(g_jit->lookup(unitName((uint64_t)at))).toPtr<Fn>();
}

// ------------------------------------------------------------------------------------ guest state -------------
alignas(64) static uint8_t g_stack[4096];
struct Vec { uint64_t q[4]; }; // ymm: q[0..1] xmm, q[2..3] the upper half
static void setYmm(CPUState& s, int r, const Vec& v) { memcpy(s.xmm.sse.data[r], v.q, 16); memcpy(s.avx_high[r], v.q + 2, 16); }
static Vec getYmm(const CPUState& s, int r) { Vec v; memcpy(v.q, s.xmm.sse.data[r], 16); memcpy(v.q + 2, s.avx_high[r], 16); return v; }
static CPUState& fresh() {
  alignas(64) static CPUState s;
  new (&s) CPUState();
  s.gregs[FEXCore::X86State::REG_RSP] = (uint64_t)(g_stack + 2048);
  return s;
}

static std::mt19937_64 rng(12345);
static unsigned long g_checks = 0, g_fail = 0;
static void expect(bool ok, const char* what, unsigned a, unsigned b) {
  ++g_checks;
  if (!ok && ++g_fail <= 20) fprintf(stderr, "FAIL %s (%#x, %u)\n", what, a, b);
}

// ------------------------------------------------------------------------------- PCMPxSTRx: the model ---------
// Intel SDM vol. 2, 4.1: the BoolRes matrix with the override for invalid elements, aggregation, polarity.
struct StrRes { unsigned res; bool cf, zf, sf, of; };
static StrRes model(const uint8_t* a, const uint8_t* b, bool explicitLen, uint64_t rax, uint64_t rdx, bool w64, unsigned imm) {
  const bool words = imm & 1, sign = imm & 2;
  const int n = words ? 8 : 16;
  int ea[16], eb[16];
  for (int i = 0; i < n; ++i) {
    if (words) { uint16_t x, y; memcpy(&x, a + 2 * i, 2); memcpy(&y, b + 2 * i, 2); ea[i] = sign ? (int16_t)x : x; eb[i] = sign ? (int16_t)y : y; }
    else { ea[i] = sign ? (int8_t)a[i] : a[i]; eb[i] = sign ? (int8_t)b[i] : b[i]; }
  }
  auto length = [&](const int* e, uint64_t reg) {
    if (explicitLen) {
      __int128 v = w64 ? (__int128)(int64_t)reg : (__int128)(int32_t)(uint32_t)reg;
      if (v < 0) v = -v;
      return v > n ? n : (int)v;
    }
    int l = 0; while (l < n && e[l]) ++l; return l;
  };
  const int la = length(ea, rax), lb = length(eb, rdx);
  const int agg = (imm >> 2) & 3;
  bool br[16][16]; // br[j][i]: element j of b against element i of a
  for (int j = 0; j < n; ++j)
    for (int i = 0; i < n; ++i) {
      bool v = agg == 1 ? ((i & 1) ? eb[j] <= ea[i] : eb[j] >= ea[i]) : eb[j] == ea[i];
      const bool ia = i >= la, ib = j >= lb;
      if (ia || ib) {
        if (agg == 0 || agg == 1) v = false;
        else if (agg == 2) v = ia && ib;
        else v = ia; // equal ordered: a invalid -> true; a valid, b invalid -> false
      }
      br[j][i] = v;
    }
  unsigned r1 = 0;
  for (int j = 0; j < n; ++j) {
    bool r = false;
    switch (agg) {
    case 0: for (int i = 0; i < n; ++i) r |= br[j][i]; break;
    case 1: for (int i = 0; i < n; i += 2) r |= br[j][i] && br[j][i + 1]; break;
    case 2: r = br[j][j]; break;
    default: r = true; for (int i = 0, k = j; k < n; ++i, ++k) r &= br[k][i]; break;
    }
    r1 |= (unsigned)r << j;
  }
  unsigned r2 = 0;
  for (int i = 0; i < n; ++i) {
    bool bit = (r1 >> i) & 1;
    if (imm & 0x10) { if (!(imm & 0x20)) bit = !bit; else if (i < lb) bit = !bit; }
    r2 |= (unsigned)bit << i;
  }
  return {r2, r2 != 0, lb < n, la < n, (r2 & 1) != 0};
}

static void randomString(uint8_t* p) {
  static const uint8_t alpha[] = {0, 1, 2, 'a', 'b', 'c', 'z', 0x7f, 0x80, 0x81, 0xfe, 0xff};
  const unsigned mode = rng() % 4;
  for (int i = 0; i < 16; ++i)
    p[i] = mode == 0 ? (uint8_t)rng() : mode == 1 ? alpha[rng() % sizeof alpha] : mode == 2 ? alpha[1 + rng() % 5] : alpha[3 + rng() % 3];
  if (mode >= 2 && (rng() & 1)) { const unsigned at = rng() % 16; p[at] = 0; if (at & 1) p[at - 1] = 0; }
}
static uint64_t randomLength() {
  switch (rng() % 5) {
  case 0: return rng() % 20;
  case 1: return (uint64_t)-(int64_t)(rng() % 20);
  case 2: return (rng() << 32) | (rng() % 18);                    // upper half matters only with W1
  case 3: { static const uint64_t k[] = {0x80000000ull, 0x8000000000000000ull, 0xffffffffull, 0x7fffffffull, 16, 8, 17, (uint64_t)-16, (uint64_t)-17}; return k[rng() % 9]; }
  default: return rng();
  }
}

static void testStrings(int rounds) {
  alignas(16) static uint8_t mem[64];
  for (unsigned form = 0; form < 6; ++form) { // 0 VEX.W0, 1 VEX.W1, 2 SSE, 3 SSE REX.W, 4 VEX memory operand, 5 SSE memory operand
    for (unsigned kind = 0; kind < 4; ++kind) { // 60 ESTRM, 61 ESTRI, 62 ISTRM, 63 ISTRI
      const bool explicitLen = kind < 2, index = kind & 1, w64 = form == 1 || form == 3, vex = form == 0 || form == 1 || form == 4, inMem = form >= 4;
      for (unsigned imm = 0; imm < 256; ++imm) {
        // the exotic forms: a spread of immediates is enough
        if (form != 0 && (imm % 7) != (form % 7)) continue;
        std::vector<uint8_t> c;
        if (vex) c = {0xC4, 0xE3, (uint8_t)(w64 ? 0xF9 : 0x79), (uint8_t)(0x60 + kind)};
        else { c.push_back(0x66); if (w64) c.push_back(0x48); c.insert(c.end(), {0x0F, 0x3A, (uint8_t)(0x60 + kind)}); }
        c.push_back(inMem ? 0x0E : 0xCA); // xmm1, [rsi] | xmm1, xmm2
        c.push_back((uint8_t)imm);
        c.insert(c.end(), {0x9C, 0x41, 0x58, 0xC3}); // pushfq; pop r8; ret
        Fn f = compile(c);
        for (int t = 0; t < rounds; ++t) {
          Vec a {}, b {}, x0 {};
          randomString((uint8_t*)a.q); randomString((uint8_t*)b.q);
          if ((rng() & 7) == 0) b = a;
          for (auto& q : x0.q) q = rng();
          CPUState& s = fresh();
          setYmm(s, 0, x0); setYmm(s, 1, a); setYmm(s, 2, b);
          uint8_t* m = mem + (rng() % 17); // any alignment
          memcpy(m, b.q, 16);
          const uint64_t rax = randomLength(), rdx = randomLength(), rcx = rng();
          s.gregs[FEXCore::X86State::REG_RAX] = rax; s.gregs[FEXCore::X86State::REG_RDX] = rdx;
          s.gregs[FEXCore::X86State::REG_RCX] = rcx; s.gregs[FEXCore::X86State::REG_RSI] = (uint64_t)m;
          f(&s);
          const StrRes w = model((uint8_t*)a.q, (uint8_t*)b.q, explicitLen, rax, rdx, w64, imm);
          const uint64_t fl = s.gregs[FEXCore::X86State::REG_R8];
          const unsigned got = (fl & 1) | ((fl >> 2 & 1) << 1) | ((fl >> 4 & 1) << 2) | ((fl >> 6 & 1) << 3) | ((fl >> 7 & 1) << 4) | ((fl >> 11 & 1) << 5);
          const unsigned want = w.cf | (w.zf << 3) | (w.sf << 4) | (w.of << 5); // PF and AF are cleared
          expect(got == want, "flags", imm, form * 10 + kind);
          const int n = (imm & 1) ? 8 : 16;
          if (index) {
            uint64_t idx = n;
            if (w.res) idx = (imm & 0x40) ? 31 - __builtin_clz(w.res) : __builtin_ctz(w.res);
            expect(s.gregs[FEXCore::X86State::REG_RCX] == idx, "ecx", imm, form * 10 + kind);
            const Vec y = getYmm(s, 0);
            expect(!memcmp(y.q, x0.q, 32), "xmm0 kept", imm, form * 10 + kind);
          } else {
            uint8_t m0[16] = {};
            if (imm & 0x40) { for (int i = 0; i < n; ++i) if (w.res >> i & 1) memset(m0 + i * (16 / n), 0xff, 16 / n); }
            else memcpy(m0, &w.res, 2);
            const Vec y = getYmm(s, 0);
            expect(!memcmp(y.q, m0, 16), "xmm0", imm, form * 10 + kind);
            if (vex) expect(!y.q[2] && !y.q[3], "ymm0 upper zeroed (VEX.128)", imm, form * 10 + kind);
            else expect(y.q[2] == x0.q[2] && y.q[3] == x0.q[3], "ymm0 upper kept (SSE)", imm, form * 10 + kind);
            expect(s.gregs[FEXCore::X86State::REG_RCX] == rcx, "ecx kept", imm, form * 10 + kind);
          }
          const Vec ya = getYmm(s, 1);
          expect(!memcmp(ya.q, a.q, 32), "xmm1 kept", imm, form * 10 + kind);
        }
      }
    }
  }
}

// ------------------------------------------------------------------------------------- masked moves -----------
static void testMasked(int rounds) {
  const size_t page = (size_t)getpagesize();
  uint8_t* m = (uint8_t*)mmap(nullptr, 2 * page, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
  mprotect(m + page, page, PROT_NONE);
  struct sigaction sa {}; sa.sa_sigaction = onFault; sigemptyset(&sa.sa_mask); sa.sa_flags = SA_NODEFER | SA_SIGINFO;
  sigaction(SIGSEGV, &sa, nullptr); sigaction(SIGBUS, &sa, nullptr);
  struct Op { uint8_t opc; bool w, store; unsigned esize; const char* name; };
  const Op ops[] = {{0x2C, false, false, 4, "vmaskmovps load"}, {0x2E, false, true, 4, "vmaskmovps store"},
                    {0x2D, false, false, 8, "vmaskmovpd load"}, {0x2F, false, true, 8, "vmaskmovpd store"},
                    {0x8C, false, false, 4, "vpmaskmovd load"}, {0x8E, false, true, 4, "vpmaskmovd store"},
                    {0x8C, true, false, 8, "vpmaskmovq load"}, {0x8E, true, true, 8, "vpmaskmovq store"}};
  unsigned n_fault = 0, n_guard = 0;
  for (unsigned oi = 0; oi < 8; ++oi) {
    const Op& op = ops[oi];
    for (unsigned L = 0; L < 2; ++L)
      for (unsigned sib = 0; sib < 2; ++sib) {
        const unsigned bytes = L ? 32 : 16, lanes = bytes / op.esize;
        // ymm9 (data/destination), ymm10 (mask); [rsi] or [rsi+rdi*4+8]
        std::vector<uint8_t> c = {0xC4, 0x62, (uint8_t)((op.w << 7) | ((~10 & 15) << 3) | (L << 2) | 1), op.opc};
        if (sib) c.insert(c.end(), {0x4C, 0xBE, 0x08});
        else c.push_back(0x0E);
        c.push_back(0xC3);
        Fn f = compile(c);
        for (int t = 0; t < rounds; ++t) {
          Vec data, mask;
          for (auto& q : data.q) q = rng();
          for (auto& q : mask.q) q = (rng() & 3) == 0 ? 0 : rng();
          // where the operand lies: `inside` bytes before the guard page (any byte position)
          const unsigned inside = t & 1 ? rng() % (bytes + 1) : bytes + rng() % 64;
          uint8_t* at = m + page - inside;
          bool selectedInGuard = false;
          for (unsigned i = 0; i < lanes; ++i) {
            const unsigned end = (i + 1) * op.esize;
            uint8_t* top = (uint8_t*)mask.q + end - 1;
            if (end > inside) {
              if (t % 8 != 7) *top &= 0x7f; // usually: nothing selected lies in the guard page
              if (*top & 0x80) selectedInGuard = true;
            }
          }
          for (int i = 1; i <= 128; ++i) m[page - i] = (uint8_t)rng();
          uint8_t before[128]; memcpy(before, m + page - 128, 128);
          CPUState& s = fresh();
          setYmm(s, 9, data); setYmm(s, 10, mask);
          const uint64_t rdi = rng() % 1000;
          s.gregs[FEXCore::X86State::REG_RSI] = sib ? (uint64_t)at - rdi * 4 - 8 : (uint64_t)at;
          s.gregs[FEXCore::X86State::REG_RDI] = rdi;
          const int how = sigsetjmp(g_out, 1);
          if (how == 0) { g_inGuest = 1; f(&s); g_inGuest = 0; }
          if (selectedInGuard) { expect(how == 2, "fault on a selected element", oi, inside); ++n_fault; continue; }
          expect(how == 0, "no fault for masked-out elements", oi, inside);
          if (how) continue;
          if (inside < bytes) ++n_guard;
          uint8_t after[128]; memcpy(after, before, 128);
          Vec want {};
          for (unsigned i = 0; i < lanes; ++i) {
            const unsigned off = i * op.esize;
            if (!(((uint8_t*)mask.q)[off + op.esize - 1] & 0x80)) continue;
            if (op.store) memcpy(after + 128 - inside + off, (uint8_t*)data.q + off, op.esize);
            else memcpy((uint8_t*)want.q + off, at + off, op.esize);
          }
          expect(!memcmp(m + page - 128, after, 128), "memory", oi, inside);
          const Vec y9 = getYmm(s, 9), y10 = getYmm(s, 10);
          if (!op.store) expect(!memcmp(y9.q, want.q, 32), op.name, oi, inside); // VEX.128: the upper half is zero
          else expect(!memcmp(y9.q, data.q, 32), "data kept", oi, inside);
          expect(!memcmp(y10.q, mask.q, 32), "mask kept", oi, inside);
        }
      }
  }
  printf("masked moves: %u runs with masked-out elements in the guard page, %u faulting runs\n", n_guard, n_fault);
}

int main(int argc, char** argv) {
  const int rounds = argc > 1 ? atoi(argv[1]) : 400;
  setvbuf(stdout, nullptr, _IOLBF, 0);
  setup();
  testMasked(rounds * 5);
  printf("masked moves done: %lu checks, %lu failed\n", g_checks, g_fail);
  fflush(stdout);
  testStrings(rounds);
  printf("%lu checks, %lu failed\n", g_checks, g_fail);
  return g_fail ? 1 : 0;
}

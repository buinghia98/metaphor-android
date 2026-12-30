// SPDX-License-Identifier: GPL-3.0-or-later
// The heap check (src/runtime_heap_check.c, cpu/guest_cpu_wrap.h) against the game's own translated allocator, on an Apple Silicon Mac, and the
// byte comparison of the renderer's write twins (bb_twin_runs.h) with the values of the crash of 2026-12-29 (docs/mt/heap.md).
//   test_heap_check [libmtaot.so]     without it: only the comparison
#include "cpu/guest_cpu_wrap.h"
#include "gpu/shadps4/video_core/buffer_cache/bb_twin_runs.h"
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <map>
#include <random>
#include <string>
#include <sys/mman.h>
#include <unistd.h>
#include <vector>
extern "C" {
#include "src/guest_cpu.h"
}
#include "src/runtime_heap_check.h"

// ---- the ELF file: only what the allocator's units touch is copied, at the same distances
struct Sym { uint32_t name; uint8_t info, other; uint16_t shndx; uint64_t value, size; };
struct Rela { uint64_t offset; uint32_t type, sym; int64_t addend; };
struct Shdr { uint32_t name, type; uint64_t flags, addr, offset, size; uint32_t link, info; uint64_t align, entsize; };
static uint8_t* lib;                       // where the library's address 0 is
static std::map<uint64_t, uint64_t> unit;  // guest offset -> library address
static uint64_t dirty_at;
static GuestState state;
static uint8_t stack_memory[1 << 16] __attribute__((aligned(16)));

struct Wrapped { uint64_t vaddr; GuestWrap fn; bbaot::PastCheck past; };
static std::vector<Wrapped> wrapped;
static void DirtyEntry(GuestState* s, uint64_t vaddr) {   // as bbr_dirty_entry
    for (const Wrapped& w : wrapped) {
        if (w.vaddr != vaddr) continue;
        uint64_t keep[4] = {};
        w.fn(s->gregs, 0, keep);
        bbaot::RunPastCheck(w.past, s);
        w.fn(s->gregs, 1, keep);
        return;
    }
    std::printf("bbr_dirty_entry for +%#llx\n", (unsigned long long)vaddr);
    std::abort();
}
static void NotExpected() { std::puts("a call out of the allocator that the test does not serve"); std::abort(); }

static bool LoadUnits(const char* path) {
    const int fd = open(path, O_RDONLY);
    if (fd < 0) return false;
    const off_t size = lseek(fd, 0, SEEK_END);
    const auto* f = static_cast<const uint8_t*>(mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0));
    close(fd);
    assert(f != MAP_FAILED);
    uint64_t shoff; std::memcpy(&shoff, f + 40, 8);
    uint16_t shnum, shstr; std::memcpy(&shnum, f + 60, 2); std::memcpy(&shstr, f + 62, 2);
    const auto* sh = reinterpret_cast<const Shdr*>(f + shoff);
    const char* names = reinterpret_cast<const char*>(f + sh[shstr].offset);
    const Shdr *text = nullptr, *plt = nullptr, *got = nullptr, *rela = nullptr, *dynsym = nullptr, *symtab = nullptr;
    uint64_t top = 0;
    for (unsigned i = 0; i < shnum; ++i) {
        const std::string n = names + sh[i].name;
        if (n == ".text") text = &sh[i];
        if (n == ".plt") plt = &sh[i];
        if (n == ".got.plt") got = &sh[i];
        if (n == ".rela.plt") rela = &sh[i];
        if (n == ".dynsym") dynsym = &sh[i];
        if (n == ".symtab") symtab = &sh[i];
        if (sh[i].flags & 2) top = std::max(top, sh[i].addr + sh[i].size);
    }
    if (!text || !plt || !got || !rela || !dynsym || !symtab) return false;
    const char* str = reinterpret_cast<const char*>(f + sh[symtab->link].offset);
    const auto* sym = reinterpret_cast<const Sym*>(f + symtab->offset);
    for (uint64_t i = 0; i < symtab->size / sizeof(Sym); ++i) {
        const char* n = str + sym[i].name;
        if (std::strncmp(n, "bbr_", 4)) continue;
        if (!std::strcmp(n, "bbr_dirty")) dirty_at = sym[i].value;
        for (const char* u : {"fe81d0", "fe8370", "fe84a0", "fe85d0", "fe87b0"})
            if (!std::strcmp(n + 4, u)) unit[std::strtoull(u, nullptr, 16)] = sym[i].value;
    }
    assert(unit.size() == 5 && dirty_at);
    lib = static_cast<uint8_t*>(mmap(nullptr, (top + 0xffff) & ~0xffffull, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0));
    assert(lib != MAP_FAILED);
    const auto code = [&](uint64_t from, uint64_t to) {
        const uint64_t a = from & ~0x3fffull, b = (to + 0x3fff) & ~0x3fffull;
        const uint64_t lo = std::max(a, text->addr), hi = std::min(b, plt->addr + plt->size);
        std::memcpy(lib + lo, f + text->offset + (lo - text->addr), hi - lo);
        assert(!mprotect(lib + a, b - a, PROT_READ | PROT_EXEC));
        __builtin___clear_cache(reinterpret_cast<char*>(lib + a), reinterpret_cast<char*>(lib + b));
    };
    assert(plt->offset - text->offset == plt->addr - text->addr);
    code(unit[0xfe81d0], unit[0xfe87b0] + 0x1000);
    code(plt->addr, plt->addr + plt->size);
    const char* dstr = reinterpret_cast<const char*>(f + sh[dynsym->link].offset);
    const auto* dsym = reinterpret_cast<const Sym*>(f + dynsym->offset);
    const auto* r = reinterpret_cast<const Rela*>(f + rela->offset);
    for (uint64_t i = 0; i < rela->size / sizeof(Rela); ++i) {
        const char* n = dstr + dsym[r[i].sym].name;
        const uint64_t to = !std::strcmp(n, "bbr_dirty_entry") ? reinterpret_cast<uint64_t>(&DirtyEntry) : reinterpret_cast<uint64_t>(&NotExpected);
        std::memcpy(lib + r[i].offset, &to, 8);
    }
    munmap(const_cast<uint8_t*>(f), size);
    return true;
}
static uint64_t dirty_index(uint64_t vaddr) {   // units are numbered in order; the check itself names its byte
    const auto* c = reinterpret_cast<const uint32_t*>(lib + unit[vaddr]);
    for (uint64_t i = 0; i < 170000; ++i)
        if (bbaot::ParseCheck(c, reinterpret_cast<uint64_t>(lib + dirty_at + i)).entry) return i;
    return ~0ull;
}
extern "C" int guest_cpu_wrap(uintptr_t address, GuestWrap fn) { (void)address; (void)fn; return 0; }

static uint64_t Call(uint64_t vaddr, uint64_t a, uint64_t b = 0, uint64_t c = 0) {
    uint64_t* sp = reinterpret_cast<uint64_t*>(stack_memory + sizeof stack_memory - 4096) - 1;
    *sp = 0x123456;   // the return address
    state.gregs[4] = reinterpret_cast<uint64_t>(sp);
    state.gregs[5] = 0;
    state.gregs[7] = a; state.gregs[6] = b; state.gregs[2] = c;
    reinterpret_cast<void (*)(GuestState*)>(lib + unit[vaddr])(&state);
    assert(state.gregs[4] == reinterpret_cast<uint64_t>(sp + 1));
    return state.gregs[0];
}
static uint64_t control;
static uint64_t Alloc(uint64_t size, uint64_t align = 16) { return Call(0xfe85d0, control, align, size); }
static void Free(uint64_t p) { Call(0xfe87b0, control, p); }

static double Churn(unsigned rounds, bool fill) {
    std::mt19937 random(7);
    std::vector<std::pair<uint64_t, uint64_t>> held;
    const auto t = std::chrono::steady_clock::now();
    for (unsigned i = 0; i < rounds; ++i) {
        if (held.size() < 200 || (held.size() < 3000 && random() % 2)) {
            const uint64_t size = 8 + random() % (random() % 8 ? 300 : 20000);
            const uint64_t p = Alloc(size, 16u << random() % 4);
            if (!p) continue;
            if (fill) std::memset(reinterpret_cast<void*>(p), int(random()), size);
            held.push_back({p, size});
        } else {
            const size_t k = random() % held.size();
            Free(held[k].first);
            held[k] = held.back();
            held.pop_back();
        }
    }
    const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t).count() / rounds;
    for (auto& h : held) Free(h.first);
    return ns;
}

static void TwinTest() {
    // A free block's link written over zeroed memory while a GPU write of floats was pending; then the GPU's bytes arrive.
    uint8_t twin[16] = {}, guest[16] = {}, gpu[16];
    const uint64_t link = 0x10fe5b36f0;
    const uint32_t floats[4] = {0x3f800000, 0x40930f55, 0x3f000000, 0x3f000000};
    std::memcpy(guest, &link, 8);
    std::memcpy(gpu, floats, 16);
    VideoCore::ForEachRunAgainstTwin(guest, twin, sizeof guest, [&](size_t at, size_t end, VideoCore::TwinRun run) { if (run == VideoCore::TwinRun::Unchanged) std::memcpy(guest + at, gpu + at, end - at); });
    uint64_t got;
    std::memcpy(&got, guest, 8);
    std::printf("twins: the link becomes %#llx\n", (unsigned long long)got);
    assert(got == 0x40930f10fe5b36f0);
}

int main(int argc, char** argv) {
    TwinTest();
    if (argc < 2 || !LoadUnits(argv[1])) { std::puts("no translated library: the check itself is not tested"); return 0; }
    static uint8_t* pool = static_cast<uint8_t*>(mmap(nullptr, 64 << 20, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0));
    control = Call(0xfe81d0, reinterpret_cast<uint64_t>(pool), 32 << 20);
    assert(control);
    const double plain = Churn(300000, false);
    setenv("BB_HEAP_CHECK", "1", 1);
    runtime_heap_check_test_start();
    for (auto [vaddr, fn] : {std::pair<uint64_t, GuestWrap>{0xfe84a0, runtime_heap_check_allocated}, {0xfe87b0, runtime_heap_check_freed}}) {
        const uint64_t i = dirty_index(vaddr);
        assert(i != ~0ull);
        wrapped.push_back({vaddr, fn, bbaot::ParseCheck(reinterpret_cast<const uint32_t*>(lib + unit[vaddr]), reinterpret_cast<uint64_t>(lib + dirty_at + i))});
        lib[dirty_at + i] = 1;
    }
    // Units that save registers before their check must be refused, not entered wrongly.
    assert(!bbaot::ParseCheck(reinterpret_cast<const uint32_t*>(lib + unit[0xfe85d0]), reinterpret_cast<uint64_t>(lib + dirty_at + dirty_index(0xfe84a0) + 1)).entry);
    const double checked = Churn(300000, false);
    Churn(300000, true);
    std::printf("an allocation or release: %.0f ns, checked %.0f ns\n", plain, checked);
    assert(runtime_heap_check_reports() == 0);

    // The heap made anew at the same place, smaller: no false report.
    control = Call(0xfe81d0, reinterpret_cast<uint64_t>(pool), 16 << 20);
    Churn(100000, true);
    assert(runtime_heap_check_reports() == 0);

    // The crash: a free block's link loses its zero bytes to a write of ours, which the check was told of. The next calls name it.
    std::vector<uint64_t> p;
    for (int i = 0; i < 64; ++i) p.push_back(Alloc(256));
    for (int i = 0; i < 64; i += 4) Free(p[i]);
    uint64_t block = p[20] - 16;   // or the gap before it (from the alignment) that it was joined with
    if (*reinterpret_cast<uint64_t*>(block + 8) & 2) block = *reinterpret_cast<uint64_t*>(block);
    const uint64_t victim = block + 16 + 5;   // the upper bytes of its next link
    static const uint8_t floats[3] = {0x0f, 0x93, 0x40};
    runtime_own_write(victim, 3, floats, "test download");
    std::memcpy(reinterpret_cast<void*>(victim), floats, 3);
    for (int i = 0; i < 200 && !runtime_heap_check_reports(); ++i) { const uint64_t q = Alloc(100000); if (!runtime_heap_check_reports()) Free(q); }
    assert(runtime_heap_check_reports() == 1);
    runtime_heap_check_fault(0x40930f0000000000 | (block + 16));

    // Released twice, in a second heap (the first one is not looked at any more).
    control = Call(0xfe81d0, reinterpret_cast<uint64_t>(pool) + (32 << 20), 8 << 20);
    const uint64_t a = Alloc(64), b = Alloc(64);
    Free(a);
    const unsigned before = runtime_heap_check_reports();
    uint64_t keep[4] = {}, gpr[16] = {};
    gpr[7] = control; gpr[6] = a;
    runtime_heap_check_freed(gpr, 0, keep);   // the look only: the function itself would break the heap
    assert(runtime_heap_check_reports() == before + 1);
    (void)b;
    std::puts("heap check test passed");
}

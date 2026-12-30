// SPDX-License-Identifier: GPL-3.0-or-later
// The physics' job lists (src/runtime_physx_lists.c, docs/mt/locks.md) with the game's own translated functions, on an Apple Silicon Mac:
// several threads put entries into lists and take them out again. Not one may be lost or come twice.
//   test_physx_lists <libmtaot.so> <the program of 1.09, an ELF file> [plain]    plain: without the fix, to see what it is for
#include "cpu/guest_cpu_wrap.h"
#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <map>
#include <string>
#include <sys/mman.h>
#include <thread>
#include <unistd.h>
#include <vector>
extern "C" {
#include "src/guest_cpu.h"
#include "src/runtime_title.h"
void runtime_physx_lists_start(void);
}

// ---- the library: its code and what it calls, at the same distances (as in test_heap_check.cpp)
struct Sym { uint32_t name; uint8_t info, other; uint16_t shndx; uint64_t value, size; };
struct Rela { uint64_t offset; uint32_t type, sym; int64_t addend; };
struct Shdr { uint32_t name, type; uint64_t flags, addr, offset, size; uint32_t link, info; uint64_t align, entsize; };
static uint8_t* lib;                       // where the library's address 0 is
static std::map<uint64_t, uint64_t> unit;  // guest offset -> library address
static uint64_t dirty_at, base_at;
static std::map<uint64_t, uint64_t> number;   // guest offset -> the unit's place in bbr_units[], and its byte's in bbr_dirty[]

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
static void NotExpected() { std::puts("a call out of the game's code that the test does not serve"); std::abort(); }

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
    uint64_t top = 0, units_at = 0;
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
        if (!std::strcmp(n, "bbr_units")) units_at = sym[i].value;
        if (!std::strcmp(n, "bbr_image_base")) base_at = sym[i].value;
        for (const char* u : {"131d500", "131d540", "131d580"})
            if (!std::strcmp(n + 4, u)) unit[std::strtoull(u, nullptr, 16)] = sym[i].value;
    }
    assert(unit.size() == 3 && dirty_at && base_at);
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
    code(text->addr, plt->addr + plt->size);
    const char* dstr = reinterpret_cast<const char*>(f + sh[dynsym->link].offset);
    const auto* dsym = reinterpret_cast<const Sym*>(f + dynsym->offset);
    const auto* r = reinterpret_cast<const Rela*>(f + rela->offset);
    for (uint64_t i = 0; i < rela->size / sizeof(Rela); ++i) {
        const char* n = dstr + dsym[r[i].sym].name;
        const uint64_t to = !std::strcmp(n, "bbr_dirty_entry") ? reinterpret_cast<uint64_t>(&DirtyEntry) : reinterpret_cast<uint64_t>(&NotExpected);
        std::memcpy(lib + r[i].offset, &to, 8);
    }
    // bbr_units[]: guest offset and code, sorted. The offsets stand in the file.
    const Shdr* data = nullptr;
    for (unsigned i = 0; i < shnum; ++i) if (sh[i].addr && units_at >= sh[i].addr && units_at < sh[i].addr + sh[i].size) data = &sh[i];
    assert(units_at && data);
    const auto* u = reinterpret_cast<const uint64_t*>(f + data->offset + (units_at - data->addr));
    for (uint64_t i = 0; number.size() < unit.size() && (!i || u[2 * i] > u[2 * i - 2]); ++i) if (unit.count(u[2 * i])) number[u[2 * i]] = i;
    assert(number.size() == unit.size());
    munmap(const_cast<uint8_t*>(f), size);
    return true;
}

// ---- the game's image
static constexpr size_t kImage = 0x3000000;
static uint8_t* image;
static bool LoadImage(const char* path) {
    const int fd = open(path, O_RDONLY);
    if (fd < 0) return false;
    image = static_cast<uint8_t*>(mmap(nullptr, kImage, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0));
    assert(image != MAP_FAILED);
    uint8_t head[64];
    assert(pread(fd, head, 64, 0) == 64);
    uint64_t at; std::memcpy(&at, head + 32, 8);
    uint16_t n; std::memcpy(&n, head + 56, 2);
    for (unsigned i = 0; i < n; ++i) {
        struct { uint32_t type, flags; uint64_t offset, vaddr, paddr, filesz, memsz, align; } p;
        assert(pread(fd, &p, sizeof p, at + i * sizeof p) == sizeof p);
        if ((p.type == 1 || p.type == 0x61000010) && p.vaddr + p.filesz <= kImage)
            assert(pread(fd, image + p.vaddr, p.filesz, p.offset) == ssize_t(p.filesz));
    }
    close(fd);
    return true;
}

// ---- what the runtime gives
static TitleProfile title;
extern "C" const TitleProfile* runtime_title(void) { return &title; }
extern "C" void runtime_title_text_range(uintptr_t* lo, uintptr_t* hi) { *lo = reinterpret_cast<uintptr_t>(image); *hi = *lo + kImage; }
extern "C" int guest_cpu_wrap(uintptr_t address, GuestWrap fn) {
    const uint64_t vaddr = address - reinterpret_cast<uintptr_t>(image);
    uint8_t* const flag = lib + dirty_at + number.at(vaddr);
    const auto past = bbaot::ParseCheck(reinterpret_cast<const uint32_t*>(lib + unit.at(vaddr)), reinterpret_cast<uint64_t>(flag));
    if (!past.entry) return 0;
    wrapped.push_back({vaddr, fn, past});
    *flag = 1;
    return 1;
}

struct Entry { Entry* next; uint64_t value; };
struct alignas(64) List { Entry* head; uint32_t lock; };
enum { THREADS = 6, LISTS = 2, EACH = 64 };
static List list[LISTS];
static std::atomic<bool> stop, broken;

struct Guest {
    GuestState state {};
    std::vector<uint8_t> stack = std::vector<uint8_t>(1 << 14);
    uint64_t Call(uint64_t vaddr, void* a, void* b = nullptr) {
        uint64_t* sp = reinterpret_cast<uint64_t*>((reinterpret_cast<uintptr_t>(stack.data() + stack.size()) & ~uintptr_t(15)) - 4096) - 1;
        *sp = 0x123456;
        state.gregs[4] = reinterpret_cast<uint64_t>(sp);
        state.gregs[7] = reinterpret_cast<uint64_t>(a);
        state.gregs[6] = reinterpret_cast<uint64_t>(b);
        reinterpret_cast<void (*)(GuestState*)>(lib + unit.at(vaddr))(&state);
        assert(state.gregs[4] == reinterpret_cast<uint64_t>(sp + 1));
        return state.gregs[0];
    }
    void Put(List& l, Entry* e) { Call(0x131d500, &l, e); }
    Entry* Take(List& l) { return reinterpret_cast<Entry*>(Call(0x131d540, &l)); }
    Entry* TakeAll(List& l) { return reinterpret_cast<Entry*>(Call(0x131d580, &l)); }
};

int main(int argc, char** argv) {
    if (argc < 3 || !LoadUnits(argv[1]) || !LoadImage(argv[2])) { std::puts("no translated library or program here: not tested"); return 0; }
    std::memcpy(lib + base_at, &image, 8);
    const bool plain = argc > 3 && !std::strcmp(argv[3], "plain");
    title.key = "metaphor";
    if (!plain) {
        image[0x131d500] ^= 1;               // another program: left alone
        runtime_physx_lists_start();
        assert(wrapped.empty());
        image[0x131d500] ^= 1;
        runtime_physx_lists_start();
        assert(wrapped.size() == 3);
    }
    {   // one thread: first in, last out; all at once; nothing left
        Guest g; Entry e[3] = {{nullptr, 1}, {nullptr, 2}, {nullptr, 3}};
        for (Entry& x : e) g.Put(list[0], &x);
        assert(g.Take(list[0]) == &e[2] && g.TakeAll(list[0]) == &e[1] && e[1].next == &e[0] && !e[0].next && !g.Take(list[0]) && !list[0].lock);
    }
    // An entry's value says who holds it: 0 in a list, else a thread. Two holders, or an entry missing at the end, is the game's fault.
    std::vector<Entry> entries(THREADS * EACH);
    std::vector<std::atomic<int>> holder(entries.size());
    std::atomic<uint64_t> rounds {0};
    std::vector<std::thread> threads;
    const auto held = [&](Entry* e) -> std::atomic<int>* {
        const auto i = size_t(e - entries.data());
        return reinterpret_cast<uintptr_t>(e) >= reinterpret_cast<uintptr_t>(entries.data()) && i < entries.size() ? &holder[i] : nullptr;
    };
    for (int t = 0; t < THREADS; ++t) threads.emplace_back([&, t] {
        Guest g;
        std::vector<Entry*> mine;
        for (int i = 0; i < EACH; ++i) { mine.push_back(&entries[t * EACH + i]); holder[t * EACH + i] = t + 1; }
        uint64_t n = 0;
        for (unsigned seed = t + 1; !stop && !broken; ++n) {
            seed = seed * 1664525 + 1013904223;
            List& l = list[seed >> 20 & (LISTS - 1)];
            if ((seed >> 24 & 1) && !mine.empty()) {
                Entry* e = mine.back(); mine.pop_back();
                *held(e) = 0;
                g.Put(l, e);
            } else {
                const bool all = (seed >> 25 & 63) == 0;
                Entry* e = all ? g.TakeAll(l) : g.Take(l);
                for (size_t k = 0; e; ++k) {
                    Entry* next = all ? e->next : nullptr;
                    auto* h = held(e);
                    int none = 0;
                    if (!h || k > entries.size() || !h->compare_exchange_strong(none, t + 1)) { broken = true; break; }
                    mine.push_back(e);
                    e = next;
                }
            }
        }
        rounds += n;
    });
    const auto from = std::chrono::steady_clock::now();
    while (!broken && std::chrono::steady_clock::now() - from < std::chrono::milliseconds(plain ? 20000 : 4000)) usleep(2000);
    const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - from).count();
    stop = true;
    for (auto& t : threads) t.join();
    size_t left = 0, out = 0;
    if (!broken) {
        for (List& l : list) for (Entry* e = l.head; e && left <= entries.size(); e = e->next) ++left;
        for (auto& h : holder) out += h != 0;
    }
    const bool good = !broken && left + out == entries.size();
    std::printf("%s: %llu calls by %d threads in %.1f s: %s\n", plain ? "as translated" : "with the fix", (unsigned long long)rounds, THREADS, s,
                good ? "nothing lost" : broken ? "an entry came twice" : "entries are lost");
    if (plain) return 0;
    assert(good);
    std::puts("physx lists: pass");
}

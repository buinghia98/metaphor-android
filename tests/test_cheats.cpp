// SPDX-License-Identifier: GPL-3.0-or-later
// The cheats (src/runtime_cheats.c) with the game's own translated functions, on an Apple Silicon Mac: the thread, its file, the wrapped
// function that gives EXP, money. The game's tables are not there: no levels, only the sums.
//   test_cheats <libmtaot.so> <the program of 1.09, an ELF file>
#include "cpu/guest_cpu_wrap.h"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <functional>
#include <map>
#include <string>
#include <sys/mman.h>
#include <unistd.h>
#include <vector>
extern "C" {
#include "src/guest_cpu.h"
#include "src/runtime_title.h"
void runtime_cheats_start(void);
}

// ---- the library: its code and what it calls, at the same distances (as in test_heap_check.cpp)
struct Sym { uint32_t name; uint8_t info, other; uint16_t shndx; uint64_t value, size; };
struct Rela { uint64_t offset; uint32_t type, sym; int64_t addend; };
struct Shdr { uint32_t name, type; uint64_t flags, addr, offset, size; uint32_t link, info; uint64_t align, entsize; };
static uint8_t* lib;                       // where the library's address 0 is
static std::map<uint64_t, uint64_t> unit;  // guest offset -> library address
static uint64_t dirty_at, base_at;
static std::map<uint64_t, uint64_t> number;   // guest offset -> the unit's place in bbr_units[], and its byte's in bbr_dirty[]
static GuestState state;
static uint8_t stack_memory[1 << 16] __attribute__((aligned(16)));

struct Wrapped { uint64_t vaddr; GuestWrap fn; uint64_t index; };
static std::vector<Wrapped> wrapped;
static void DirtyEntry(GuestState* s, uint64_t vaddr) {   // as bbr_dirty_entry
    for (const Wrapped& w : wrapped) {
        if (w.vaddr != vaddr) continue;
        uint64_t keep[4] = {};
        w.fn(s->gregs, 0, keep);
        bbaot::RunWithByteClear(lib + dirty_at + w.index, reinterpret_cast<void (*)(GuestState*)>(lib + unit[vaddr]), s);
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
        for (const char* u : {"462c80", "425200", "432300"})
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
static uint64_t canary = 0x1122334455667788;
static uint64_t table[32];   // a list with nothing in it
template <class T> static T& At(uint64_t offset) { return *reinterpret_cast<T*>(image + offset); }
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
    At<uint64_t*>(0x256a3a0) = &canary;
    table[0x48 / 8] = reinterpret_cast<uint64_t>(&table[20]);
    table[0x60 / 8] = reinterpret_cast<uint64_t>(&table[24]);
    table[26] = table[0x48 / 8];
    At<uint64_t*>(0x2b44740) = table;
    return true;
}

// ---- what the runtime gives the cheats
static TitleProfile title;
static unsigned wraps;
extern "C" const TitleProfile* runtime_title(void) { return &title; }
extern "C" void runtime_title_text_range(uintptr_t* lo, uintptr_t* hi) { *lo = reinterpret_cast<uintptr_t>(image); *hi = *lo + kImage; }
extern "C" int guest_cpu_wrap_rare(uintptr_t address, GuestWrap fn) {
    const uint64_t vaddr = address - reinterpret_cast<uintptr_t>(image), i = number.at(vaddr);
    wrapped.push_back({vaddr, fn, i});
    __atomic_store_n(&lib[dirty_at + i], uint8_t(1), __ATOMIC_RELEASE);
    __atomic_add_fetch(&wraps, 1, __ATOMIC_RELEASE);
    return 1;
}

static void Call(uint64_t vaddr, uint64_t a, uint64_t b = 0, uint64_t c = 0) {
    uint64_t* sp = reinterpret_cast<uint64_t*>(stack_memory + sizeof stack_memory - 4096) - 1;
    *sp = 0x123456;
    state.gregs[4] = reinterpret_cast<uint64_t>(sp);
    state.gregs[7] = a; state.gregs[6] = b; state.gregs[2] = c;
    reinterpret_cast<void (*)(GuestState*)>(lib + unit[vaddr])(&state);
    assert(state.gregs[4] == reinterpret_cast<uint64_t>(sp + 1));
}
static uint32_t& Exp(unsigned member) { return At<uint32_t>(0x29e98d8 + 0x228 + 0x16a8 * member + 0x24); }
static uint32_t Earned(uint32_t amount, uint32_t set) { const uint32_t was = Exp(1); Call(0x462c80, 1, amount, set); return Exp(1) - was; }

static std::string file;
static void Write(const std::string& text) {
    const std::string part = file + ".part";
    std::FILE* f = std::fopen(part.c_str(), "w");
    assert(f && std::fputs(text.c_str(), f) >= 0 && !std::fclose(f) && !std::rename(part.c_str(), file.c_str()));
}
static bool Comes(const std::function<bool()>& what) {
    for (int i = 0; i < 300; ++i) { if (what()) return true; usleep(10000); }
    return false;
}

int main(int argc, char** argv) {
    if (argc < 3 || !LoadUnits(argv[1]) || !LoadImage(argv[2])) { std::puts("no translated library or program here: not tested"); return 0; }
    std::memcpy(lib + base_at, &image, 8);
    title.key = "metaphor";
    file = std::string(getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp") + "/game-cheats." + std::to_string(getpid());
    Write("exp=1\narchetype_exp=1\nmoney=0\nmag=0\nend=1\n");
    setenv("BB_GAME_CHEATS_FILE", file.c_str(), 1);
    uint32_t& money = At<uint32_t>(0x2a0c530); uint32_t& mag = At<uint32_t>(0x2a0ccd4);
    money = 120; mag = 7;
    At<uint16_t>(0x29e98d8 + 0x228 + 0x16a8 + 4) = 2;   // a kind whose numbers need none of the game's tables
    assert(Earned(100, 0) == 100);
    runtime_cheats_start();
    usleep(400000);
    assert(!wraps && money == 120 && mag == 7 && Earned(100, 0) == 100);   // nothing on: nothing touched

    Write("exp=20\narchetype_exp=20\nmoney=1\nmag=0\nend=1\n");
    assert(Comes([&] { return money == 9999999 && __atomic_load_n(&wraps, __ATOMIC_ACQUIRE) == 2 && Earned(100, 0) == 2000; }));
    assert(Earned(100, 1) == 100);          // a member put to a level: as the game wants it
    assert(Earned(0, 0) == 0);
    assert(Earned(600000, 0) == 9999999);   // never past the limit
    assert(mag == 7);
    Call(0x432300, uint32_t(-5000));        // spent: it comes back
    assert(money == 9999999 || money == 9994999);
    assert(Comes([&] { return money == 9999999; }));

    // Archetypes: from a battle's end only. The arguments as the function gets them.
    const auto archetype = std::find_if(wrapped.begin(), wrapped.end(), [](const Wrapped& w) { return w.vaddr == 0x425200; });
    assert(archetype != wrapped.end());
    uint64_t back = reinterpret_cast<uint64_t>(image) + 0xddd504, gpr[16] = {}, keep[4] = {};
    gpr[4] = reinterpret_cast<uint64_t>(&back); gpr[2] = 30; gpr[6] = 77; gpr[7] = 1;
    archetype->fn(gpr, 0, keep);
    assert(gpr[2] == 600 && gpr[6] == 77 && gpr[7] == 1);
    archetype->fn(gpr, 1, keep);
    assert(gpr[2] == 600);
    back = reinterpret_cast<uint64_t>(image) + 0x435cfd; gpr[2] = 30;
    archetype->fn(gpr, 0, keep);
    assert(gpr[2] == 30);

    Write("exp=5\nmoney=0\n");              // not whole: as before
    usleep(400000);
    assert(Earned(10, 0) == 200);
    Write("exp=9000\narchetype_exp=x\nmoney=0\nmag=1\nend=1\n");   // no such value: off
    assert(Comes([&] { return mag == 9999999 && Earned(10, 0) == 10; }));
    money = 50; usleep(400000);
    assert(money == 50);
    unlink(file.c_str());
    std::puts("cheats test passed");
}

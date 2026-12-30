// SPDX-License-Identifier: GPL-2.0-or-later
// Fibers on the real engine (cpu/guest_cpu_aot.cpp), its real host-call path (cpu/host_call_arm64.S) and src/runtime_fiber.c, on an AArch64
// host. The "translated units" are written by hand here: they use the guest state and guest stack as lowered code does (arguments in
// registers and stack slots, a pushed return address, bbr_dispatch, the rip check) and keep values in host locals across the calls.
// tests/run_fiber_test.sh.
#include "../cpu/guest_cpu_aot.cpp"
#include <cinttypes>
extern "C" uintptr_t runtime_fiber_resolve(const char* name);

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); _exit(1); } } while (0)

// ---- platform services (cpu/guest_cpu_native.cpp is Linux only) ----
namespace {
constexpr uintptr_t StubBase = 0x7000000000ull;
void* stub_table[64];
size_t stubs_used;
}
namespace bbnative {
void Init() {}
unsigned TscShift() { return 0; }
uint64_t Tsc() { return 0; }
void SetPausedTicks(const volatile uint64_t*) {}
uint64_t TscFrequency() { return 1; }
void Cpuid(uint64_t, uint64_t, uint32_t out[4]) { out[0] = out[1] = out[2] = out[3] = 0; }
uint64_t Xgetbv(uint64_t) { return 0; }
bool HandleUnalignedAtomic(void*) { return false; }
void InitStubs(void* (*)(size_t, int)) {}
uintptr_t HostFunction(void* fn) { stub_table[stubs_used] = fn; return StubBase + 16 * stubs_used++; }
void* const* Stubs(uintptr_t* base, size_t* bytes) { *base = StubBase; *bytes = sizeof(stub_table) / sizeof(*stub_table) * 16; return stub_table; }
uint64_t Sentinel() { return 0x7fff00000000ull; }
uintptr_t HostPc(const void*) { return 0; }
uintptr_t HostSp(const void*) { return 0; }
}  // namespace bbnative
extern "C" {
void* runtime_low_map(size_t size, int prot) { void* p = mmap(nullptr, size, prot, MAP_PRIVATE | MAP_ANON, -1, 0); return p == MAP_FAILED ? nullptr : p; }
void runtime_low_protect(uintptr_t, size_t, int) {}
struct RuntimeExport { const char* name; void* function; };
uintptr_t runtime_lookup(const RuntimeExport* t, size_t n, const char* name) {
    for (size_t i = 0; i < n; ++i) if (!std::strcmp(t[i].name, name)) return uintptr_t(t[i].function);
    return 0;
}
}

// ---- the program ----
namespace {
uint64_t Init, Finalize, Run, Switch, Return, Self, Tcb;   // guest addresses of the imports
constexpr uint64_t MainAt = 0x100, FiberAt = 0x200, ImageSize = 0x1000;
constexpr unsigned Fibers = 200, Threads = 6, Calls = 20000, Context = 4096;
struct Guest {   // the guest's memory
    alignas(8) unsigned char fiber[256];
    alignas(16) unsigned char context[Context];
    char name[8];
    uint64_t self_out, value;
};
Guest* guest;
std::atomic<uint64_t> hops {0}, migrations {0}, runs {0};
uint64_t A(const void* p) { return uint64_t(uintptr_t(p)); }

// A call instruction of a lowered unit.
uint64_t Call(GuestState* s, uint64_t target, std::initializer_list<uint64_t> args) {
    static constexpr unsigned regs[6] = {RDI, RSI, RDX, RCX, R8, R9};
    const uint64_t* a = args.begin();
    const size_t n = args.size();
    const uint64_t rsp = s->gregs[RSP];
    for (size_t i = n; i-- > 6;) { s->gregs[RSP] -= 8; *reinterpret_cast<uint64_t*>(s->gregs[RSP]) = a[i]; }
    for (size_t i = 0; i < n && i < 6; ++i) s->gregs[regs[i]] = a[i];
    const uint64_t ret = E.base + 0x10;
    s->gregs[RSP] -= 8;
    *reinterpret_cast<uint64_t*>(s->gregs[RSP]) = ret;
    bbr_dispatch(s, target);
    CHECK(s->rip == ret);
    s->gregs[RSP] = rsp;
    return s->gregs[RAX];
}

[[gnu::noinline]] uint64_t ThreadPointer() { return uint64_t(uintptr_t(pthread_self())); }

// entry(arg_on_initialize, arg_on_run)
void FiberUnit(GuestState* s) {
    const uint64_t index = s->gregs[RDI];
    Guest& me = guest[index];
    CHECK(s->gregs[RSI] == index + 7);
    CHECK(s->gregs[RSP] - (A(me.context) + Context - 8) == 0);
    s->gregs[RBX] = index * 3;   // a callee-saved register of this fiber's state
    uint64_t random = index * 2654435761u, last = 0, step = 0;   // host locals: on this fiber's host stack
    for (;;) {
        random = random * 6364136223846793005ull + 1442695040888963407ull;
        ++step;
        if (last && last != ThreadPointer()) migrations++;
        last = ThreadPointer();
        CHECK(s->gs_cached == Tcb + last);   // the thread's TCB, whichever thread
        CHECK(Call(s, Self, {A(&me.self_out)}) == 0 && me.self_out == A(me.fiber));
        if (random >> 62) {
            const uint64_t other = (random >> 20) % Fibers;
            const uint64_t r = uint32_t(Call(s, Switch, {A(guest[other].fiber), other + 7, A(&me.value)}));
            if (r == 0) { CHECK(me.value == index + 7); hops++; }
            else CHECK(r == 0x80590006u);
        } else {
            CHECK(Call(s, Return, {index, A(&me.value)}) == 0 && me.value == index + 7);
        }
        CHECK(s->gregs[RBX] == index * 3);
    }
}

// run_some(thread number)
void MainUnit(GuestState* s) {
    uint64_t random = s->gregs[RDI] * 977 + 13;
    const uint64_t tcb = s->gs_cached;
    uint64_t out = 0;
    for (unsigned i = 0; i < Calls; ++i) {
        random = random * 6364136223846793005ull + 1442695040888963407ull;
        const uint64_t index = (random >> 33) % Fibers;
        const uint64_t r = uint32_t(Call(s, Run, {A(guest[index].fiber), index + 7, A(&out)}));
        if (r == 0) { CHECK(out < Fibers); runs++; }
        else CHECK(r == 0x80590006u);
        CHECK(s->gs_cached == tcb);
    }
    s->gregs[RAX] = 1234;
    s->rip = *reinterpret_cast<const uint64_t*>(s->gregs[RSP]);   // ret
    s->gregs[RSP] += 8;
}

// init_all(): _sceFiberInitializeImpl has eight arguments, two of them on the guest stack
void SetupUnit(GuestState* s) {
    for (uint64_t i = 0; i < Fibers; ++i) {
        std::strcpy(guest[i].name, "f");
        CHECK(Call(s, Init, {A(guest[i].fiber), A(guest[i].name), E.base + FiberAt, i, A(guest[i].context), Context, 0, 0x4500000}) == 0);
    }
    s->rip = *reinterpret_cast<const uint64_t*>(s->gregs[RSP]);
    s->gregs[RSP] += 8;
}
}  // namespace

int main() {
    static unsigned char* image = static_cast<unsigned char*>(runtime_low_map(0x10000, PROT_READ | PROT_WRITE));
    static const UnitEntry units[] = {{MainAt, MainUnit}, {FiberAt, FiberUnit}, {0x300, SetupUnit}};
    static uint64_t hashes[3];
    static const uint8_t extra[3] = {};
    E.low_map = runtime_low_map;
    E.units = units; E.count = 3; E.extra = extra; E.text_end = 0x400;
    E.base = A(image); E.size = ImageSize;
    for (unsigned i = 0; i < 3; ++i) hashes[i] = Fnv(image + units[i].vaddr, (i < 2 ? units[i + 1].vaddr : E.text_end) - units[i].vaddr);
    E.hashes = hashes;
    CHECK(BuildTable());
    E.on = true;
    E.ranges.emplace_back(E.base, E.size);
    E.stub_fns = bbnative::Stubs(&E.stub_base, &E.stub_bytes);

    auto import = [](const char* name) { const uintptr_t fn = runtime_fiber_resolve(name); CHECK(fn); return uint64_t(guest_cpu_host_function(reinterpret_cast<void*>(fn))); };
    Init = import("_sceFiberInitializeImpl"); Finalize = import("sceFiberFinalize"); Run = import("sceFiberRun");
    Switch = import("sceFiberSwitch"); Return = import("sceFiberReturnToThread"); Self = import("sceFiberGetSelf");
    Tcb = 0x1000000000ull;
    guest = static_cast<Guest*>(runtime_low_map(sizeof(Guest) * Fibers, PROT_READ | PROT_WRITE));

    guest_cpu_call(E.base + 0x300, 0, nullptr);
    std::vector<std::thread> threads;
    for (uint64_t i = 0; i < Threads; ++i)
        threads.emplace_back([i] {
            guest_cpu_set_gs(reinterpret_cast<void*>(Tcb + ThreadPointer()));
            CHECK(guest_cpu_call(E.base + MainAt, 1, &i) == 1234);
            guest_cpu_thread_end();
        });
    for (auto& t : threads) t.join();
    std::printf("fiber engine test: ok (%" PRIu64 " runs, %" PRIu64 " switches fiber to fiber, %" PRIu64 " migrations)\n", runs.load(), hops.load(), migrations.load());
    CHECK(migrations.load() > 1000);
    return 0;
}

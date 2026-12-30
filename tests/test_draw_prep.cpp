// SPDX-License-Identifier: GPL-3.0-or-later
// The real draw preparation (vk_draw_prep.cpp, its scanner and workers) with a game thread that submits and a command
// thread that decodes, while draw_prep and submit_reuse are switched over and over (docs/mt/cpu-power.md): a prepared draw
// that passes the renderer's own check has to be what the command thread's registers give, after every gap too, and the
// workers have to come back after one.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <random>

#include "video_core/amdgpu/liverpool.h"
#include "video_core/amdgpu/pm4_cmds.h"
#include "video_core/renderer_vulkan/vk_draw_prep.h"

extern "C" std::uint64_t runtime_disabled_optimizations, runtime_experiment_bits;
std::uint64_t runtime_disabled_optimizations, runtime_experiment_bits;
void assert_fail_impl() { std::printf("an ASSERT failed\n"); std::abort(); }
void unreachable_impl() { std::printf("unreachable\n"); std::abort(); }
namespace Common { void SetCurrentThreadName(const char*) {} }

#define CHECK(x) do { if (!(x)) { std::printf("line %d: %s\n", __LINE__, #x); std::abort(); } } while (0)

using namespace AmdGpu;
constexpr u32 Used = 512; ///< registers the packets of this test write

/// One packet: register, value. The checksum runs over them as the real one does.
void Liverpool::ApplyGraphicsRegisterPacket(Regs& regs, const PM4Header* header, u64& checksum, RegDirty* dirty) {
    if (header->type3.opcode != PM4ItOpcode::SetContextReg) return;
    const u32* words = &header->raw;
    regs.reg_array[words[1]] = words[2];
    checksum = (checksum ^ (u64(words[1]) << 32 | words[2])) * 0xFF51AFD7ED558CCDull;
    checksum ^= checksum >> 29;
    if (dirty) dirty->Mark(words[1], 1);
}
static u64 Sum(const Regs& regs) {
    u64 h = 1;
    for (u32 i = 0; i < Used; ++i) h = (h ^ regs.reg_array[i]) * 0x9E3779B97F4A7C15ull, h ^= h >> 31;
    return h;
}
/// The "pipeline" is a number over all registers.
bool Vulkan::PipelineCache::PrepareGraphicsPipeline(PipelineSelection& sel) {
    sel.graphics_key.stage_hashes[0] = Sum(*sel.regs);
    return true;
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    alignas(64) static char cache[sizeof(Vulkan::PipelineCache)]; // never touched: the only call is the one above
    auto* const prep = new Vulkan::DrawPreparation(*reinterpret_cast<Vulkan::PipelineCache*>(cache));

    struct Work {
        u64 seq;
        std::shared_ptr<BbBlocks::Array<u32>> copy;
        bool prepared;
    };
    std::mutex lock;
    std::condition_variable cv;
    std::deque<Work> queue;
    bool end = false;
    unsigned long used = 0, draws = 0, used_after_gap = 0, gaps = 0;
    std::thread command([&] {
        auto regs = std::make_unique<Regs>();
        std::memset(regs->reg_array.data(), 0, sizeof(u32) * Regs::NumRegs);
        u64 checksum = 0;
        bool before = true;
        while (true) {
            Work w;
            {
                std::unique_lock lk{lock};
                cv.wait(lk, [&] { return end || queue.size() > 6; });
                if (queue.empty()) return;
                w = std::move(queue.front());
                queue.pop_front();
                cv.notify_all();
            }
            prep->BeginSubmission(w.seq, *regs, checksum);
            if (w.prepared && !before) ++gaps;
            before = w.prepared;
            const u32* at = w.copy->data();
            for (const u32* const last = at + w.copy->size(); at < last;) {
                const auto* header = reinterpret_cast<const PM4Header*>(at);
                Liverpool::ApplyGraphicsRegisterPacket(*regs, header, checksum);
                if (header->type3.opcode == PM4ItOpcode::DrawIndexAuto) {
                    ++draws;
                    const auto* draw = prep->NextDraw();
                    CHECK(w.prepared || !draw);
                    if (draw && draw->state.load(std::memory_order_acquire) == Vulkan::PreparedDraw::Ready &&
                        draw->reg_checksum == checksum) {
                        CHECK(draw->key.stage_hashes[0] == Sum(*regs));
                        CHECK(draw->num_stages == 0 && !draw->vertex.valid);
                        ++used;
                        if (gaps) ++used_after_gap;
                    }
                }
                at += header->type3.NumWords() + 1;
            }
            prep->EndSubmission();
        }
    });

    std::mt19937 random{11};
    for (u64 seq = 0; seq < 30000; ++seq) {
        if (random() % 200 == 0) BbPower::draw_prep = !BbPower::draw_prep;
        if (random() % 100 == 0) BbPower::submit_reuse = !BbPower::submit_reuse;
        std::vector<u32> words;
        for (u32 n = random() % 60; n; --n) {
            if (random() % 3) {
                words.insert(words.end(), {PM4Type3Header{PM4ItOpcode::SetContextReg, 1}.raw, u32(random() % Used), u32(random())});
            } else {
                words.insert(words.end(), {PM4Type3Header{PM4ItOpcode::DrawIndexAuto, 1}.raw, 3, 0});
            }
        }
        // As Liverpool::SubmitGfx: a copy that lives until it is decoded, and the workers' part of it.
        const bool reuse = BbPower::submit_reuse;
        auto copy = std::make_shared<BbBlocks::Array<u32>>(words.size(), reuse);
        if (!words.empty()) std::memcpy(copy->data(), words.data(), words.size() * 4);
        auto part = prep->Build({copy->data(), copy->size()}, copy->Reused() ? copy : nullptr);
        std::unique_lock lk{lock};
        const bool prepared = part != nullptr;
        prep->Enqueue(seq, std::move(part));
        queue.push_back({seq, std::move(copy), prepared});
        cv.notify_all();
        cv.wait(lk, [&] { return queue.size() < 20; });
    }
    {
        std::scoped_lock lk{lock};
        end = true;
        cv.notify_all();
    }
    command.join();
    delete prep;
    std::printf("%lu draws, %lu prepared in time, %lu gaps, %lu prepared after the first gap\n", draws, used, gaps, used_after_gap);
    CHECK(gaps > 50 && used_after_gap * 10 > draws);
    std::printf("PASS\n");
}

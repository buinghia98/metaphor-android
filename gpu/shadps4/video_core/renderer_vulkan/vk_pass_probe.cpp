// SPDX-License-Identifier: GPL-2.0-or-later

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string_view>

#include "bbport_live.h"
#include "shader_recompiler/frontend/fetch_shader.h"
#include "shader_recompiler/info.h"
#include "video_core/renderer_vulkan/vk_pass_probe.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"

namespace Vulkan::PassProbe {
namespace {

constexpr std::array<std::string_view, 8> Names{"off",  "stats",     "scissor", "discard",
                                                "nofs", "onetarget", "tiny",    "compact"};

Mode Parse(std::string_view text) {
    while (!text.empty() && (text.back() == '\n' || text.back() == ' ' || text.back() == '\r')) {
        text.remove_suffix(1);
    }
    for (u32 i = 0; i < Names.size(); ++i) {
        if (text == Names[i]) return Mode(i);
    }
    return Mode::Off;
}

struct Sums {
    u64 draws, indices, less, greater, equal, other_func, depth_write, stencil, stencil_writes,
        discard, shader_depth, blend, partial, vertex_indices, attributes, fetched, strides;
    std::array<u64, 5> triangles;      // <4, <16, <64, more pixels each, unknown
} sums{};

void Report(Mode mode) {
    static auto last = std::chrono::steady_clock::now();
    static Mode seen = Mode::Off;
    const auto now = std::chrono::steady_clock::now();
    // A change of mode starts a new count.
    if (mode != seen) {
        std::printf("PassProbe: %s\n", Names[u32(mode)].data());
        seen = mode;
        sums = {};
        last = now;
        return;
    }
    if (now - last < std::chrono::seconds(5) || !sums.draws) return;
    last = now;
    const double draws = double(sums.draws), n = double(std::max<u64>(sums.vertex_indices, 1));
    const auto of = [&](u64 value) { return 100.0 * value / draws; };
    std::printf("PassProbe %s: %llu G-buffer draws, %% of them: depth less %.0f greater %.0f "
                "equal %.0f other %.0f, depth write %.0f, stencil test %.0f (writing %.0f), "
                "discard %.0f, shader depth %.0f, blend %.0f, a target not written %.0f\n",
                Names[u32(mode)].data(), (unsigned long long)sums.draws, of(sums.less),
                of(sums.greater), of(sums.equal), of(sums.other_func), of(sums.depth_write),
                of(sums.stencil), of(sums.stencil_writes), of(sums.discard),
                of(sums.shader_depth), of(sums.blend), of(sums.partial));
    u64 tris = 0;
    for (const u64 t : sums.triangles) tris += t;
    const double total = double(std::max<u64>(tris, 1));
    std::printf("PassProbe vertices (by indices): %.1f attributes, %.1f bytes fetched, %.1f bytes "
                "of stride; triangles by box pixels a front face: under 4 %.0f%%, 4-16 %.0f%%, "
                "16-64 %.0f%%, 64 and more %.0f%%, no box %.0f%%\n",
                sums.attributes / n, sums.fetched / n, sums.strides / n,
                100.0 * sums.triangles[0] / total, 100.0 * sums.triangles[1] / total,
                100.0 * sums.triangles[2] / total, 100.0 * sums.triangles[3] / total,
                100.0 * sums.triangles[4] / total);
    sums = {};
}

} // namespace

bool Enabled() {
    static const bool on = std::getenv("BB_PASS_PROBE") || std::getenv("BB_PASS_PROBE_FILE");
    // Live (graphics.state probe): without the shaderless pipelines, so `nofs` does nothing then.
    return on || BbLive::probe.load(std::memory_order_relaxed) > 0;
}

Mode Current() {
    if (!Enabled()) return Mode::Off;
    if (const int live = BbLive::probe.load(std::memory_order_relaxed); live >= 0) return Mode(live);
    static const char* const file = std::getenv("BB_PASS_PROBE_FILE");
    static Mode mode = [] {
        const char* env = std::getenv("BB_PASS_PROBE");
        return env ? Parse(env) : Mode::Off;
    }();
    static auto next = std::chrono::steady_clock::time_point{};
    if (file) {
        if (const auto now = std::chrono::steady_clock::now(); now >= next) {
            next = now + std::chrono::seconds(1);
            if (FILE* in = std::fopen(file, "r")) {
                char text[32]{};
                const size_t length = std::fread(text, 1, sizeof(text) - 1, in);
                std::fclose(in);
                mode = Parse({text, length});
            }
        }
    }
    return mode;
}

void Apply(DynamicState& state, bool color_masks_dynamic) {
    switch (Current()) {
    case Mode::Compact: // (its triangles are of no shape: without their pixels, to compare with scissor)
    case Mode::Scissor: {
        Scissors scissors = state.scissors;
        for (auto& scissor : scissors) scissor.extent = vk::Extent2D{1, 1};
        state.SetScissors(scissors);
        break;
    }
    case Mode::Discard:
        state.SetRasterizerDiscardEnabled(true);
        break;
    case Mode::OneTarget: {
        if (!color_masks_dynamic) {
            static bool told = false;
            if (!told) std::printf("PassProbe onetarget: no dynamic write masks, nothing done\n");
            told = true;
            break;
        }
        ColorWriteMasks masks = state.color_write_masks;
        for (size_t i = 1; i < masks.size(); ++i) masks[i] = {};
        state.SetColorWriteMasks(masks);
        break;
    }
    default:
        break;
    }
}

void Draw(const DrawFacts& facts) {
    const Mode mode = Current();
    Report(mode);
    const DynamicState& state = *facts.dynamic;
    ++sums.draws;
    sums.indices += facts.indices;
    if (state.depth_test_enabled) {
        using Compare = vk::CompareOp;
        const auto func = state.depth_compare_op;
        sums.less += func == Compare::eLess || func == Compare::eLessOrEqual;
        sums.greater += func == Compare::eGreater || func == Compare::eGreaterOrEqual;
        sums.equal += func == Compare::eEqual;
        sums.other_func += func == Compare::eAlways || func == Compare::eNever ||
                           func == Compare::eNotEqual;
        sums.depth_write += state.depth_write_enabled;
    }
    if (state.stencil_test_enabled) {
        ++sums.stencil;
        sums.stencil_writes += state.stencil_front_write_mask &&
                               state.stencil_front_ops.pass_op != vk::StencilOp::eKeep;
    }
    sums.discard += facts.ps && !facts.ps->covers_pixels;
    sums.shader_depth += facts.ps && facts.ps->stores.GetAny(Shader::IR::Attribute::Depth);
    sums.blend += facts.blend;
    sums.partial += facts.written_targets < facts.targets;
    if (!facts.fetch || !facts.vs) return;
    const u64 weight = u64(facts.indices) * facts.instances;
    u32 fetched = 0, strides = 0;
    std::array<std::pair<u64, u32>, 16> buffers{};
    u32 count = 0;
    for (const auto& attribute : facts.fetch->attributes) {
        const auto sharp = attribute.GetSharp(*facts.vs);
        fetched += AmdGpu::NumBitsPerBlock(sharp.GetDataFmt()) / 8;
        const u64 base = sharp.base_address;
        const u32 stride = sharp.GetStride();
        bool shared = false; // interleaved: one stride for both
        for (u32 i = 0; i < count; ++i) {
            const auto [other, size] = buffers[i];
            shared |= size == stride && (base > other ? base - other : other - base) < stride;
        }
        if (!shared && count < buffers.size()) {
            buffers[count++] = {base, stride};
            strides += stride;
        }
    }
    sums.vertex_indices += weight;
    sums.attributes += weight * facts.fetch->attributes.size();
    sums.fetched += weight * fetched;
    sums.strides += weight * strides;
}

void Box(float pixels, u32 triangles) {
    // Half of a closed mesh faces the camera; the box is larger than what it covers, so the
    // small shares are lower bounds.
    const float each = pixels / std::max(1u, triangles / 2);
    const size_t at = pixels < 0 ? 4 : each < 4 ? 0 : each < 16 ? 1 : each < 64 ? 2 : 3;
    sums.triangles[at] += triangles;
}

} // namespace Vulkan::PassProbe

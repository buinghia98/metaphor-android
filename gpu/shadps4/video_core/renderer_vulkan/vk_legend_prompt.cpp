// SPDX-License-Identifier: GPL-2.0-or-later
// bbport BB_BUTTON_LEGEND: the button at the speech bubble, drawn as the chosen pad's
// (bb_legend_prompt.h, docs/mt/legend.md).
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "core/memory.h"
#include "video_core/buffer_cache/bb_gpu_bytes.h"
#include "video_core/buffer_cache/buffer_cache.h"
#include "video_core/renderer_vulkan/vk_constant_ring.h"
#include "video_core/renderer_vulkan/vk_graphics_pipeline.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_rasterizer.h"
#include "video_core/texture_cache/bb_button_legend.h"

namespace Vulkan {

using BbLegend::PromptTally;

namespace {
PromptTally tally; // (the recording thread's)

/// Guest memory as it is, with what is noted of GPU writes there (`marked`): a mark does not refuse it, for what is read
/// is only used where it is the game's button to the byte (its prints), or its colour. A mark says little here: it
/// stands for a whole 4 KiB page (Rasterizer::ReadGuestWords) or for bytes up to 256 away (GpuWroteBytes), and the
/// game loads this small effect again and again, close to buffers the GPU writes. Refused, a part alone stayed the
/// game's: seen on the tablet for both kinds of mark, never one over the mesh itself.
bool ReadPromptWords(Core::MemoryManager& memory, VideoCore::BufferCache& buffer_cache, VAddr address, u32* out,
                     u32 number, PromptTally::What& marked) {
    constexpr u64 Margin = BbGpuBytes::Margin;
    const u64 size = u64(number) * 4;
    if (!address || !memory.IsValidGpuMapping(address, 0) || memory.ClampRangeSize(address, size) != size) {
        return false;
    }
    if (buffer_cache.IsRegionGpuModified(address, size)) {
        // (GpuWroteBytes asks with a margin on both sides: of the inner part, for these very bytes.)
        const auto what = !buffer_cache.GpuWroteBytes(address, size) ? PromptTally::Page
                          : size > 2 * Margin && !buffer_cache.GpuWroteBytes(address + Margin, size - 2 * Margin)
                              ? PromptTally::Near
                              : PromptTally::Over;
        marked = PromptTally::Worse(marked, what);
        const auto rule = BbLegend::CurrentPromptRule();
        if (rule == BbLegend::PromptRule::Pages ||
            (rule == BbLegend::PromptRule::Bytes && what != PromptTally::Page)) {
            return false;
        }
    }
    std::memcpy(out, reinterpret_cast<const void*>(address), size);
    return true;
}

/// Every 5 s with draws of the button: with BB_BUTTON_LEGEND_LOG=1 always, else only when a part was left as the
/// game's, at most 20 lines.
void Report() {
    static const bool log = std::getenv("BB_BUTTON_LEGEND_LOG") != nullptr;
    static auto next = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    static int lines = 0;
    const auto now = std::chrono::steady_clock::now();
    if (now < next) {
        return;
    }
    next = now + std::chrono::seconds(5);
    if (log || (tally.Left() && lines < 20)) {
        ++lines;
        for (int part = 0; part < 2; ++part) {
            const auto& n = tally.parts[part];
            static constexpr const char* rules[] = {"", " (by bytes)", " (by pages)"};
            std::printf("Button legend: prompt %s: %u replaced (marked as the GPU's: page %u, near %u, over %u), "
                        "left: %u not readable, %u other corners; %u without its colour%s\n",
                        part ? "disk" : "sign", n[PromptTally::Replaced], n[PromptTally::Page], n[PromptTally::Near],
                        n[PromptTally::Over], n[PromptTally::Unread], n[PromptTally::Other], n[PromptTally::Colour],
                        rules[size_t(BbLegend::CurrentPromptRule())]);
        }
    }
    tally = {};
}
} // namespace

// The draw's vertex and index binds and the constants its pixel shader reads are pointed at copies
// in the stream buffer; the game's memory stays as it is, so PlayStation shows the game's own mesh
// with the next picture. The count of indices stays too.
bool Rasterizer::LegendPrompt(const GraphicsPipeline* pipeline, u32 index_offset, u32 base_vertex) {
    const BbLegend::PromptSet* set = BbLegend::CurrentPrompt(BbLegend::Current());
    const auto& regs = Regs();
    if (!set || regs.primitive_type != AmdGpu::PrimitiveType::TriangleList) {
        return false;
    }
    auto marked = PromptTally::Replaced;
    const auto read = [&](VAddr address, u32* out, u32 number) {
        return ReadPromptWords(*memory, buffer_cache, address, out, number, marked);
    };
    Report();
    const bool wide = regs.index_buffer_type.index_type != AmdGpu::IndexType::Index16;
    const u32 count = regs.num_indices, words = wide ? count : count / 2;
    std::vector<u32> indices(words);
    if (!read(regs.index_base_address.Address<VAddr>() + u64(index_offset) * (wide ? 4 : 2),
              indices.data(), words)) {
        tally.Note(PromptTally::PartOf(count), PromptTally::Unread); // (perhaps another mesh)
        return false;
    }
    const int part = BbLegend::FindPrompt(indices.data(), count, wide);
    if (part < 0) {
        return false;
    }
    const auto& kind = BbLegend::PromptKinds[part];
    const auto& mesh = set->parts[part];
    static std::array<u32, 2> told{};
    const auto tell = [&](u32 what, const char* text, u32 number) {
        if (!(told[part] & what)) {
            told[part] |= what;
            std::printf("Button legend: prompt part %d: %s (%u)\n", part, text, number);
        }
    };

    // The stream with the positions, by what is in it.
    const auto& vs = pipeline->GetStage(Shader::SwStage::Vertex);
    const auto& fetch = pipeline->GetFetchShader();
    auto& binds = vertex_binds;
    if (!fetch || fetch->attributes.size() != binds.num_buffers) {
        tell(1, "no vertex streams known, left as it is", binds.num_buffers);
        tally.Note(part, PromptTally::Other);
        return false;
    }
    // (V#s as GraphicsPipeline::GetVertexInputs takes them.)
    const auto stream = [&](u32 i) {
        return packet_vsharps.size() == binds.num_buffers ? packet_vsharps[i]
                                                          : fetch->attributes[i].GetSharp(vs);
    };
    std::vector<u32> vertices;
    AmdGpu::Buffer position{};
    u32 stride = 0;
    bool unread = false;
    for (u32 i = 0; i < binds.num_buffers && !stride; ++i) {
        const auto format = binds.attributes[i].format;
        position = stream(i);
        const u32 step = position.GetStride();
        if ((format != vk::Format::eR32G32B32Sfloat && format != vk::Format::eR32G32B32A32Sfloat) ||
            step < 12 || step > 64 || step % 4 != 0) {
            continue;
        }
        vertices.resize(kind.vertices * step / 4);
        if (!read(position.base_address + u64(base_vertex) * step, vertices.data(),
                  u32(vertices.size()))) {
            unread = true;
            continue;
        }
        if (BbLegend::PromptPointPrint(reinterpret_cast<const u8*>(vertices.data()), kind.vertices,
                                       step) == kind.point_print) {
            stride = step;
        }
    }
    if (!stride || base_vertex > 0xFFFF) {
        tell(unread ? 8 : 1,
             unread ? "its corners cannot be read, left as it is; stride"
                    : "its corners are not as in the file, left as it is; stride",
             position.GetStride());
        tally.Note(part, unread ? PromptTally::Unread : PromptTally::Other);
        return false;
    }
    // What the shader adds to an index stays: the copy begins that many vertices later.
    auto& memory_stream = buffer_cache.GetStreamBuffer();
    const u64 lead = u64(base_vertex) * stride, size = vertices.size() * 4;
    const auto [corners, corners_at] = memory_stream.Map(lead + size, 16);
    if (!corners) {
        return false;
    }
    BbLegend::WritePromptVertices(mesh, kind, reinterpret_cast<const u8*>(vertices.data()), stride,
                                  0, corners + lead);
    memory_stream.Commit();
    std::vector<u16> list(count);
    BbLegend::WritePromptIndices(mesh, count, list.data());
    const u64 list_at = memory_stream.Copy(list.data(), size_t(count) * 2, 4);
    for (u32 i = 0; i < binds.num_buffers; ++i) {
        // The mesh has positions alone; another stream keeps its own vertices (as many are there).
        if (stream(i).base_address == position.base_address) {
            binds.host_buffers[i] = memory_stream.Handle();
            binds.host_offsets[i] = corners_at;
            binds.host_sizes[i] = lead + size;
        }
    }
    index_bind = {memory_stream.Handle(), list_at, vk::IndexType::eUint16};
    tell(2, "drawn as the chosen pad's; stride", stride);
    tally.Note(part, PromptTally::Replaced);
    if (marked != PromptTally::Replaced) {
        tally.Note(part, marked);
    }
    if (part == 0 && !LegendPromptColour(pipeline, mesh.colour)) {
        tally.Note(part, PromptTally::Colour);
        tell(4, "its colour was not found in the constants, left as it is; shader buffers",
             u32(buffer_infos.size()));
    }
    return true;
}

// BindBuffers has set a descriptor for each buffer of each stage, in this order.
bool Rasterizer::LegendPromptColour(const GraphicsPipeline* pipeline,
                                    const std::array<float, 3>& colour) {
    u32 first = 0;
    for (const auto* stage : pipeline->GetStages()) {
        if (!stage) {
            continue;
        }
        if (stage->sw_stage != Shader::SwStage::Fragment) {
            first += u32(stage->buffers.size());
            continue;
        }
        for (u32 i = 0; i < stage->buffers.size(); ++i) {
            const auto& desc = stage->buffers[i];
            if (desc.IsSpecial() || desc.is_written) {
                continue;
            }
            std::array<u32, 256> words;
            auto marked = PromptTally::Replaced;
            u32 size = 0;
            if (const RingBinding* ring = num_ring_stages ? FindRingBinding(*stage, i) : nullptr) {
                size = ring->size;
                if (size >= 16 && size <= sizeof(words)) {
                    std::memcpy(words.data(), constant_ring->Data(ring->offset), size);
                }
            } else {
                const auto sharp = desc.GetSharp(*stage);
                size = sharp.GetSize();
                if (size >= 16 && size <= sizeof(words) && size % 4 == 0 &&
                    !ReadPromptWords(*memory, buffer_cache, sharp.base_address, words.data(), size / 4,
                                     marked)) {
                    continue;
                }
            }
            if (size < 16 || size > sizeof(words) || size % 4 != 0 ||
                !BbLegend::ChangePromptColour(colour, reinterpret_cast<float*>(words.data()))) {
                continue;
            }
            auto& memory_stream = buffer_cache.GetStreamBuffer();
            const u64 at = memory_stream.Copy(
                words.data(), size,
                std::max<u64>(instance.StorageMinAlignment(), instance.UniformMinAlignment()));
            auto& info = buffer_infos[first + i];
            info.buffer = memory_stream.Handle();
            info.offset = at;
            info.range = size;
            push_data.AddOffset(first + i, 0);
            return true;
        }
        return false;
    }
    return false;
}

} // namespace Vulkan

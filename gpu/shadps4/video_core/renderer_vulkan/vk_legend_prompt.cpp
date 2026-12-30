// SPDX-License-Identifier: GPL-2.0-or-later
// bbport BB_BUTTON_LEGEND: the button at the speech bubble, drawn as the chosen pad's
// (bb_legend_prompt.h, docs/mt/legend.md).
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>

#include "video_core/renderer_vulkan/vk_constant_ring.h"
#include "video_core/renderer_vulkan/vk_graphics_pipeline.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_rasterizer.h"
#include "video_core/texture_cache/bb_button_legend.h"

namespace Vulkan {

// The draw's vertex and index binds and the constants its pixel shader reads are pointed at copies
// in the stream buffer; the game's memory stays as it is, so PlayStation shows the game's own mesh
// with the next picture. The count of indices stays too.
bool Rasterizer::LegendPrompt(const GraphicsPipeline* pipeline, u32 index_offset, u32 base_vertex) {
    const BbLegend::PromptSet* set = BbLegend::CurrentPrompt(BbLegend::Current());
    const auto& regs = Regs();
    if (!set || regs.primitive_type != AmdGpu::PrimitiveType::TriangleList) {
        return false;
    }
    const bool wide = regs.index_buffer_type.index_type != AmdGpu::IndexType::Index16;
    const u32 count = regs.num_indices, words = wide ? count : count / 2;
    std::vector<u32> indices(words);
    if (!ReadGuestWords(this,
                        regs.index_base_address.Address<VAddr>() + u64(index_offset) * (wide ? 4 : 2),
                        indices.data(), words)) {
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
    for (u32 i = 0; i < binds.num_buffers && !stride; ++i) {
        const auto format = binds.attributes[i].format;
        position = stream(i);
        const u32 step = position.GetStride();
        if ((format != vk::Format::eR32G32B32Sfloat && format != vk::Format::eR32G32B32A32Sfloat) ||
            step < 12 || step > 64 || step % 4 != 0) {
            continue;
        }
        vertices.resize(kind.vertices * step / 4);
        if (ReadGuestWords(this, position.base_address + u64(base_vertex) * step, vertices.data(),
                           u32(vertices.size())) &&
            BbLegend::PromptPointPrint(reinterpret_cast<const u8*>(vertices.data()), kind.vertices,
                                       step) == kind.point_print) {
            stride = step;
        }
    }
    if (!stride || base_vertex > 0xFFFF) {
        tell(1, "its corners are not as in the file, left as it is; stride", position.GetStride());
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
    if (part == 0 && !LegendPromptColour(pipeline, mesh.colour)) {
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
                    !ReadGuestWords(this, sharp.base_address, words.data(), size / 4)) {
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

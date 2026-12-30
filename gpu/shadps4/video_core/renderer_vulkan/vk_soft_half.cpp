// SPDX-License-Identifier: GPL-2.0-or-later

#include "video_core/renderer_vulkan/vk_soft_half.h"
#include "video_core/renderer_vulkan/vk_soft_half_live.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "bbport_title.h"
#include "bbport_toggles.h"
#include "shader_recompiler/info.h"
#include "video_core/amdgpu/liverpool.h"
#include "video_core/host_shaders/fs_tri_vert.h"
#include "video_core/host_shaders/soft_depth_frag.h"
#include "video_core/host_shaders/soft_up_frag.h"
#include "video_core/renderer_vulkan/vk_gpu_profiler.h"
#include "video_core/renderer_vulkan/vk_graphics_pipeline.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_shader_util.h"
#include "video_core/texture_cache/texture_cache.h"

namespace Vulkan {

namespace {
constexpr auto ColorFormat = vk::Format::eR16G16B16A16Sfloat;
constexpr u32 MostElements = 30000;

float EnvFloat(const char* name, float fallback) {
    const char* value = std::getenv(name);
    return value && *value ? std::strtof(value, nullptr) : fallback;
}

void Barrier(vk::CommandBuffer cmdbuf, vk::Image image, vk::ImageAspectFlags aspect,
             vk::ImageLayout from, vk::ImageLayout to) {
    const vk::ImageMemoryBarrier2 barrier{
        .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
        .srcAccessMask = vk::AccessFlagBits2::eMemoryWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
        .dstAccessMask = vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite,
        .oldLayout = from,
        .newLayout = to,
        .image = image,
        .subresourceRange = {aspect, 0, 1, 0, 1},
    };
    cmdbuf.pipelineBarrier2({.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &barrier});
}

constexpr auto DepthStencil = vk::ImageAspectFlagBits::eDepth | vk::ImageAspectFlagBits::eStencil;

vk::UniquePipeline FullScreen(vk::Device device, vk::ShaderModule vertex, vk::ShaderModule fragment,
                              vk::PipelineLayout layout, u32 factor, vk::Format depth, bool vertex_input_dynamic) {
    const vk::SpecializationMapEntry entry{0, 0, sizeof(u32)};
    const vk::SpecializationInfo special{1, &entry, sizeof(u32), &factor};
    const std::array<vk::PipelineShaderStageCreateInfo, 2> stages{{
        {.stage = vk::ShaderStageFlagBits::eVertex, .module = vertex, .pName = "main"},
        {.stage = vk::ShaderStageFlagBits::eFragment, .module = fragment, .pName = "main",
         .pSpecializationInfo = &special},
    }};
    const bool writes_depth = depth != vk::Format::eUndefined;
    const vk::PipelineRenderingCreateInfo rendering{
        .colorAttachmentCount = 1,
        .pColorAttachmentFormats = &ColorFormat,
        .depthAttachmentFormat = depth,
    };
    // The blend-up: C + A * picture, and the picture's alpha times A.
    const vk::PipelineColorBlendAttachmentState blend{
        .blendEnable = !writes_depth,
        .srcColorBlendFactor = vk::BlendFactor::eOne,
        .dstColorBlendFactor = vk::BlendFactor::eSrcAlpha,
        .colorBlendOp = vk::BlendOp::eAdd,
        .srcAlphaBlendFactor = vk::BlendFactor::eZero,
        .dstAlphaBlendFactor = vk::BlendFactor::eSrcAlpha,
        .alphaBlendOp = vk::BlendOp::eAdd,
        .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                          vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA,
    };
    const vk::PipelineColorBlendStateCreateInfo blending{.attachmentCount = 1, .pAttachments = &blend};
    const vk::PipelineDepthStencilStateCreateInfo depth_state{
        .depthTestEnable = writes_depth,
        .depthWriteEnable = writes_depth,
        .depthCompareOp = vk::CompareOp::eAlways,
    };
    const vk::PipelineVertexInputStateCreateInfo vertex_input{};
    const vk::PipelineInputAssemblyStateCreateInfo assembly{
        .topology = vk::PrimitiveTopology::eTriangleList};
    const vk::PipelineViewportStateCreateInfo viewport{};
    const vk::PipelineRasterizationStateCreateInfo raster{.lineWidth = 1.0f};
    const vk::PipelineMultisampleStateCreateInfo multisample{};
    // Vertex input too, though nothing is fetched: a pipeline with its own would throw away the state the
    // draw that follows has already set.
    const std::array dynamic{vk::DynamicState::eViewportWithCount,
                             vk::DynamicState::eScissorWithCount,
                             vk::DynamicState::eVertexInputEXT};
    const vk::PipelineDynamicStateCreateInfo dynamic_info{
        .dynamicStateCount = vertex_input_dynamic ? 3u : 2u, .pDynamicStates = dynamic.data()};
    return Check<"create soft half pipeline">(device.createGraphicsPipelineUnique(
        {}, vk::GraphicsPipelineCreateInfo{
                .pNext = &rendering,
                .stageCount = 2,
                .pStages = stages.data(),
                .pVertexInputState = vertex_input_dynamic ? nullptr : &vertex_input,
                .pInputAssemblyState = &assembly,
                .pViewportState = &viewport,
                .pRasterizationState = &raster,
                .pMultisampleState = &multisample,
                .pDepthStencilState = &depth_state,
                .pColorBlendState = &blending,
                .pDynamicState = &dynamic_info,
                .layout = layout,
            }));
}
} // namespace

std::unique_ptr<SoftHalf> SoftHalf::Create(const Instance& instance, Scheduler& scheduler,
                                           VideoCore::TextureCache& texture_cache) {
    const char* env = std::getenv("BB_SOFT_HALF");
    const int value = env ? std::atoi(env) : 2; // on unless 0: seen on the Thor, also in motion
    // Off but switchable while the game runs (bbport_live.h): made all the same, and left unused.
    const char* live = std::getenv("BB_GRAPHICS_STATE_FILE");
    if (title_is_bloodborne() || (value <= 0 && !(live && *live))) {
        return nullptr;
    }
    if (value <= 0) {
        SoftHalfLive::on = 0;
    }
    return std::make_unique<SoftHalf>(instance, scheduler, texture_cache, value >= 4 ? 4u : 2u);
}

SoftHalf::SoftHalf(const Instance& instance_, Scheduler& scheduler_,
                   VideoCore::TextureCache& texture_cache_, u32 factor_)
    : instance{instance_}, scheduler{scheduler_}, texture_cache{texture_cache_}, factor{factor_},
      least_area{EnvFloat("BB_SOFT_HALF_AREA", 4.0f)}, start_area{EnvFloat("BB_SOFT_HALF_START", 0.5f)},
      least_triangle{EnvFloat("BB_SOFT_HALF_TRI", 4000.0f)} {
    std::printf("SoftHalf: on, 1/%u of the width; runs of %g screens or more, from a draw of %g screens, "
                "triangles of %g pixels\n",
                factor, least_area, start_area, least_triangle);
}

bool SoftHalf::Eligible(const Draw& draw, float& screens, SoftHalfMath::Box& where) {
    const auto& regs = draw.regs;
    const auto& key = draw.pipeline.GetGraphicsKey();
    if (!draw.plain || !draw.color || !draw.depth || key.mrt_mask != 1 || key.num_samples != 1) {
        return false;
    }
    const auto& color = texture_cache.GetImage(draw.color).info;
    if (color.pixel_format != ColorFormat || color.size.width < 1280) {
        return false;
    }
    if (!SoftHalfMath::BlendAllowed(regs.blend_control[0]) || regs.color_buffers[0].info.blend_bypass ||
        regs.color_target_mask.GetMask(0) != 0xf) {
        rejected[Blend] += bool(regs.blend_control[0].enable);
        return false;
    }
    using Compare = AmdGpu::CompareFunc;
    const auto& dc = regs.depth_control;
    if (!dc.depth_enable || dc.depth_write_enable || dc.stencil_enable || dc.depth_bounds_enable ||
        (dc.depth_func != Compare::Less && dc.depth_func != Compare::LessEqual)) {
        ++rejected[Depth];
        return false;
    }
    const auto& vs = draw.pipeline.GetStage(Shader::SwStage::Vertex);
    const auto* ps = draw.pipeline.GetStages()[u32(Shader::SwStage::Fragment)];
    if (!ps || ps->loads.GetAny(Shader::IR::Attribute::FragCoord) ||
        ps->stores.GetAny(Shader::IR::Attribute::Depth)) {
        ++rejected[Shader];
        return false;
    }
    const VAddr color_address = color.guest_address;
    for (const auto* stage : draw.pipeline.GetStages()) {
        if (!stage) {
            continue;
        }
        bool bad = stage != &vs && stage != ps;
        for (const auto& buffer : stage->buffers) {
            bad |= !buffer.IsSpecial() && buffer.is_written;
        }
        for (const auto& image : stage->images) {
            bad |= image.is_written || image.GetSharp(*stage).Address() == color_address;
        }
        if (bad) {
            ++rejected[Shader];
            return false;
        }
    }
    // The area, from the vertices themselves.
    const auto& fetch = draw.pipeline.GetFetchShader();
    if (!fetch || draw.instances != 1 || draw.elements < 3 || draw.elements > MostElements ||
        regs.primitive_type != AmdGpu::PrimitiveType::TriangleList || regs.enable_primitive_restart ||
        regs.IsClipDisabled()) {
        ++rejected[Position];
        return false;
    }
    boost::container::small_vector<BbVsPosition::Attribute, 16> attributes;
    for (const auto& attribute : fetch->attributes) {
        attributes.push_back({attribute.dest_vgpr, attribute.num_elements});
    }
    auto& program = programs[vs.pgm_hash];
    if (!program) {
        program = std::make_unique<std::vector<Shader::Gcn::GcnInst>>(
            BbVsPosition::Decode(reinterpret_cast<const u32*>(vs.ProgramBase())));
    }
    BbVsPosition::Result proof;
    if (BbVsPosition::PositionMatrix(*program, vs.UserData(), attributes, draw.read, draw.context,
                                     proof)) {
        ++rejected[Position];
        return false;
    }
    const AmdGpu::Buffer vertices = fetch->attributes[proof.attribute].GetSharp(vs);
    const auto format = vertices.GetDataFmt();
    if ((format != AmdGpu::DataFormat::Format32_32_32 &&
         format != AmdGpu::DataFormat::Format32_32_32_32) ||
        vertices.GetNumberFmt() != AmdGpu::NumberFormat::Float) {
        ++rejected[Position];
        return false;
    }
    const bool wide = regs.index_buffer_type.index_type != AmdGpu::IndexType::Index16;
    thread_local std::vector<u32> words;
    if (draw.index_address) {
        const u32 bytes = draw.elements * (wide ? 4 : 2);
        words.resize((bytes + 3) / 4);
        if (!draw.read(draw.context, draw.index_address, words.data(), u32(words.size()))) {
            ++rejected[Position];
            return false;
        }
    }
    // The indices first, then the vertices they name in one read.
    const auto index_of = [&](u32 e) -> u32 {
        if (!draw.index_address) {
            return e;
        }
        return wide ? words[e] : reinterpret_cast<const u16*>(words.data())[e];
    };
    const u32 corners = draw.elements - draw.elements % 3;
    u32 lowest = ~0u, highest = 0;
    for (u32 e = 0; e < corners; ++e) {
        lowest = std::min(lowest, index_of(e));
        highest = std::max(highest, index_of(e));
    }
    const u64 stride = vertices.GetStride();
    const u64 bytes = u64(highest - lowest) * stride + 12;
    if (stride % 4 || bytes > (4u << 20)) {
        ++rejected[Position];
        return false;
    }
    thread_local std::vector<u32> points;
    points.resize(bytes / 4);
    if (!draw.read(draw.context, vertices.base_address + (u64(lowest) + draw.first_vertex) * stride,
                   points.data(), u32(points.size()))) {
        ++rejected[Position];
        return false;
    }
    float area = 0;
    SoftHalfMath::Box ndc;
    std::array<SoftHalfMath::Clip, 3> corner;
    for (u32 e = 0; e < corners; ++e) {
        std::array<float, 3> p;
        std::memcpy(p.data(), points.data() + u64(index_of(e) - lowest) * (stride / 4), 12);
        auto& out = corner[e % 3];
        for (u32 row = 0; row < 4; ++row) {
            const auto& m = proof.matrix[row];
            out[row] = m[0] * p[0] + m[1] * p[1] + m[2] * p[2] + m[3];
        }
        if (e % 3 == 2) {
            area += SoftHalfMath::ViewArea(corner[0], corner[1], corner[2], ndc);
        }
    }
    const auto& vp = regs.viewports[0];
    const float pixels = area * std::fabs(vp.xscale * vp.yscale);
    screens = pixels / (float(color.size.width) * float(color.size.height));
    if (pixels < least_triangle * float(draw.elements / 3)) {
        ++rejected[Triangles];
        return false;
    }
    if (!ndc.Empty()) {
        where.Add(vp.xoffset + vp.xscale * ndc.x0, vp.yoffset + vp.yscale * ndc.y0);
        where.Add(vp.xoffset + vp.xscale * ndc.x1, vp.yoffset + vp.yscale * ndc.y1);
    }
    return true;
}

void SoftHalf::NewFrame() {
    below += gate.NewFrame(least_area);
    taken_run = false;
    ++frames;
    static auto last = std::chrono::steady_clock::now();
    const auto now = std::chrono::steady_clock::now();
    if (now - last < std::chrono::seconds(5)) {
        return;
    }
    last = now;
    const double f = double(frames);
    std::printf("SoftHalf, a frame: %.1f runs taken, %.1f draws at 1/%u, %.2f screens of samples (%.2f "
                "saved); runs under %g screens %.1f; draws not taken: small triangles %.0f, blend %.0f, "
                "depth or stencil %.0f, shader %.0f, position %.0f, pass %.0f\n",
                runs / f, draws / f, factor, screens_taken / f,
                screens_taken / f * (1.0 - 1.0 / (factor * factor)), least_area, below / f,
                rejected[Triangles] / f, rejected[Blend] / f, rejected[Depth] / f, rejected[Shader] / f,
                rejected[Position] / f, rejected[Pass] / f);
    std::fflush(stdout);
    frames = runs = draws = below = 0;
    screens_taken = 0;
    rejected = {};
}

bool SoftHalf::Decide(const Draw& draw) {
    if (const u64 now = BbStats::frame_number.load(std::memory_order_relaxed); now != frame) {
        Close();
        frame = now;
        NewFrame();
    }
    if (SoftHalfLive::on.load(std::memory_order_relaxed) == 0) {
        return false;
    }
    float screens = 0;
    SoftHalfMath::Box where;
    if (!Eligible(draw, screens, where)) {
        gate.End();
        taken_run = false;
        return false;
    }
    if (!gate.Open()) {
        if (screens < start_area) {
            return false;
        }
        taken_run = gate.Begin(least_area);
        runs += taken_run;
    }
    gate.Add(screens);
    if (!taken_run) {
        return false;
    }
    // Other targets than the running half pass has: that one is finished first.
    if (open && (draw.color.index != open_color || draw.depth.index != open_depth)) {
        Close();
    }
    next_color = draw.color;
    next_depth = draw.depth;
    ++draws;
    screens_taken += screens;
    pending_box = where;
    return true;
}

SoftHalf::Target& SoftHalf::Make(u32 width, u32 height, vk::Format format) {
    auto& made = targets[{width, height}];
    if (made.width) {
        return made;
    }
    const auto device = instance.GetDevice();
    const auto image = [&](VideoCore::UniqueImage& out, vk::Format image_format,
                           vk::ImageUsageFlags usage) {
        out = VideoCore::UniqueImage(device, instance.GetAllocator());
        out.Create({.imageType = vk::ImageType::e2D,
                    .format = image_format,
                    .extent = {width, height, 1},
                    .mipLevels = 1,
                    .arrayLayers = 1,
                    .samples = vk::SampleCountFlagBits::e1,
                    .tiling = vk::ImageTiling::eOptimal,
                    .usage = usage | vk::ImageUsageFlagBits::eSampled});
    };
    const auto view = [&](vk::Image of, vk::Format view_format, vk::ImageAspectFlags aspect) {
        return Check<"create soft half view">(device.createImageViewUnique(
            {.image = of,
             .viewType = vk::ImageViewType::e2D,
             .format = view_format,
             .subresourceRange = {aspect, 0, 1, 0, 1}}));
    };
    image(made.color, ColorFormat, vk::ImageUsageFlagBits::eColorAttachment);
    image(made.depth, format, vk::ImageUsageFlagBits::eDepthStencilAttachment);
    made.color_view = view(made.color.image, ColorFormat, vk::ImageAspectFlagBits::eColor);
    made.depth_view = view(made.depth.image, format, DepthStencil);
    made.depth_sample = view(made.depth.image, format, vk::ImageAspectFlagBits::eDepth);
    made.width = width;
    made.height = height;
    return made;
}

vk::ImageView SoftHalf::DepthSample(VideoCore::ImageId id) {
    auto& image = texture_cache.GetImage(id);
    auto& view = depth_samples[image.image_uid];
    if (!view) {
        view = Check<"create soft half depth view">(instance.GetDevice().createImageViewUnique(
            {.image = image.GetImage(),
             .viewType = vk::ImageViewType::e2D,
             .format = image.backing->image.image_ci.format,
             .subresourceRange = {vk::ImageAspectFlagBits::eDepth, 0, 1, 0, 1}}));
    }
    return *view;
}

void SoftHalf::CreatePipelines(vk::Format format) {
    const auto device = instance.GetDevice();
    const auto layouts = [&](u32 count, vk::UniqueDescriptorSetLayout& set,
                             vk::UniquePipelineLayout& pipeline) {
        std::array<vk::DescriptorSetLayoutBinding, 3> bindings;
        for (u32 i = 0; i < count; ++i) {
            bindings[i] = {.binding = i,
                           .descriptorType = vk::DescriptorType::eSampledImage,
                           .descriptorCount = 1,
                           .stageFlags = vk::ShaderStageFlagBits::eFragment};
        }
        set = Check<"create soft half set layout">(device.createDescriptorSetLayoutUnique({
            .flags = vk::DescriptorSetLayoutCreateFlagBits::ePushDescriptorKHR,
            .bindingCount = count,
            .pBindings = bindings.data(),
        }));
        pipeline = Check<"create soft half layout">(
            device.createPipelineLayoutUnique({.setLayoutCount = 1, .pSetLayouts = &*set}));
    };
    layouts(1, depth_layout, depth_pipeline_layout);
    layouts(3, up_layout, up_pipeline_layout);
    const auto vertex = CompileSPV(FS_TRI_VERT, device);
    const auto reduce = CompileSPV(SOFT_DEPTH_FRAG, device);
    const auto up = CompileSPV(SOFT_UP_FRAG, device);
    const bool input = instance.IsVertexInputDynamicState();
    depth_pipeline =
        FullScreen(device, vertex, reduce, *depth_pipeline_layout, factor, format, input);
    up_pipeline = FullScreen(device, vertex, up, *up_pipeline_layout, factor, vk::Format::eUndefined,
                             input);
    device.destroyShaderModule(vertex);
    device.destroyShaderModule(reduce);
    device.destroyShaderModule(up);
    depth_format = format;
}

bool SoftHalf::Prepare(const RenderState& full) {
    if (open) {
        box.Add(pending_box);
        return true;
    }
    const auto& color = full.color_attachments[0];
    const auto& depth = full.depth_stencil_attachment;
    if (full.num_color_attachments != 1 || full.num_layers != 1 || color.is_clear || !depth.has_depth ||
        depth.depth_clear || depth.stencil_clear) {
        ++rejected[Pass];
        return false;
    }
    auto& depth_image = texture_cache.GetImage(next_depth);
    const vk::Format format = depth_image.backing->image.image_ci.format;
    if (depth_image.info.size.width != full.width || depth_image.info.size.height != full.height ||
        (depth_format != vk::Format::eUndefined && format != depth_format)) {
        ++rejected[Pass];
        return false;
    }
    if (depth_format == vk::Format::eUndefined) {
        CreatePipelines(format);
    }
    full_color_view = color.image_view;
    full_color_layout = color.image_layout;
    full_depth_image = depth_image.GetImage();
    full_depth_layout = depth.image_layout;
    full_depth_sample = DepthSample(next_depth);
    full_width = full.width;
    full_height = full.height;
    open_color = next_color.index;
    open_depth = next_depth.index;
    box = pending_box;
    target = &Make((full.width + factor - 1) / factor, (full.height + factor - 1) / factor, format);

    half_state = full;
    half_state.width = static_cast<u16>(target->width);
    half_state.height = static_cast<u16>(target->height);
    half_state.color_attachments[0].image_view = *target->color_view;
    half_state.color_attachments[0].image_layout = vk::ImageLayout::eColorAttachmentOptimal;
    half_state.depth_stencil_attachment.image_view = *target->depth_view;
    half_state.depth_stencil_attachment.image_layout = vk::ImageLayout::eDepthStencilAttachmentOptimal;

    GpuStages stage{scheduler};
    scheduler.EndRendering();
    stage("soft half: depth");
    scheduler.Record([pipeline = *depth_pipeline, layout = *depth_pipeline_layout,
                      color = target->color.image, depth_to = target->depth.image,
                      color_view = *target->color_view, depth_view = *target->depth_view,
                      from = full_depth_image, from_layout = full_depth_layout,
                      sample = full_depth_sample, width = target->width,
                      height = target->height](vk::CommandBuffer cmdbuf) {
        using Layout = vk::ImageLayout;
        Barrier(cmdbuf, from, DepthStencil, from_layout, Layout::eShaderReadOnlyOptimal);
        Barrier(cmdbuf, color, vk::ImageAspectFlagBits::eColor, Layout::eUndefined,
                Layout::eColorAttachmentOptimal);
        Barrier(cmdbuf, depth_to, DepthStencil, Layout::eUndefined,
                Layout::eDepthStencilAttachmentOptimal);
        const vk::RenderingAttachmentInfo color_info{
            .imageView = color_view,
            .imageLayout = Layout::eColorAttachmentOptimal,
            .loadOp = vk::AttachmentLoadOp::eDontCare,
            .storeOp = vk::AttachmentStoreOp::eStore,
        };
        const vk::RenderingAttachmentInfo depth_info{
            .imageView = depth_view,
            .imageLayout = Layout::eDepthStencilAttachmentOptimal,
            .loadOp = vk::AttachmentLoadOp::eDontCare,
            .storeOp = vk::AttachmentStoreOp::eStore,
        };
        cmdbuf.beginRendering({.renderArea = {{0, 0}, {width, height}},
                               .layerCount = 1,
                               .colorAttachmentCount = 1,
                               .pColorAttachments = &color_info,
                               .pDepthAttachment = &depth_info});
        cmdbuf.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline);
        const vk::DescriptorImageInfo info{{}, sample, Layout::eShaderReadOnlyOptimal};
        cmdbuf.pushDescriptorSetKHR(vk::PipelineBindPoint::eGraphics, layout, 0,
                                    vk::WriteDescriptorSet{
                                        .dstBinding = 0,
                                        .descriptorCount = 1,
                                        .descriptorType = vk::DescriptorType::eSampledImage,
                                        .pImageInfo = &info,
                                    });
        cmdbuf.setViewportWithCount(
            vk::Viewport{0.0f, 0.0f, float(width), float(height), 0.0f, 1.0f});
        cmdbuf.setScissorWithCount(vk::Rect2D{{0, 0}, {width, height}});
        cmdbuf.draw(3, 1, 0, 0);
        cmdbuf.endRendering();
        Barrier(cmdbuf, from, DepthStencil, Layout::eShaderReadOnlyOptimal, from_layout);
        const vk::MemoryBarrier2 written{
            .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .srcAccessMask = vk::AccessFlagBits2::eMemoryWrite,
            .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .dstAccessMask = vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite,
        };
        cmdbuf.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &written});
    });
    scheduler.GetDynamicState().Invalidate();
    return true;
}

void SoftHalf::Close() {
    if (open) {
        scheduler.EndRendering(); // the pass end hook lays it over (Compose)
    }
}

void SoftHalf::Compose() {
    if (!open) {
        return;
    }
    open = false;
    // Two pixels and a block wider than the draws' own box.
    const float margin = float(2 * factor);
    const s32 x0 = s32(std::clamp(box.x0 - margin, 0.0f, float(full_width)));
    const s32 y0 = s32(std::clamp(box.y0 - margin, 0.0f, float(full_height)));
    const s32 x1 = s32(std::clamp(box.x1 + margin, 0.0f, float(full_width)));
    const s32 y1 = s32(std::clamp(box.y1 + margin, 0.0f, float(full_height)));
    if (x1 <= x0 || y1 <= y0) {
        return;
    }
    GpuStages stage{scheduler};
    stage("soft half: blend-up");
    scheduler.Record([pipeline = *up_pipeline, layout = *up_pipeline_layout,
                      color = target->color.image, depth_of = target->depth.image,
                      color_sample = *target->color_view, depth_sample = *target->depth_sample,
                      full = full_depth_image, full_layout = full_depth_layout,
                      full_sample = full_depth_sample, to = full_color_view,
                      to_layout = full_color_layout, width = full_width, height = full_height,
                      area = vk::Rect2D{{x0, y0}, {u32(x1 - x0), u32(y1 - y0)}}](
                         vk::CommandBuffer cmdbuf) {
        using Layout = vk::ImageLayout;
        // The full picture's earlier writes, too.
        const vk::MemoryBarrier2 before{
            .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .srcAccessMask = vk::AccessFlagBits2::eMemoryWrite,
            .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .dstAccessMask = vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite,
        };
        cmdbuf.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &before});
        Barrier(cmdbuf, color, vk::ImageAspectFlagBits::eColor, Layout::eColorAttachmentOptimal,
                Layout::eShaderReadOnlyOptimal);
        Barrier(cmdbuf, depth_of, DepthStencil, Layout::eDepthStencilAttachmentOptimal,
                Layout::eShaderReadOnlyOptimal);
        Barrier(cmdbuf, full, DepthStencil, full_layout, Layout::eShaderReadOnlyOptimal);
        const vk::RenderingAttachmentInfo color_info{
            .imageView = to,
            .imageLayout = to_layout,
            .loadOp = vk::AttachmentLoadOp::eLoad,
            .storeOp = vk::AttachmentStoreOp::eStore,
        };
        cmdbuf.beginRendering({.renderArea = {{0, 0}, {width, height}},
                               .layerCount = 1,
                               .colorAttachmentCount = 1,
                               .pColorAttachments = &color_info});
        cmdbuf.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline);
        const std::array<vk::DescriptorImageInfo, 3> infos{{
            {{}, color_sample, Layout::eShaderReadOnlyOptimal},
            {{}, depth_sample, Layout::eShaderReadOnlyOptimal},
            {{}, full_sample, Layout::eShaderReadOnlyOptimal},
        }};
        std::array<vk::WriteDescriptorSet, 3> writes;
        for (u32 i = 0; i < 3; ++i) {
            writes[i] = {.dstBinding = i,
                         .descriptorCount = 1,
                         .descriptorType = vk::DescriptorType::eSampledImage,
                         .pImageInfo = &infos[i]};
        }
        cmdbuf.pushDescriptorSetKHR(vk::PipelineBindPoint::eGraphics, layout, 0, writes);
        cmdbuf.setViewportWithCount(
            vk::Viewport{0.0f, 0.0f, float(width), float(height), 0.0f, 1.0f});
        cmdbuf.setScissorWithCount(area);
        cmdbuf.draw(3, 1, 0, 0);
        cmdbuf.endRendering();
        Barrier(cmdbuf, full, DepthStencil, Layout::eShaderReadOnlyOptimal, full_layout);
        const vk::MemoryBarrier2 written{
            .srcStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
            .srcAccessMask = vk::AccessFlagBits2::eColorAttachmentWrite,
            .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .dstAccessMask = vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite,
        };
        cmdbuf.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &written});
    });
    scheduler.GetDynamicState().Invalidate();
}

} // namespace Vulkan

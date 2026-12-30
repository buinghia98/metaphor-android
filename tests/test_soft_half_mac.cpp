// SPDX-License-Identifier: GPL-2.0-or-later
// BB_SOFT_HALF's two shaders (soft_depth.frag, soft_up.frag) on a real Vulkan device (MoltenVK on the Mac,
// offscreen): smooth soft layers behind and in front of a near figure, drawn at full size for reference and
// through the half- and quarter-size target with the game's blend state and the production blend-up.
// The figure must keep exactly its picture where smoke lies behind it, and the whole must stay close.
// Run: tests/run_soft_half_mac.sh
#undef NDEBUG
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <string>
#include <vector>
#include <vulkan/vulkan.h>

#define VK(x) do { const VkResult r = (x); if (r != VK_SUCCESS) { std::printf("%s: %d\n", #x, r); std::exit(1); } } while (0)

static VkDevice dev;
static VkPhysicalDevice phys;
static VkQueue queue;
static VkCommandPool pool;
static PFN_vkCmdPushDescriptorSetKHR push_set;
static PFN_vkCmdBeginRenderingKHR begin_rendering;
static PFN_vkCmdEndRenderingKHR end_rendering;

static uint32_t MemoryType(uint32_t bits, VkMemoryPropertyFlags flags) {
    VkPhysicalDeviceMemoryProperties p;
    vkGetPhysicalDeviceMemoryProperties(phys, &p);
    for (uint32_t i = 0; i < p.memoryTypeCount; ++i)
        if (bits >> i & 1 && (p.memoryTypes[i].propertyFlags & flags) == flags) return i;
    std::abort();
}
static void Submit(const std::function<void(VkCommandBuffer)>& record) {
    VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, pool,
                                   VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
    VkCommandBuffer cmd;
    VK(vkAllocateCommandBuffers(dev, &ai, &cmd));
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    VK(vkBeginCommandBuffer(cmd, &begin));
    record(cmd);
    VK(vkEndCommandBuffer(cmd));
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    VK(vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE));
    VK(vkQueueWaitIdle(queue));
    vkFreeCommandBuffers(dev, pool, 1, &cmd);
}
static void Barrier(VkCommandBuffer cmd) {
    VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_MEMORY_WRITE_BIT,
                      VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                         0, 1, &b, 0, nullptr, 0, nullptr);
}

struct Image {
    VkImage image;
    VkImageView view;
    uint32_t w, h;
};
static Image MakeImage(VkFormat format, uint32_t w, uint32_t h) {
    const bool depth = format == VK_FORMAT_D32_SFLOAT;
    Image img{{}, {}, w, h};
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = format;
    ci.extent = {w, h, 1};
    ci.mipLevels = ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
               (depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
    VK(vkCreateImage(dev, &ci, nullptr, &img.image));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(dev, img.image, &req);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, req.size,
                            MemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)};
    VkDeviceMemory memory;
    VK(vkAllocateMemory(dev, &ai, nullptr, &memory));
    vkBindImageMemory(dev, img.image, memory, 0);
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = img.image;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = format;
    vi.subresourceRange = {VkImageAspectFlags(depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT),
                           0, 1, 0, 1};
    VK(vkCreateImageView(dev, &vi, nullptr, &img.view));
    Submit([&](VkCommandBuffer cmd) {
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = img.image;
        b.subresourceRange = vi.subresourceRange;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                             VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    });
    return img;
}

static VkShaderModule Module(const std::string& path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    assert(f);
    std::vector<uint32_t> code(size_t(f.tellg()) / 4);
    f.seekg(0);
    f.read(reinterpret_cast<char*>(code.data()), code.size() * 4);
    VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0, code.size() * 4,
                                code.data()};
    VkShaderModule module;
    VK(vkCreateShaderModule(dev, &mi, nullptr, &module));
    return module;
}

struct Pipe {
    VkPipeline pipeline;
    VkPipelineLayout layout;
};
struct Blend {
    bool on = false;
    VkBlendFactor src{}, dst{}, src_a{}, dst_a{};
};
struct PipeDesc {
    VkShaderModule vert, frag;
    uint32_t sampled = 0, push = 0, factor = 0;
    bool color = true, depth = false, depth_test = false, depth_write = false;
    VkCompareOp compare = VK_COMPARE_OP_ALWAYS;
    Blend blend{};
};
static Pipe MakePipe(const PipeDesc& d) {
    std::vector<VkDescriptorSetLayoutBinding> b(d.sampled);
    for (uint32_t i = 0; i < d.sampled; ++i)
        b[i] = {i, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo si{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr,
                                       VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                       d.sampled, b.data()};
    VkDescriptorSetLayout set;
    VK(vkCreateDescriptorSetLayout(dev, &si, nullptr, &set));
    VkPushConstantRange range{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, d.push};
    VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 1, &set,
                                  d.push ? 1u : 0u, &range};
    Pipe pipe{};
    VK(vkCreatePipelineLayout(dev, &li, nullptr, &pipe.layout));
    const VkSpecializationMapEntry entry{0, 0, 4};
    const VkSpecializationInfo special{1, &entry, 4, &d.factor};
    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0,
                 VK_SHADER_STAGE_VERTEX_BIT, d.vert, "main", nullptr};
    stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0,
                 VK_SHADER_STAGE_FRAGMENT_BIT, d.frag, "main", d.factor ? &special : nullptr};
    const VkFormat color_format = VK_FORMAT_R16G16B16A16_SFLOAT;
    VkPipelineRenderingCreateInfoKHR rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR};
    rendering.colorAttachmentCount = d.color ? 1 : 0;
    rendering.pColorAttachmentFormats = &color_format;
    rendering.depthAttachmentFormat = d.depth ? VK_FORMAT_D32_SFLOAT : VK_FORMAT_UNDEFINED;
    VkPipelineVertexInputStateCreateInfo input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo assembly{
        VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, nullptr, 0,
        VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    viewport.viewportCount = viewport.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.lineWidth = 1;
    VkPipelineMultisampleStateCreateInfo samples{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    samples.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    depth.depthTestEnable = d.depth_test;
    depth.depthWriteEnable = d.depth_write;
    depth.depthCompareOp = d.compare;
    VkPipelineColorBlendAttachmentState attachment{};
    attachment.blendEnable = d.blend.on;
    attachment.srcColorBlendFactor = d.blend.src;
    attachment.dstColorBlendFactor = d.blend.dst;
    attachment.srcAlphaBlendFactor = d.blend.src_a;
    attachment.dstAlphaBlendFactor = d.blend.dst_a;
    attachment.colorWriteMask = 0xf;
    VkPipelineColorBlendStateCreateInfo blending{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    blending.attachmentCount = d.color ? 1 : 0;
    blending.pAttachments = &attachment;
    const VkDynamicState dynamic[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic_info{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
                                                  nullptr, 0, 2, dynamic};
    VkGraphicsPipelineCreateInfo ci{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &rendering};
    ci.stageCount = 2;
    ci.pStages = stages;
    ci.pVertexInputState = &input;
    ci.pInputAssemblyState = &assembly;
    ci.pViewportState = &viewport;
    ci.pRasterizationState = &raster;
    ci.pMultisampleState = &samples;
    ci.pDepthStencilState = &depth;
    ci.pColorBlendState = &blending;
    ci.pDynamicState = &dynamic_info;
    ci.layout = pipe.layout;
    VK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &ci, nullptr, &pipe.pipeline));
    return pipe;
}

struct Quad {
    float rect[4]; ///< left, top, right, bottom in [0, 1] of the picture
    float depth, kind, size[2];
};

/// One rendering scope. `clear_color` < 0 loads.
static void Render(const Image* color, const Image* depth, bool clear_depth,
                   const std::function<void(VkCommandBuffer)>& draw) {
    const Image& size = color ? *color : *depth;
    Submit([&](VkCommandBuffer cmd) {
        Barrier(cmd);
        VkRenderingAttachmentInfoKHR c{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO_KHR};
        VkRenderingAttachmentInfoKHR d{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO_KHR};
        if (color) {
            c.imageView = color->view;
            c.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
            c.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
            c.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        }
        if (depth) {
            d.imageView = depth->view;
            d.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
            d.loadOp = clear_depth ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
            d.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            d.clearValue.depthStencil.depth = 0.999f;
        }
        VkRenderingInfoKHR info{VK_STRUCTURE_TYPE_RENDERING_INFO_KHR};
        info.renderArea = {{0, 0}, {size.w, size.h}};
        info.layerCount = 1;
        info.colorAttachmentCount = color ? 1 : 0;
        info.pColorAttachments = &c;
        info.pDepthAttachment = depth ? &d : nullptr;
        begin_rendering(cmd, &info);
        const VkViewport viewport{0, 0, float(size.w), float(size.h), 0, 1};
        const VkRect2D scissor{{0, 0}, {size.w, size.h}};
        vkCmdSetViewport(cmd, 0, 1, &viewport);
        vkCmdSetScissor(cmd, 0, 1, &scissor);
        draw(cmd);
        end_rendering(cmd);
        Barrier(cmd);
    });
}

static void DrawQuad(VkCommandBuffer cmd, const Pipe& pipe, Quad quad, const Image& on) {
    quad.size[0] = float(on.w);
    quad.size[1] = float(on.h);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe.pipeline);
    vkCmdPushConstants(cmd, pipe.layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                       sizeof(quad), &quad);
    vkCmdDraw(cmd, 6, 1, 0, 0);
}
static void Sampled(VkCommandBuffer cmd, const Pipe& pipe, std::vector<const Image*> images) {
    std::vector<VkDescriptorImageInfo> infos(images.size());
    std::vector<VkWriteDescriptorSet> writes(images.size());
    for (uint32_t i = 0; i < images.size(); ++i) {
        infos[i] = {VK_NULL_HANDLE, images[i]->view, VK_IMAGE_LAYOUT_GENERAL};
        writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        writes[i].dstBinding = i;
        writes[i].descriptorCount = 1;
        writes[i].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
        writes[i].pImageInfo = &infos[i];
    }
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe.pipeline);
    push_set(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe.layout, 0, uint32_t(writes.size()), writes.data());
}

static float Half(uint16_t h) {
    const int exponent = (h >> 10) & 31, mantissa = h & 1023;
    const float value = exponent ? std::ldexp(float(mantissa | 1024), exponent - 25)
                                 : std::ldexp(float(mantissa), -24);
    return h & 0x8000 ? -value : value;
}
static std::vector<float> Read(const Image& img) {
    const size_t bytes = size_t(img.w) * img.h * 8;
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size = bytes;
    bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    VkBuffer buffer;
    VK(vkCreateBuffer(dev, &bi, nullptr, &buffer));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(dev, buffer, &req);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, req.size,
                            MemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                               VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
    VkDeviceMemory memory;
    VK(vkAllocateMemory(dev, &ai, nullptr, &memory));
    vkBindBufferMemory(dev, buffer, memory, 0);
    Submit([&](VkCommandBuffer cmd) {
        VkBufferImageCopy r{};
        r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        r.imageExtent = {img.w, img.h, 1};
        vkCmdCopyImageToBuffer(cmd, img.image, VK_IMAGE_LAYOUT_GENERAL, buffer, 1, &r);
    });
    void* mapped;
    VK(vkMapMemory(dev, memory, 0, bytes, 0, &mapped));
    std::vector<float> out(size_t(img.w) * img.h * 4);
    for (size_t i = 0; i < out.size(); ++i) out[i] = Half(static_cast<const uint16_t*>(mapped)[i]);
    vkUnmapMemory(dev, memory);
    return out;
}

constexpr uint32_t W = 128, H = 72;
// The figure, near (depth 0.99), against a background at 0.999; its edges fall inside blocks on purpose.
constexpr float Figure[4] = {41.0f / W, 13.0f / H, 77.0f / W, 59.0f / H};

int main(int argc, char** argv) {
    const std::string spv = argc > 1 ? argv[1] : ".";
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.apiVersion = VK_API_VERSION_1_2;
    const char* ext[] = {"VK_KHR_portability_enumeration"};
    VkInstanceCreateInfo ii{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, nullptr,
                            VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR, &app, 0, nullptr, 1, ext};
    VkInstance instance;
    VK(vkCreateInstance(&ii, nullptr, &instance));
    uint32_t n = 1;
    vkEnumeratePhysicalDevices(instance, &n, &phys);
    const float priority = 1;
    VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0, 0, 1, &priority};
    const char* dext[] = {"VK_KHR_portability_subset", "VK_KHR_push_descriptor", "VK_KHR_dynamic_rendering"};
    VkPhysicalDeviceDynamicRenderingFeaturesKHR dynamic{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES_KHR, nullptr, VK_TRUE};
    VkDeviceCreateInfo di{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &dynamic, 0, 1, &qi, 0, nullptr, 3, dext};
    VK(vkCreateDevice(phys, &di, nullptr, &dev));
    vkGetDeviceQueue(dev, 0, 0, &queue);
    push_set = reinterpret_cast<PFN_vkCmdPushDescriptorSetKHR>(vkGetDeviceProcAddr(dev, "vkCmdPushDescriptorSetKHR"));
    begin_rendering = reinterpret_cast<PFN_vkCmdBeginRenderingKHR>(vkGetDeviceProcAddr(dev, "vkCmdBeginRenderingKHR"));
    end_rendering = reinterpret_cast<PFN_vkCmdEndRenderingKHR>(vkGetDeviceProcAddr(dev, "vkCmdEndRenderingKHR"));
    VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr, 0, 0};
    VK(vkCreateCommandPool(dev, &pi, nullptr, &pool));

    const auto tri = Module(spv + "/fs_tri.spv"), quad_v = Module(spv + "/quad.vert.spv"),
               quad_f = Module(spv + "/quad.frag.spv"), reduce = Module(spv + "/soft_depth.spv"),
               up = Module(spv + "/soft_up.spv");
    // The game's smoke: colour SrcAlpha / OneMinusSrcAlpha, alpha Zero / OneMinusSrcAlpha, depth tested.
    const Blend over{true, VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
                     VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA};
    const Blend add{true, VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO,
                    VK_BLEND_FACTOR_ONE};
    PipeDesc soft{quad_v, quad_f};
    soft.push = sizeof(Quad);
    soft.depth = soft.depth_test = true;
    soft.compare = VK_COMPARE_OP_LESS_OR_EQUAL;
    soft.blend = over;
    const Pipe draw_over = MakePipe(soft);
    soft.blend = add;
    const Pipe draw_add = MakePipe(soft);
    PipeDesc solid{quad_v, quad_f};
    solid.push = sizeof(Quad);
    solid.depth = solid.depth_test = solid.depth_write = true;
    const Pipe draw_solid = MakePipe(solid);

    const Image full_depth = MakeImage(VK_FORMAT_D32_SFLOAT, W, H);
    const Image base = MakeImage(VK_FORMAT_R16G16B16A16_SFLOAT, W, H);
    const Image reference = MakeImage(VK_FORMAT_R16G16B16A16_SFLOAT, W, H);
    // kind 0 the background picture, 1 the figure, 2 and 3 smoke, 4 glow
    const Quad background{{0, 0, 1, 1}, 0.999f, 0}, figure{{Figure[0], Figure[1], Figure[2], Figure[3]}, 0.99f, 1};
    // Behind the figure, everywhere; in front of it, over the lower half; a glow behind it.
    const Quad behind{{0, 0, 1, 1}, 0.995f, 2}, front{{0, 0.5f, 1, 1}, 0.98f, 3}, glow{{0, 0, 1, 1}, 0.997f, 4};
    const auto scene = [&](const Image& color) {
        Render(&color, &full_depth, true, [&](VkCommandBuffer cmd) {
            DrawQuad(cmd, draw_solid, background, color);
            DrawQuad(cmd, draw_solid, figure, color);
        });
    };
    scene(base);
    const std::vector<float> plain = Read(base);
    scene(reference);
    Render(&reference, &full_depth, false, [&](VkCommandBuffer cmd) {
        DrawQuad(cmd, draw_over, behind, reference);
        DrawQuad(cmd, draw_add, glow, reference);
        DrawQuad(cmd, draw_over, front, reference);
    });
    const std::vector<float> want = Read(reference);

    bool ok = true;
    for (const uint32_t factor : {2u, 4u}) {
        const Image half = MakeImage(VK_FORMAT_R16G16B16A16_SFLOAT, W / factor, H / factor);
        const Image half_depth = MakeImage(VK_FORMAT_D32_SFLOAT, W / factor, H / factor);
        PipeDesc down{tri, reduce};
        down.sampled = 1;
        down.factor = factor;
        down.depth = down.depth_test = down.depth_write = true;
        const Pipe downsample = MakePipe(down);
        PipeDesc lay{tri, up};
        lay.sampled = 3;
        lay.factor = factor;
        lay.blend = {true, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ZERO,
                     VK_BLEND_FACTOR_SRC_ALPHA};
        const Pipe blend_up = MakePipe(lay);
        const Image out = MakeImage(VK_FORMAT_R16G16B16A16_SFLOAT, W, H);
        scene(out);
        Render(&half, &half_depth, true, [&](VkCommandBuffer cmd) {
            Sampled(cmd, downsample, {&full_depth});
            vkCmdDraw(cmd, 3, 1, 0, 0);
        });
        Render(&half, &half_depth, false, [&](VkCommandBuffer cmd) {
            DrawQuad(cmd, draw_over, behind, half);
            DrawQuad(cmd, draw_add, glow, half);
            DrawQuad(cmd, draw_over, front, half);
        });
        Render(&out, nullptr, false, [&](VkCommandBuffer cmd) {
            Sampled(cmd, blend_up, {&half, &half_depth, &full_depth});
            vkCmdDraw(cmd, 3, 1, 0, 0);
        });
        const std::vector<float> got = Read(out);
        double worst = 0, sum = 0, figure_worst = 0, smoke = 0;
        for (uint32_t y = 0; y < H; ++y) {
            for (uint32_t x = 0; x < W; ++x) {
                const bool on_figure = x >= 41 && x < 77 && y >= 13 && y < 59;
                for (uint32_t c = 0; c < 4; ++c) {
                    const size_t i = (size_t(y) * W + x) * 4 + c;
                    const double error = std::fabs(got[i] - want[i]);
                    // The lower half carries the front layer's own start, a hard edge at full size.
                    if (y + factor >= H / 2 && y < H / 2 + factor) continue;
                    worst = std::max(worst, error);
                    sum += error;
                    smoke = std::max(smoke, double(std::fabs(want[i] - plain[i])));
                    // Above the front layer only smoke behind the figure: the figure as it was.
                    if (on_figure && y < H / 2 - factor) {
                        figure_worst = std::max(figure_worst, double(std::fabs(got[i] - plain[i])));
                    }
                }
            }
        }
        const bool pass = figure_worst < 0.002 && worst < 0.06 && smoke > 0.3;
        std::printf("1/%u: worst %.4f, mean %.5f, figure with smoke behind changed by %.5f (smoke up to %.2f) %s\n",
                    factor, worst, sum / (W * H * 4), figure_worst, smoke, pass ? "ok" : "FAIL");
        ok &= pass;
    }
    std::puts(ok ? "soft half shaders: ok" : "soft half shaders: FAILED");
    return ok ? 0 : 1;
}

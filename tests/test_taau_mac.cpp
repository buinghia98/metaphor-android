// SPDX-License-Identifier: GPL-2.0-or-later
// The scene-upscale shaders (scene_motion, taau, scene_output) on a real Vulkan device (MoltenVK on
// the Mac; no window), with a moving synthetic scene, against a supersampled picture of the same
// frame. Run: tests/run_taau_mac.sh
#undef NDEBUG
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <memory>
#include <functional>
#include <string>
#include <vector>
#include <vulkan/vulkan.h>
#include "video_core/renderer_vulkan/upscale/scene_math.h"

using namespace Vulkan::Scene;

#define VK(x) do { const VkResult r = (x); if (r != VK_SUCCESS) { std::printf("%s: %d\n", #x, r); std::exit(1); } } while (0)

#include "video_core/renderer_vulkan/upscale/record_format.h"
#ifdef WITH_FSR
#include "ffx_vk_portable.h"
#endif
static VkInstance vk_instance;
[[maybe_unused]] static VkBool32 have_float16 = VK_FALSE;
static VkDevice dev;
static VkPhysicalDevice phys;
static VkQueue queue;
static VkCommandPool pool;
static PFN_vkCmdPushDescriptorSetKHR push_set;
static VkSampler nearest_s, linear_s;

static uint32_t MemoryType(uint32_t bits, VkMemoryPropertyFlags flags) {
    VkPhysicalDeviceMemoryProperties p;
    vkGetPhysicalDeviceMemoryProperties(phys, &p);
    for (uint32_t i = 0; i < p.memoryTypeCount; ++i)
        if (bits >> i & 1 && (p.memoryTypes[i].propertyFlags & flags) == flags) return i;
    std::abort();
}

struct Buffer {
    VkBuffer buffer;
    VkDeviceMemory memory;
    float* mapped;
};
static Buffer MakeBuffer(size_t size) {
    Buffer b{};
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size = size;
    bi.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    VK(vkCreateBuffer(dev, &bi, nullptr, &b.buffer));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(dev, b.buffer, &req);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, req.size,
                            MemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                               VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
    VK(vkAllocateMemory(dev, &ai, nullptr, &b.memory));
    vkBindBufferMemory(dev, b.buffer, b.memory, 0);
    void* p;
    VK(vkMapMemory(dev, b.memory, 0, size, 0, &p));
    b.mapped = static_cast<float*>(p);
    return b;
}

struct Image {
    VkImage image;
    VkImageView view;
    uint32_t w, h;
    VkFormat format;
};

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
static Image MakeImage(VkFormat format, uint32_t w, uint32_t h) {
    Image img{{}, {}, w, h, format};
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = format;
    ci.extent = {w, h, 1};
    ci.mipLevels = ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
               VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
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
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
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
static void Copy(const Image& img, const Buffer& buf, bool to_image) {
    Submit([&](VkCommandBuffer cmd) {
        VkBufferImageCopy r{};
        r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        r.imageExtent = {img.w, img.h, 1};
        if (to_image)
            vkCmdCopyBufferToImage(cmd, buf.buffer, img.image, VK_IMAGE_LAYOUT_GENERAL, 1, &r);
        else
            vkCmdCopyImageToBuffer(cmd, img.image, VK_IMAGE_LAYOUT_GENERAL, buf.buffer, 1, &r);
    });
}

struct Pass {
    VkPipeline pipeline;
    VkPipelineLayout layout;
    uint32_t sampled, storage;
    bool plain = false, tail = false;
    std::string kinds = {};
};
static Pass MakePass(const std::string& path, uint32_t sampled, uint32_t storage, uint32_t push,
                     bool plain = false, // plain: texture2D (no sampler), as the title passes
                     bool tail = false, // one more sampler after the storage images
                     const std::string& kinds = {}) { // or each binding named (MakeKinds)
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    assert(f);
    std::vector<uint32_t> code(size_t(f.tellg()) / 4);
    f.seekg(0);
    f.read(reinterpret_cast<char*>(code.data()), code.size() * 4);
    VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0,
                                code.size() * 4, code.data()};
    VkShaderModule module;
    VK(vkCreateShaderModule(dev, &mi, nullptr, &module));
    std::vector<VkDescriptorSetLayoutBinding> b(sampled + storage + (tail ? 1 : 0));
    for (uint32_t i = 0; i < b.size(); ++i)
        b[i] = {i, i < sampled || i >= sampled + storage ? (plain ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE
                                        : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER)
                               : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    for (uint32_t i = 0; i < kinds.size(); ++i)
        b[i].descriptorType = kinds[i] == 'S' ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE
                                              : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    VkDescriptorSetLayoutCreateInfo si{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr,
                                       VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                       uint32_t(b.size()), b.data()};
    VkDescriptorSetLayout set;
    VK(vkCreateDescriptorSetLayout(dev, &si, nullptr, &set));
    VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, push};
    VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 1, &set,
                                  1, &range};
    Pass pass{{}, {}, sampled, storage, plain, tail};
    VK(vkCreatePipelineLayout(dev, &li, nullptr, &pass.layout));
    VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    ci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0,
                VK_SHADER_STAGE_COMPUTE_BIT, module, "main", nullptr};
    ci.layout = pass.layout;
    VK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &ci, nullptr, &pass.pipeline));
    return pass;
}
static Pass MakeKinds(const std::string& path, const std::string& kinds, uint32_t push) {
    Pass pass = MakePass(path, 0, uint32_t(kinds.size()), push, true, false, kinds);
    pass.kinds = kinds;
    return pass;
}
static Pass MakeConvert(const std::string& path) {
    return MakePass(path, 3, 2, 64, false, true);
}
static void Dispatch(const Pass& pass, std::vector<const Image*> images, const void* push,
                     uint32_t push_size, uint32_t w, uint32_t h, uint32_t linear_mask = 0) {
    Submit([&](VkCommandBuffer cmd) {
        std::vector<VkDescriptorImageInfo> infos(images.size());
        std::vector<VkWriteDescriptorSet> writes(images.size());
        for (uint32_t i = 0; i < images.size(); ++i) {
            infos[i] = {linear_mask >> i & 1 ? linear_s : nearest_s, images[i]->view,
                        VK_IMAGE_LAYOUT_GENERAL};
            writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            writes[i].dstBinding = i;
            writes[i].descriptorCount = 1;
            writes[i].descriptorType = !pass.kinds.empty()
                                           ? (pass.kinds[i] == 'S' ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE
                                                                   : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE)
                                       : pass.tail && i == pass.sampled + pass.storage
                                           ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER
                                       : i >= pass.sampled ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE
                                       : pass.plain ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE
                                                    : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            writes[i].pImageInfo = &infos[i];
        }
        Barrier(cmd);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pass.pipeline);
        push_set(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pass.layout, 0, uint32_t(writes.size()),
                 writes.data());
        vkCmdPushConstants(cmd, pass.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, push_size, push);
        vkCmdDispatch(cmd, (w + 7) / 8, (h + 7) / 8, 1);
        Barrier(cmd);
    });
}

static float Luma(const float* c);
/// For the coverage's bindings where a test runs without it (frame 0: they are not touched).
static const Image& NoCover() {
    static const Image image = MakeImage(VK_FORMAT_R8G8B8A8_UNORM, 1, 1);
    return image;
}
// ---- the synthetic scene ----
// A wall at distance 40 with a checker and thin bright wires, and a nearer post that moves with
// the camera's parallax (revealing wall behind it). The camera slides sideways.
struct Scene3D {
    bool reversed = false;
    float speed = 0.0f; ///< camera x per frame
    float mover = 0.0f; ///< the post's own x per frame: the camera's motion knows nothing of it
    /// A town at night instead, camera still: a dim wall, lit windows 10 to 50 times brighter with
    /// thin branches across them, and lamps about a render pixel in size.
    bool lights = false;
    /// The night view swayed by the camera (output pixels of 320x180 to each side), with exact
    /// motion vectors; and the frames drawn without the sub-pixel shift.
    float sway = 0.0f;
    bool no_jitter = false;
    bool forget = false; ///< TAAU without its history: what one frame alone makes
    /// Lamps and lit windows stand a tenth before the wall, as real ones do before what is behind.
    bool steps = false;
    bool own_edges = false; ///< GSR 2 with upstream's cut of the history at depth edges
    bool longer = false;    ///< GSR 2 keeping more history where nearly nothing moves (gsr2_still)
    /// A dark figure before the ground with the game's lines along its sides, each one output pixel
    /// of 320x180 wide: a light one on the left side, a near-black one on the right.
    bool outline = false;
    static int Line(float u, float v) { // 1: on the light line, 2: on the dark one
        const float left = 90.0f + 0.23f * v, right = 200.0f - 0.41f * v + 30.0f;
        return std::fabs(u - left) < 0.5f ? 1 : std::fabs(u - right) < 0.5f ? 2 : 0;
    }
    float Shift(int frame) const { return sway * std::sin(frame * 6.2832f / 90); }
    /// The whole picture one colour (all zero: not used): what an upscaler does to a colour.
    float flat[3]{};
    bool cut_packing = false; ///< GSR 2 with upstream's packing of the colors
    /// The lit windows are of the flagged path instead of the branches.
    bool flag_lights = false;
    /// Cut-out leaves before the windows, swaying in wind (as a vertex program moves them: no
    /// motion vectors of their own unless given). Leaves are of the branches' tone path.
    bool leaves = false;
    float fine = 1.0f; ///< the leaves' size; 0.5: finer than a render pixel at 2x
    static float Sway(int frame, float row) { return 1.6f * std::sin(frame * 6.2832f / 50 + row * 1.7f); }
    /// Whether the output-pixel point (u, v) is on a leaf at `frame`; `dx`: how far it moved
    /// since the frame before, in output pixels.
    bool Leaf(int frame, float u, float v, float* dx = nullptr) const {
        if (!leaves || v >= 110) return false;
        u /= fine, v /= fine;
        const float row = std::floor(v / 4.3f);
        const float moved = Sway(frame, row);
        const float x = u - moved + 2.1f * row, cell = std::floor(x / 5.1f);
        const float h = std::fmod(std::fabs(std::sin(cell * 12.9898f + row * 78.233f) * 43758.5f), 1.0f);
        const float lx = x - cell * 5.1f - (1.6f + 1.9f * h), ly = v - row * 4.3f - (1.4f + 1.5f * h);
        if (dx) *dx = moved - Sway(frame - 1, row);
        return h < 0.72f && lx * lx / 3.6f + ly * ly / 2.0f < 1.0f;
    }
    static constexpr float N = 0.5f, F = 200.0f;
    Mat4 Proj() const {
        const float a = reversed ? N / (F - N) : F / (N - F);
        const float b = reversed ? F * N / (F - N) : F * N / (N - F);
        return {1.0f, 0, 0, 0, 0, 1.7778f, 0, 0, 0, 0, a, b, 0, 0, -1, 0};
    }
    Camera At(int frame) const {
        Camera c{Identity(), Proj(), true};
        c.view[3] = -speed * frame; // the camera at x = speed * frame
        return c;
    }
    /// Colour and depth seen through NDC (+y down the screen: ndc_sign y = -1) at `frame`.
    void Trace(int frame, float ndc_x, float ndc_y, float* rgb, float* depth,
               bool* flag = nullptr) const {
        if (flag) *flag = false;
        const Mat4 p = Proj();
        const float cam_x = speed * frame;
        // View ray: at distance d, x = ndc_x * d / sx, y = ndc_y * d / sy.
        auto at = [&](float d, float& x, float& y) {
            x = cam_x + ndc_x * d / p[0];
            y = -ndc_y * d / p[5]; // rows go down
        };
        float x, y, d = 40.0f;
        if (flat[0] > 0) {
            rgb[0] = flat[0], rgb[1] = flat[1], rgb[2] = flat[2];
            if (depth) *depth = (Proj()[10] * -d + Proj()[11]) / d;
            return;
        }
        if (outline) {
            const float u = (ndc_x + 1) * 160 + Shift(frame), v = (ndc_y + 1) * 90;
            const bool figure = u > 90.0f + 0.23f * v && u < 230.0f - 0.41f * v;
            const int line = Line(u, v);
            const float level = line == 1 ? 0.5f : line == 2 ? 0.004f : figure ? 0.03f : 0.12f;
            rgb[0] = rgb[1] = rgb[2] = level;
            if (depth) *depth = (Proj()[10] * -(figure ? 30.0f : 40.0f) + Proj()[11]) / (figure ? 30.0f : 40.0f);
            return;
        }
        if (lights) {
            const float u = (ndc_x + 1) * 160 + Shift(frame), v = (ndc_y + 1) * 90; // output pixels of 320x180
            const float dim = 0.05f + 0.03f * std::fmod(std::floor(u / 7) + std::floor(v / 5), 2.0f);
            rgb[0] = dim, rgb[1] = dim, rgb[2] = dim * 1.4f;
            const float wu = std::fmod(u, 46.0f), wv = std::fmod(v, 52.0f);
            if (v < 110 && wu > 14 && wu < 30 && wv > 10 && wv < 40) {
                const bool branch = std::fmod(u * 0.62f + v * 0.34f, 5.3f) < 1.5f ||
                                    std::fmod(u * 0.21f - v * 0.83f + 500, 6.1f) < 1.2f;
                if (!branch) rgb[0] = 6.0f, rgb[1] = 4.6f, rgb[2] = 2.8f;
                if (flag) *flag = branch != flag_lights;
                d = branch ? 30.0f : 40.0f;
            }
            const float lu = std::fmod(u, 23.0f) - 11.3f, lv = v - 140.4f;
            if (lu * lu + lv * lv < 1.7f) rgb[0] = 30.0f, rgb[1] = 24.0f, rgb[2] = 14.0f;
            if (Leaf(frame, u, v)) {
                rgb[0] = 0.04f, rgb[1] = 0.07f, rgb[2] = 0.04f;
                d = 12.0f;
                if (flag) *flag = !flag_lights;
            }
            if (steps && Luma(rgb) > 1.0f) d = 36.0f;
            if (depth) *depth = (Proj()[10] * -d + Proj()[11]) / d;
            return;
        }
        at(20.0f, x, y);
        const float left = -3.0f + mover * frame;
        if (x > left && x < left + 2.5f) {
            d = 20.0f;
            const float stripe = std::fmod(std::floor(y * 1.5f) + 1000.0f, 2.0f);
            rgb[0] = 0.9f, rgb[1] = 0.3f + 0.4f * stripe, rgb[2] = 0.1f;
            // (a mover has its own pattern, which moves with it)
            if (mover != 0.0f && std::fmod(std::floor((x - left) * 2.0f) + 100.0f, 2.0f) > 0.5f) {
                rgb[0] = 0.15f, rgb[2] = 0.5f;
            }
        } else {
            at(40.0f, x, y);
            const float check = std::fmod(std::floor(x * 0.9f) + std::floor(y * 0.9f) + 1000.0f, 2.0f);
            rgb[0] = rgb[1] = rgb[2] = 0.08f + 0.5f * check;
            rgb[2] += 0.15f;
            // Wires: 0.06 units wide, about a third of a low-resolution pixel.
            const float wy = std::fmod(y + 0.3f * x + 1000.0f, 7.0f);
            if (wy < 0.12f) rgb[0] = 2.0f, rgb[1] = 1.8f, rgb[2] = 0.4f;
        }
        const float ndc_z = (p[10] * -d + p[11]) / d;
        if (depth) *depth = ndc_z;
    }
};

static float Luma(const float* c) { return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; }
static float Squash(float v, const float* c) { return v / (1.0f + Luma(c)); }
/// PSNR in the tonemapped space of two RGBA float pictures.
static double Psnr(const std::vector<float>& a, const std::vector<float>& b) {
    double sum = 0;
    for (size_t i = 0; i < a.size(); i += 4)
        for (int c = 0; c < 3; ++c) {
            const double d = Squash(a[i + c], &a[i]) - Squash(b[i + c], &b[i]);
            sum += d * d;
        }
    return -10.0 * std::log10(sum / (a.size() / 4 * 3));
}

struct Result {
    double taau, single, flicker;
    /// A mover's: the RMS error (tonemapped) where it was in the last four pictures and is not
    /// now (the trail), and inside it; the share of the render texels marked by scene_moved.
    double trail = 0, inside = 0, marked = 0;
    /// Over the last 16 pictures as shown (8 bit, a tone curve): the mean change from one to the
    /// next, the share of points that change by more than 12, and the lit points' mean brightness.
    double change = 0, jumping = 0, lit = 0;
    double mean[3]{}; ///< the last picture's mean colour
    /// Outlines: the share of the light and the dark line's points that show the line, and the
    /// share of points along them that differ by half the line's contrast from the point two rows on.
    double light_line = 0, dark_line = 0, broken = 0;
    /// And how much of each line's contrast is left, on a square-root scale (nearer to what is seen
    /// than the linear threshold above, which calls a dark line lost while half of it is there).
    double light_kept = 0, dark_kept = 0;
    /// Drawn and resolved at one size (TAA): the RMS error (tonemapped) at the points on edges of the reference,
    /// and that of one frame drawn without jitter, which is the picture with no anti-aliasing.
    double edge = 0, edge_none = 0;
};
/// What the tone mapping and the screen make of a colour: the exposure the tone test uses, clipped.
static float Shown(const float* c) {
    return 255.0f * std::pow(std::min(1.0f, Luma(c) * 0.6f / (1.0f + Luma(c) * 0.15f)), 1 / 2.2f);
}
/// A bloom as the game makes it before its tone mapping: from the frame as drawn (reduced and
/// jittered), a quarter of the size, blurred; added to the colour under the tone curve.
static std::vector<float> Bloom(const float* c, uint32_t w, uint32_t h) {
    const uint32_t lw = w / 4, lh = h / 4;
    std::vector<float> low(size_t(lw) * lh * 3, 0.0f), out(low.size(), 0.0f);
    for (uint32_t y = 0; y < lh * 4; ++y)
        for (uint32_t x = 0; x < lw * 4; ++x)
            for (int k = 0; k < 3; ++k)
                low[((y / 4) * lw + x / 4) * 3 + k] += std::max(c[(y * w + x) * 4 + k] - 1.0f, 0.0f) / 16;
    for (int y = 0; y < int(lh); ++y)
        for (int x = 0; x < int(lw); ++x)
            for (int j = -2; j <= 2; ++j)
                for (int i = -2; i <= 2; ++i) {
                    const int sx = std::clamp(x + i, 0, int(lw) - 1), sy = std::clamp(y + j, 0, int(lh) - 1);
                    for (int k = 0; k < 3; ++k)
                        out[(y * lw + x) * 3 + k] += low[(sy * lw + sx) * 3 + k] * 0.15f / 25;
                }
    return out;
}
static void AddBloom(float* rgb, const std::vector<float>& bloom, uint32_t w, uint32_t h, float u, float v) {
    const uint32_t lw = w / 4, lh = h / 4;
    const float x = std::clamp(u * lw - 0.5f, 0.0f, float(lw - 1)), y = std::clamp(v * lh - 0.5f, 0.0f, float(lh - 1));
    const uint32_t x0 = uint32_t(x), y0 = uint32_t(y), x1 = std::min(x0 + 1, lw - 1), y1 = std::min(y0 + 1, lh - 1);
    const float fx = x - x0, fy = y - y0;
    for (int k = 0; k < 3; ++k)
        rgb[k] += (bloom[(y0 * lw + x0) * 3 + k] * (1 - fx) + bloom[(y0 * lw + x1) * 3 + k] * fx) * (1 - fy) +
                  (bloom[(y1 * lw + x0) * 3 + k] * (1 - fx) + bloom[(y1 * lw + x1) * 3 + k] * fx) * fy;
}
/// The same scene drawn at the output size with no jitter and no upscaler: what moves by itself.
static void Native(const Scene3D& scene, uint32_t w, uint32_t h, bool bloom, double* change, double* jumping) {
    std::vector<float> seen, c(size_t(w) * h * 4);
    std::vector<uint8_t> flags(size_t(w) * h);
    *change = *jumping = 0;
    for (int frame = 64 - 17; frame < 64; ++frame) {
        for (uint32_t y = 0; y < h; ++y)
            for (uint32_t x = 0; x < w; ++x) {
                bool flag = false;
                scene.Trace(frame, (x + 0.5f) / w * 2 - 1, (y + 0.5f) / h * 2 - 1, &c[(y * w + x) * 4], nullptr, &flag);
                flags[y * w + x] = flag;
            }
        const std::vector<float> b = bloom ? Bloom(c.data(), w, h) : std::vector<float>{};
        std::vector<float> now(size_t(w) * h);
        for (size_t i = 0; i < now.size(); ++i) {
            float rgb[3] = {c[i * 4], c[i * 4 + 1], c[i * 4 + 2]};
            if (bloom) AddBloom(rgb, b, w, h, (i % w + 0.5f) / w, (i / w + 0.5f) / h);
            now[i] = flags[i] ? 255.0f * std::pow(std::min(1.0f, Luma(rgb)), 1 / 2.2f) : Shown(rgb);
        }
        if (!seen.empty())
            for (size_t i = 0; i < now.size(); ++i) {
                const float d = std::fabs(now[i] - seen[i]);
                *change += d / now.size() / 16;
                *jumping += (d > 12) * 100.0 / now.size() / 16;
            }
        seen = now;
    }
}
/// What follows the upscaler for a title (scene lights): nothing, the mask as the game would load it
/// (the nearest reduced texel), or the mask step, without and with its colour made one side's.
enum class After { None, NearestMask, Mask, Unmix };

static Result Run(const std::string& spv, const Scene3D& scene, uint32_t rw, uint32_t rh, uint32_t ow,
                  uint32_t oh, int frames, float sharpness, bool gsr2 = false, bool guard = false, bool vectors = false,
                  After after = After::None, float lights_at = 3.0f, bool bloom = false,
                  float min_lerp = 0.25f) {
    const Pass motion_pass = MakePass(spv + "/scene_motion.spv", 2, 3, 112);
    const Pass taau_pass = MakePass(spv + "/taau.spv", 6, 2, 32);
    const Pass output_pass = MakePass(spv + "/scene_output.spv", 4, 1, 8);
    const Image color = MakeImage(VK_FORMAT_R32G32B32A32_SFLOAT, rw, rh);
    const Image depth = MakeImage(VK_FORMAT_R32_SFLOAT, rw, rh);
    const Image motion = MakeImage(VK_FORMAT_R16G16_SFLOAT, rw, rh);
    const Image distance = MakeImage(VK_FORMAT_R16G16_SFLOAT, rw, rh);
    const Image depth01 = MakeImage(VK_FORMAT_R32_SFLOAT, rw, rh);
    const Image history[2] = {MakeImage(VK_FORMAT_R16G16B16A16_SFLOAT, ow, oh),
                              MakeImage(VK_FORMAT_R16G16B16A16_SFLOAT, ow, oh)};
    const Image aux[2] = {MakeImage(VK_FORMAT_R16G16B16A16_SFLOAT, ow, oh),
                          MakeImage(VK_FORMAT_R16G16B16A16_SFLOAT, ow, oh)};
    const Buffer up_color = MakeBuffer(rw * rh * 16), up_depth = MakeBuffer(rw * rh * 4);
    // The history is rgba16f: the output pass's copy of it is read back and widened.
    const Buffer half = MakeBuffer(ow * oh * 8);
    const Image out16 = MakeImage(VK_FORMAT_R16G16B16A16_SFLOAT, ow, oh);
    // The port's GSR 2 shaders, fed as vk_upscale_core feeds them (depth01: near = 0).
    const Pass convert_pass = MakeConvert(spv + "/gsr2_convert.spv");
    const Pass moved_pass = MakePass(spv + "/scene_moved.spv", 4, 2, 24);
    const Image moved = MakeImage(VK_FORMAT_R8_UNORM, rw, rh);
    const Image keep[2] = {MakeImage(VK_FORMAT_R16G16_SFLOAT, rw, rh),
                           MakeImage(VK_FORMAT_R16G16_SFLOAT, rw, rh)};
    float last_jitter[2]{};
    const Image own = MakeImage(VK_FORMAT_R32G32B32A32_SFLOAT, rw, rh);
    const Buffer up_own = MakeBuffer(rw * rh * 16);
    const Pass gsr_pass = MakePass(spv + "/gsr2_upscale.spv", 3, 2, 64);
    const Pass sides = MakeKinds(spv + "/scene_sides.spv", "Ss", 4);
    const Pass write = MakeKinds(spv + "/scene_write.spv", "SsSSsSSsS", 32);
    const Image differs = MakeImage(VK_FORMAT_R8_UNORM, rw, rh);
    const Image mask = MakeImage(VK_FORMAT_R8G8B8A8_UNORM, rw, rh);
    const Image full = MakeImage(VK_FORMAT_R8G8B8A8_UNORM, ow, oh);
    const Image one = MakeImage(VK_FORMAT_R16G16B16A16_SFLOAT, ow, oh);
    const Buffer up_mask = MakeBuffer(rw * rh * 4), full_out = MakeBuffer(ow * oh * 4),
                 one_out = MakeBuffer(ow * oh * 8);
    const Image mdc = MakeImage(VK_FORMAT_R16G16B16A16_SFLOAT, rw, rh);
    const Image ycocg = MakeImage(VK_FORMAT_R32_UINT, rw, rh);

    const auto from_half = [](uint16_t h) {
        const int e = h >> 10 & 31, m = h & 1023;
        const float v = e == 0 ? std::ldexp(float(m), -24)
                               : e == 31 ? 65504.0f : std::ldexp(float(m + 1024), e - 25);
        return h & 0x8000 ? -v : v;
    };
    const auto truth = [&](int frame) {
        std::vector<float> t(size_t(ow) * oh * 4, 0.0f);
        constexpr int S = 6;
        for (uint32_t y = 0; y < oh; ++y)
            for (uint32_t x = 0; x < ow; ++x) {
                float sum[3]{};
                for (int j = 0; j < S; ++j)
                    for (int i = 0; i < S; ++i) {
                        float c[3];
                        scene.Trace(frame, (x + (i + 0.5f) / S) / ow * 2 - 1,
                                    (y + (j + 0.5f) / S) / oh * 2 - 1, c, nullptr);
                        const float w = 1.0f / (1.0f + Luma(c)); // resolve in tonemapped space
                        for (int k = 0; k < 3; ++k) sum[k] += c[k] * w / (S * S);
                    }
                const float back = 1.0f / std::max(1.0f - Luma(sum), 1e-4f);
                for (int k = 0; k < 3; ++k) t[(y * ow + x) * 4 + k] = sum[k] * back;
            }
        return t;
    };

    uint32_t current = 0;
    std::vector<float> last_out, out(size_t(ow) * oh * 4);
    double flicker = 0, change = 0, jumping = 0, lit = 0;
    std::vector<float> seen;
    for (int frame = 0; frame < frames; ++frame) {
        const uint32_t phases = JitterPhases(rw, ow);
        const float jx = scene.no_jitter ? 0.0f : Halton(frame % phases + 1, 2) - 0.5f,
                    jy = scene.no_jitter ? 0.0f : Halton(frame % phases + 1, 3) - 0.5f;
        for (uint32_t y = 0; y < rh; ++y)
            for (uint32_t x = 0; x < rw; ++x) {
                float* c = up_color.mapped + (y * rw + x) * 4;
                bool flag = false;
                scene.Trace(frame, (x + 0.5f - jx) / rw * 2 - 1, (y + 0.5f - jy) / rh * 2 - 1, c,
                            up_depth.mapped + y * rw + x, &flag);
                const uint8_t texel[4] = {10, 20, uint8_t(flag ? 0x35 : 0x02), uint8_t(flag ? 9 : 1)};
                std::memcpy(reinterpret_cast<uint8_t*>(up_mask.mapped) + (y * rw + x) * 4, texel, 4);
                c[3] = 1;
            }
        Copy(color, up_color, true);
        Copy(depth, up_depth, true);
        {
            // Ideal vectors for the post's pixels: it and the camera both move along x.
            const Mat4 p = scene.Proj();
            for (uint32_t y = 0; y < rh; ++y)
                for (uint32_t x = 0; x < rw; ++x) {
                    const float nx = (x + 0.5f - jx) / rw * 2 - 1;
                    const float wx = scene.speed * frame + nx * 20.0f / p[0];
                    const float left = -3.0f + scene.mover * frame;
                    float* o = up_own.mapped + (y * rw + x) * 4;
                    float swayed = 0.0f;
                    const float ny = (y + 0.5f - jy) / rh * 2 - 1;
                    const bool leaf = vectors && frame && scene.Leaf(frame, (nx + 1) * 160, (ny + 1) * 90, &swayed);
                    const bool on = leaf || (!scene.lights && vectors && frame && wx > left && wx < left + 2.5f);
                    o[0] = leaf ? -swayed * rw / 320.0f
                           : on ? -(scene.mover - scene.speed) * p[0] / 20.0f * rw * 0.5f : 0.0f;
                    o[1] = 0.0f;
                    o[2] = on ? 1.0f : 0.0f;
                    o[3] = up_depth.mapped[y * rw + x];
                    if (scene.sway != 0.0f && frame) {
                        o[0] = (scene.Shift(frame) - scene.Shift(frame - 1)) * rw / 320.0f;
                        o[2] = 1.0f;
                    }
                }
            Copy(own, up_own, true);
        }
        const Camera now = scene.At(frame), before = scene.At(frame ? frame - 1 : 0);
        Mat4 reproject;
        assert(Reprojection(now, before, reproject));
        const Mat4 columns = Transpose(reproject);
        struct {
            float reproject[16], depth_map[4], size[2], jitter[2], ndc_sign[2];
            uint32_t reversed, objects;
        } mp{};
        std::memcpy(mp.reproject, columns.data(), 64);
        const Mat4 p = scene.Proj();
        mp.depth_map[0] = 1, mp.depth_map[1] = 0, mp.depth_map[2] = p[10] / p[14], mp.depth_map[3] = p[11];
        mp.size[0] = float(rw), mp.size[1] = float(rh), mp.jitter[0] = jx, mp.jitter[1] = jy;
        mp.ndc_sign[0] = 1, mp.ndc_sign[1] = -1; // NDC +y is up, rows go down
        mp.reversed = scene.reversed;
        mp.objects = vectors || scene.sway != 0.0f;
        // Trace() takes NDC +y down the screen; the projection's y is up: the sign above.
        Dispatch(motion_pass, {&depth, &own, &motion, &distance, &depth01}, &mp, sizeof(mp), rw, rh);
        const uint32_t previous = current ^ 1;
        if (guard) {
            struct {
                float jitter[2], previous_jitter[2];
                uint32_t reset, use_title;
            } m{{jx, jy}, {last_jitter[0], last_jitter[1]}, frame == 0, 0};
            Dispatch(moved_pass,
                     {&distance, &motion, &keep[previous], &motion, &moved, &keep[current]},
                     &m, sizeof(m), rw, rh);
        }
        last_jitter[0] = jx, last_jitter[1] = jy;
        if (gsr2) {
            struct {
                uint32_t render[2], display[2];
                float render_rcp[2], display_rcp[2], jitter[2], pre_exposure, fov_h, min_lerp;
                uint32_t same_camera, reset, history_filter; // (the last word: useMoved to convert)
            } g{{rw, rh}, {ow, oh}, {1.0f / rw, 1.0f / rh}, {1.0f / ow, 1.0f / oh}, {jx, jy}, 1.0f,
                1.0f / p[5] * rw / rh, min_lerp, 1u, frame == 0, 1u};
            static_assert(sizeof(g) == 64);
            auto c = g;
            const uint32_t exact = scene.cut_packing ? 0u : 2u;
            c.history_filter = uint32_t(guard) | exact | (scene.own_edges ? 4u : 0u);
            g.history_filter |= exact | (scene.longer ? 4u : 0u);
            Dispatch(convert_pass, {&color, &depth01, &motion, &mdc, &ycocg, guard ? &moved : &motion},
                     &c, sizeof(c), rw, rh);
            Dispatch(gsr_pass, {&history[previous], &mdc, &ycocg, &out16, &history[current]}, &g,
                     sizeof(g), ow, oh, 1u << 0 | 1u << 1);
        } else {
        struct {
            float render[2], output[2], jitter[2];
            uint32_t reset, reactive;
        } tp{{float(rw), float(rh)}, {float(ow), float(oh)}, {jx, jy}, frame == 0 || scene.forget,
             uint32_t(guard) | (rw == ow ? 2u : 0u)}; // (one size: TAA)
        Dispatch(taau_pass,
                 {&color, &motion, &distance, &history[previous], &aux[previous],
                  guard ? &moved : &motion,
                  &history[current], &aux[current]},
                 &tp, sizeof(tp), ow, oh, 1u << 3 | 1u << 4);
        struct {
            float sharpness;
            uint32_t view;
        } op{sharpness, 0};
        Dispatch(output_pass, {&history[current], &motion, &aux[current], &distance, &out16}, &op,
                 sizeof(op), ow, oh);
        }
        current = previous;
        if (scene.lights && frame >= frames - 17) {
            Copy(out16, half, false);
            const uint16_t* h = reinterpret_cast<const uint16_t*>(half.mapped);
            std::vector<float> now(size_t(ow) * oh);
            std::vector<uint8_t> flags(size_t(ow) * oh, 0);
            std::vector<uint16_t> colour(h, h + size_t(ow) * oh * 4);
            if (after == After::NearestMask) {
                const uint8_t* m = reinterpret_cast<const uint8_t*>(up_mask.mapped);
                for (uint32_t y = 0; y < oh; ++y)
                    for (uint32_t x = 0; x < ow; ++x)
                        flags[y * ow + x] = m[(y * rh / oh * rw + x * rw / ow) * 4 + 3] & 8;
            } else if (after != After::None) {
                Copy(mask, up_mask, true);
                struct {
                    float sharpness;
                    uint32_t alpha_from_reduced;
                    float jitter[2];
                    uint32_t mask_mode;
                    float light, apart_from;
                    uint32_t frame;
                } push{0.0f, 1u, {jx, jy}, after == After::Unmix ? 2u : 1u, lights_at, 0.04f, 0u};
                const uint32_t nothing = 0;
                Dispatch(sides, {&mask, &differs}, &nothing, sizeof(nothing), rw, rh);
                Dispatch(write, {&out16, &one, &color, &mask, &full, &differs, &NoCover(), &NoCover(), &NoCover()}, &push, sizeof(push), ow, oh);
                Copy(full, full_out, false);
                Copy(one, one_out, false);
                const uint8_t* m = reinterpret_cast<const uint8_t*>(full_out.mapped);
                for (size_t i = 0; i < flags.size(); ++i) flags[i] = m[i * 4 + 3] & 8;
                const uint16_t* o = reinterpret_cast<const uint16_t*>(one_out.mapped);
                colour.assign(o, o + colour.size());
            }
            const std::vector<float> glow = bloom ? Bloom(up_color.mapped, rw, rh) : std::vector<float>{};
            for (size_t i = 0; i < now.size(); ++i) {
                float c[3] = {from_half(colour[i * 4]), from_half(colour[i * 4 + 1]),
                              from_half(colour[i * 4 + 2])};
                if (bloom) AddBloom(c, glow, rw, rh, (i % ow + 0.5f) / ow, (i / ow + 0.5f) / oh);
                // The flagged path takes no exposure.
                now[i] = flags[i] ? 255.0f * std::pow(std::min(1.0f, Luma(c)), 1 / 2.2f) : Shown(c);
            }
            if (!seen.empty()) {
                // (with a sway, the point of the scene is where it was)
                const float slid = scene.Shift(frame) - scene.Shift(frame - 1);
                for (size_t i = 0; i < now.size(); ++i) {
                    const float at = std::clamp(float(i % ow) + slid, 0.0f, float(ow - 1));
                    const size_t x0 = size_t(at), x1 = std::min<size_t>(x0 + 1, ow - 1), row = i - i % ow;
                    const float then = seen[row + x0] * (1 - (at - x0)) + seen[row + x1] * (at - x0);
                    const float d = std::fabs(now[i] - then);
                    change += d / now.size() / 16;
                    jumping += (d > 12) * 100.0 / now.size() / 16;
                }
            }
            seen = now;
        }
        if (frame >= frames - 2) {
            Copy(out16, half, false);
            const uint16_t* h = reinterpret_cast<const uint16_t*>(half.mapped);
            for (size_t i = 0; i < out.size(); ++i) out[i] = from_half(h[i]);
            if (frame == frames - 2) last_out = out;
        }
    }
    // Single frame, bilinear, for comparison.
    std::vector<float> single(out.size(), 0.0f);
    const float* c = up_color.mapped;
    const uint32_t phases = JitterPhases(rw, ow);
    const float jx = Halton((frames - 1) % phases + 1, 2) - 0.5f, jy = Halton((frames - 1) % phases + 1, 3) - 0.5f;
    for (uint32_t y = 0; y < oh; ++y)
        for (uint32_t x = 0; x < ow; ++x) {
            const float px = (x + 0.5f) / ow * rw + jx - 0.5f, py = (y + 0.5f) / oh * rh + jy - 0.5f;
            const int x0 = std::clamp(int(std::floor(px)), 0, int(rw) - 1), y0 = std::clamp(int(std::floor(py)), 0, int(rh) - 1);
            const int x1 = std::min<int>(x0 + 1, rw - 1), y1 = std::min<int>(y0 + 1, rh - 1);
            const float fx = std::clamp(px - x0, 0.0f, 1.0f), fy = std::clamp(py - y0, 0.0f, 1.0f);
            for (int k = 0; k < 3; ++k)
                single[(y * ow + x) * 4 + k] =
                    (c[(y0 * rw + x0) * 4 + k] * (1 - fx) + c[(y0 * rw + x1) * 4 + k] * fx) * (1 - fy) +
                    (c[(y1 * rw + x0) * 4 + k] * (1 - fx) + c[(y1 * rw + x1) * 4 + k] * fx) * fy;
        }
    const std::vector<float> t = truth(frames - 1);
    // Flicker: change between the last two frames, only meaningful for the still camera.
    flicker = Psnr(out, last_out);
    Result result{Psnr(out, t), Psnr(single, t), flicker};
    for (size_t i = 0; i < out.size(); i += 4)
        for (int k = 0; k < 3; ++k) result.mean[k] += out[i + k] / (out.size() / 4);
    if (rw == ow && rh == oh) {
        double sum = 0, none = 0;
        size_t n = 0;
        for (uint32_t y = 1; y + 1 < oh; ++y)
            for (uint32_t x = 1; x + 1 < ow; ++x) {
                const size_t i = (size_t(y) * ow + x) * 4;
                float lo = 1e9f, hi = -1e9f;
                for (int b = -1; b <= 1; ++b)
                    for (int a = -1; a <= 1; ++a) {
                        const float* q = &t[(size_t(y + b) * ow + x + a) * 4];
                        const float l = Squash(Luma(q), q);
                        lo = std::min(lo, l), hi = std::max(hi, l);
                    }
                if (hi - lo <= 0.1f) continue;
                float raw[3];
                scene.Trace(frames - 1, (x + 0.5f) / ow * 2 - 1, (y + 0.5f) / oh * 2 - 1, raw, nullptr);
                for (int k = 0; k < 3; ++k) {
                    const double d = Squash(out[i + k], &out[i]) - Squash(t[i + k], &t[i]);
                    const double e = Squash(raw[k], raw) - Squash(t[i + k], &t[i]);
                    sum += d * d / 3, none += e * e / 3;
                }
                ++n;
            }
        result.edge = n ? std::sqrt(sum / n) : 0;
        result.edge_none = n ? std::sqrt(none / n) : 0;
    }
    if (scene.outline) {
        // A line's points: per row, the brightest (darkest) of the three around its true place.
        size_t rows = 0, lit_rows = 0, dark_rows = 0, breaks = 0;
        bool last_light = false, last_dark = false;
        for (uint32_t y = 4; y + 4 < oh; ++y, ++rows) {
            const float v = (y + 0.5f) * 180 / oh;
            const uint32_t lx = uint32_t(90.0f + 0.23f * v), rx = uint32_t(230.0f - 0.41f * v);
            float most = 0, least = 1e9f;
            for (int d = -1; d <= 1; ++d) {
                most = std::max(most, Luma(&out[(size_t(y) * ow + lx + d) * 4]));
                least = std::min(least, Luma(&out[(size_t(y) * ow + rx + d) * 4]));
            }
            const bool light = most > 0.2f, dark = least < 0.018f; // a third of the way to the line
            lit_rows += light, dark_rows += dark;
            if (rows) breaks += (light != last_light) + (dark != last_dark);
            last_light = light, last_dark = dark;
        }
        result.light_line = double(lit_rows) / rows, result.dark_line = double(dark_rows) / rows;
        size_t n = 0;
        for (uint32_t y = 4; y + 4 < oh; ++y, ++n) {
            const float v = (y + 0.5f) * 180 / oh;
            const uint32_t lx = uint32_t(90.0f + 0.23f * v), rx = uint32_t(230.0f - 0.41f * v);
            const auto at = [&](uint32_t x) { return std::sqrt(std::max(Luma(&out[(size_t(y) * ow + x) * 4]), 0.0f)); };
            const float beside_light = (at(lx - 4) + at(lx + 4)) / 2, beside_dark = (at(rx - 4) + at(rx + 4)) / 2;
            const float most = std::max({at(lx - 1), at(lx), at(lx + 1)}),
                        least = std::min({at(rx - 1), at(rx), at(rx + 1)});
            result.light_kept += (most - beside_light) / (std::sqrt(0.5f) - beside_light);
            result.dark_kept += (beside_dark - least) / (beside_dark - std::sqrt(0.004f));
        }
        result.light_kept /= n, result.dark_kept /= n;
        result.broken = double(breaks) / (2 * rows);
    }
    if (scene.lights) {
        size_t n = 0;
        for (size_t i = 0; i < out.size(); i += 4)
            if (Luma(&t[i]) > 1.0f) lit += Shown(&out[i]), ++n;
        result.change = change, result.jumping = jumping, result.lit = n ? lit / n : 0;
    }
    if (scene.mover != 0.0f) {
        const auto on = [&](uint32_t x, uint32_t, int frame) {
            const Mat4 p = scene.Proj();
            const float nx = (x + 0.5f) / ow * 2 - 1;
            const float wx = scene.speed * frame + nx * 20.0f / p[0];
            const float left = -3.0f + scene.mover * frame;
            return wx > left && wx < left + 2.5f;
        };
        double trail = 0, inside = 0;
        size_t nt = 0, ni = 0;
        for (uint32_t y = 0; y < oh; ++y)
            for (uint32_t x = 0; x < ow; ++x) {
                bool was = false;
                for (int k = 1; k <= 4; ++k) was |= on(x, y, frames - 1 - k);
                const bool now = on(x, y, frames - 1);
                const size_t i = (size_t(y) * ow + x) * 4;
                double e = 0;
                for (int c = 0; c < 3; ++c) {
                    const double d = Squash(out[i + c], &out[i]) - Squash(t[i + c], &t[i]);
                    e += d * d / 3;
                }
                if (was && !now) trail += e, ++nt;
                if (now) inside += e, ++ni;
            }
        result.trail = nt ? std::sqrt(trail / nt) : 0;
        result.inside = ni ? std::sqrt(inside / ni) : 0;
    }
    return result;
}

static float FromHalf(uint16_t h) {
    const int e = h >> 10 & 31, m = h & 1023;
    const float v = e == 0 ? std::ldexp(float(m), -24)
                           : e == 31 ? 65504.0f : std::ldexp(float(m + 1024), e - 25);
    return h & 0x8000 ? -v : v;
}

// ---- the mask picture at a figure's edge ----
// A dark figure (a head and a body) before bright ground, drawn reduced with a jitter; the mask holds
// bit 8 of its alpha on the figure, as the game's picture does. The "upscaled" colour is the ideal one
// (supersampled), so what is measured is the mask's choice alone.
static bool Figure(float u, float v) { // u, v in 0..1 of the picture
    const float hx = (u - 0.40f) * 1.7778f, hy = v - 0.28f;
    if (hx * hx + hy * hy < 0.11f * 0.11f) return true;
    return v > 0.36f && v < 0.93f && std::fabs(u - 0.40f - 0.05f * (v - 0.36f)) < 0.07f;
}
static void FigureColor(float u, float v, float* c) {
    if (Figure(u, v)) {
        c[0] = 0.07f, c[1] = 0.08f, c[2] = 0.16f;
    } else { // paving: bright, with faint joints
        const bool joint = std::fmod(u * 23.0f + v * 3.0f, 1.0f) < 0.06f;
        c[0] = joint ? 1.40f : 1.90f, c[1] = joint ? 1.36f : 1.80f, c[2] = joint ? 1.00f : 1.32f;
    }
}
static bool TestMask(const std::string& spv, uint32_t rw, uint32_t rh, uint32_t ow, uint32_t oh,
                     bool covering = false) {
    const Pass sides = MakeKinds(spv + "/scene_sides.spv", "Ss", 4);
    const Pass pass = MakeKinds(spv + "/scene_write.spv", "SsSSsSSsS", 32);
    const Image differs = MakeImage(VK_FORMAT_R8_UNORM, rw, rh);
    const Image upscaled = MakeImage(VK_FORMAT_R32G32B32A32_SFLOAT, ow, oh);
    const Image color = MakeImage(VK_FORMAT_R32G32B32A32_SFLOAT, rw, rh);
    const Image mask = MakeImage(VK_FORMAT_R8G8B8A8_UNORM, rw, rh);
    const Image full = MakeImage(VK_FORMAT_R8G8B8A8_UNORM, ow, oh);
    const Image one = MakeImage(VK_FORMAT_R16G16B16A16_SFLOAT, ow, oh);
    const Image history[2] = {MakeImage(VK_FORMAT_R8G8B8A8_UNORM, ow, oh),
                              MakeImage(VK_FORMAT_R8G8B8A8_UNORM, ow, oh)};
    const Image still = MakeImage(VK_FORMAT_R16G16_SFLOAT, rw, rh);
    {
        const Buffer zero = MakeBuffer(rw * rh * 4);
        std::memset(zero.mapped, 0, rw * rh * 4);
        Copy(still, zero, true);
    }
    const Buffer one_out = MakeBuffer(ow * oh * 8);
    // The tone mapping's two paths, made up: the flagged figure is shown as it is, the ground at half
    // its brightness (an exposure); both clamped. A pixel's right value is the mean of its samples'
    // shown values, so a shown value outside both sides' is a white or a black point.
    const auto shown_as = [](const float* c, bool figure) {
        const float g = figure ? 1.0f : 0.15f; // (an exposure the flagged path does not take)
        return std::min(1.0f, Luma(c) * g);
    };
    long points_mask = 0, points_both = 0;
    double err_mask = 0, err_both = 0;
    const Buffer up = MakeBuffer(ow * oh * 16), col = MakeBuffer(rw * rh * 16),
                 msk = MakeBuffer(rw * rh * 4), out = MakeBuffer(ow * oh * 4);
    for (uint32_t y = 0; y < oh; ++y)
        for (uint32_t x = 0; x < ow; ++x) {
            float sum[4]{};
            for (int j = 0; j < 4; ++j)
                for (int i = 0; i < 4; ++i) {
                    float c[3];
                    FigureColor((x + (i + 0.5f) / 4) / ow, (y + (j + 0.5f) / 4) / oh, c);
                    for (int k = 0; k < 3; ++k) sum[k] += c[k] / 16;
                }
            sum[3] = 1;
            std::memcpy(up.mapped + (y * ow + x) * 4, sum, 16);
        }
    Copy(upscaled, up, true);
    long edge = 0, before_wrong = 0, after_wrong = 0, before_white = 0, after_white = 0;
    const int phases = 8;
    // With coverage: a first round of the phases gathers, the second is judged.
    for (int at = covering ? -phases : 0; at < phases; ++at) {
        const int frame = (at + phases) % phases;
        const float jx = Halton(frame + 1, 2) - 0.5f, jy = Halton(frame + 1, 3) - 0.5f;
        uint8_t* m = reinterpret_cast<uint8_t*>(msk.mapped);
        for (uint32_t y = 0; y < rh; ++y)
            for (uint32_t x = 0; x < rw; ++x) {
                const float u = (x + 0.5f - jx) / rw, v = (y + 0.5f - jy) / rh;
                float* c = col.mapped + (y * rw + x) * 4;
                FigureColor(u, v, c);
                c[3] = 1;
                const uint8_t texel[4] = {10, 20, uint8_t(Figure(u, v) ? 0x35 : 0x02),
                                          uint8_t(Figure(u, v) ? 9 : 1)};
                std::memcpy(m + (y * rw + x) * 4, texel, 4);
            }
        Copy(color, col, true);
        Copy(mask, msk, true);
        struct {
            float sharpness;
            uint32_t alpha_from_reduced;
            float jitter[2];
            uint32_t mask_mode;
            float light, apart_from;
            uint32_t frame;
        } push{0.0f, 1u, {jx, jy}, 2u, 3.0f, 0.04f, covering ? uint32_t(at + phases + 1) : 0u};
        const uint32_t nothing = 0;
        Dispatch(sides, {&mask, &differs}, &nothing, sizeof(nothing), rw, rh);
        Dispatch(pass, {&upscaled, &one, &color, &mask, &full, &differs, &history[(at + phases) & 1 ^ 1],
                        &history[(at + phases) & 1], &still}, &push, sizeof(push), ow, oh);
        if (at < 0) continue;
        Copy(full, out, false);
        Copy(one, one_out, false);
        const uint16_t* pure = reinterpret_cast<const uint16_t*>(one_out.mapped);
        const uint8_t* got = reinterpret_cast<const uint8_t*>(out.mapped);
        for (uint32_t y = 0; y < oh; ++y)
            for (uint32_t x = 0; x < ow; ++x) {
                const float u = (x + 0.5f) / ow, v = (y + 0.5f) / oh;
                const bool truth = Figure(u, v);
                bool near_edge = false;
                for (int dy = -2; dy <= 2; ++dy)
                    for (int dx = -2; dx <= 2; ++dx)
                        near_edge |= Figure(u + float(dx) / ow, v + float(dy) / oh) != truth;
                if (!near_edge) continue;
                ++edge;
                // As today: the game's load sees the reduced texel under the pixel.
                const uint32_t tx = uint32_t(u * rw), ty = uint32_t(v * rh);
                const bool before = m[(ty * rw + tx) * 4 + 3] & 8;
                const bool after = got[(y * ow + x) * 4 + 3] & 8;
                const float* shown = up.mapped + (y * ow + x) * 4;
                const bool bright = shown[0] > 1.2f; // the ground, to the eye
                {
                    double right = 0;
                    for (int j = 0; j < 4; ++j)
                        for (int i = 0; i < 4; ++i) {
                            const float su = (x + (i + 0.5f) / 4) / ow, sv = (y + (j + 0.5f) / 4) / oh;
                            float c[3];
                            FigureColor(su, sv, c);
                            right += shown_as(c, Figure(su, sv)) / 16.0;
                        }
                    float a[3], b[3];
                    FigureColor(0.40f, 0.6f, a); // the two sides' own shown values
                    FigureColor(0.9f, 0.9f, b);
                    const float lo = std::min(shown_as(a, true), shown_as(b, false)) - 0.08f;
                    const float hi = std::max(shown_as(a, true), shown_as(b, false)) + 0.08f;
                    float mine[3];
                    for (int k = 0; k < 3; ++k) mine[k] = FromHalf(pure[(y * ow + x) * 4 + k]);
                    const float only_mask = shown_as(shown, after), both = shown_as(mine, after);
                    points_mask += only_mask < lo || only_mask > hi;
                    points_both += both < lo || both > hi;
                    err_mask += std::fabs(only_mask - right), err_both += std::fabs(both - right);
                }
                before_wrong += before != truth, after_wrong += after != truth;
                before_white += before && bright, after_white += after && bright;
                // All four channels are one texel's.
                const uint8_t* g = got + (y * ow + x) * 4;
                assert(g[0] == 10 && g[1] == 20 && g[2] == (after ? 0x35 : 0x02));
            }
    }
    const auto share = [&](long n) { return 100.0 * n / edge; };
    std::printf("mask %ux%u to %ux%u, pixels within 2 of the figure's edge: wrong %.1f%% -> %.1f%%, "
                "ground marked as figure %.2f%% -> %.2f%%\n",
                rw, rh, ow, oh, share(before_wrong), share(after_wrong), share(before_white),
                share(after_white));
    std::printf("  shown at the edge: white or black points %.2f%% with the mask alone -> %.2f%% with "
                "the colour made one-sided, mean error %.3f -> %.3f\n",
                share(points_mask), share(points_both), err_mask / edge, err_both / edge);
    // At one size (TAA) no texel is missing from the mask: only the resolved colour's mix is to be taken out.
    return points_both * 4 < points_mask + 0.01 * edge && err_both < err_mask &&
           (rw == ow || (after_wrong * 3 < before_wrong && after_white * 5 < before_white + 5));
}

// ---- a figure's one-point rim at night ----
// A dim figure on dim ground with a light rim one output point wide along its silhouette, where the
// mask's two sides meet; the "upscaled" picture has the rim whole. The share of its points still there
// after the write back, with the sides' colour taken out from `apart_from`.
static double RimKept(const std::string& spv, float apart_from, uint32_t path = 0, long* flagged = nullptr,
                      long* points = nullptr) {
    const uint32_t rw = 160, rh = 90, ow = 320, oh = 180;
    const Pass sides = MakeKinds(spv + "/scene_sides.spv", "Ss", 4);
    const Pass pass = MakeKinds(spv + "/scene_write.spv", "SsSSsSSsS", 32);
    const Image differs = MakeImage(VK_FORMAT_R8_UNORM, rw, rh);
    const Image upscaled = MakeImage(VK_FORMAT_R32G32B32A32_SFLOAT, ow, oh);
    const Image color = MakeImage(VK_FORMAT_R32G32B32A32_SFLOAT, rw, rh);
    const Image mask = MakeImage(VK_FORMAT_R8G8B8A8_UNORM, rw, rh);
    const Image full = MakeImage(VK_FORMAT_R8G8B8A8_UNORM, ow, oh);
    const Image one = MakeImage(VK_FORMAT_R16G16B16A16_SFLOAT, ow, oh);
    const Buffer up = MakeBuffer(ow * oh * 16), col = MakeBuffer(rw * rh * 16), msk = MakeBuffer(rw * rh * 4),
                 down = MakeBuffer(ow * oh * 8);
    const auto edge = [](float v) { return 100.0f + 0.23f * v; }; // output points
    const auto level = [&](float u, float v, bool* figure) {
        *figure = u > edge(v) - 0.5f;
        return std::fabs(u - edge(v)) < 0.5f ? 0.12f : *figure ? 0.02f : 0.05f;
    };
    for (uint32_t y = 0; y < oh; ++y)
        for (uint32_t x = 0; x < ow; ++x) {
            bool figure;
            const float c = level(x + 0.5f, y + 0.5f, &figure);
            const float px[4] = {c, c, c, 1};
            std::memcpy(up.mapped + (y * ow + x) * 4, px, 16);
        }
    Copy(upscaled, up, true);
    long there = 0, all = 0;
    for (int frame = 0; frame < 8; ++frame) {
        const float jx = Halton(frame + 1, 2) - 0.5f, jy = Halton(frame + 1, 3) - 0.5f;
        uint8_t* m = reinterpret_cast<uint8_t*>(msk.mapped);
        for (uint32_t y = 0; y < rh; ++y)
            for (uint32_t x = 0; x < rw; ++x) {
                bool figure;
                const float c = level((x + 0.5f - jx) * 2, (y + 0.5f - jy) * 2, &figure);
                const float px[4] = {c, c, c, 1};
                std::memcpy(col.mapped + (y * rw + x) * 4, px, 16);
                const uint8_t texel[4] = {10, 20, uint8_t(figure ? 0x35 : 0x02), uint8_t(figure ? 9 : 1)};
                std::memcpy(m + (y * rw + x) * 4, texel, 4);
            }
        Copy(color, col, true);
        Copy(mask, msk, true);
        const struct {
            float sharpness;
            uint32_t alpha_from_reduced;
            float jitter[2];
            uint32_t mask_mode;
            float light, apart_from;
            uint32_t frame;
        } push{0.0f, 1u, {jx, jy}, 2u | path << 4, 3.0f, apart_from, 0u};
        const uint32_t nothing = 0;
        Dispatch(sides, {&mask, &differs}, &nothing, sizeof(nothing), rw, rh);
        Dispatch(pass, {&upscaled, &one, &color, &mask, &full, &differs, &NoCover(), &NoCover(), &NoCover()}, &push, sizeof(push), ow, oh);
        if (flagged) { // the written mask's path bit
            const Buffer bits = MakeBuffer(size_t(ow) * oh * 4);
            Copy(full, bits, false);
            const uint8_t* b = reinterpret_cast<const uint8_t*>(bits.mapped);
            for (size_t i = 0; i < size_t(ow) * oh; ++i) *flagged += (b[i * 4 + 3] & 8) != 0;
            *points += long(ow) * oh;
        }
        Copy(one, down, false);
        const uint16_t* h = reinterpret_cast<const uint16_t*>(down.mapped);
        for (uint32_t y = 2; y + 2 < oh; ++y, ++all) {
            const uint32_t x = uint32_t(edge(y + 0.5f));
            there += FromHalf(h[(y * ow + x) * 4]) > 0.085f; // half of the rim's contrast
        }
    }
    return double(there) / all;
}

// ---- the path's side at a figure's edge, over frames ----
static uint16_t ToHalfTest(float v) {
    if (v == 0) return 0;
    uint32_t x;
    std::memcpy(&x, &v, 4);
    return uint16_t((x >> 16 & 0x8000) | (((x & 0x7fffffff) - 0x38000000 + 0x1000) >> 13));
}
// A figure (the mask's bit set) with a slanted side, standing or moving, or a strand one output point
// wide; drawn reduced with the jitter. Told over the last twelve frames, at the output points within
// two of the true edge: where the written bit is not the truth, and where it changed since the frame
// before (the figure's motion taken along).
struct Cover {
    double wrong, changed;
};
static Cover RunCover(const std::string& spv, bool covering, float speed, bool strand, int cut_at = -1) {
    const uint32_t rw = 160, rh = 90, ow = 320, oh = 180;
    const Pass sides = MakeKinds(spv + "/scene_sides.spv", "Ss", 4);
    const Pass pass = MakeKinds(spv + "/scene_write.spv", "SsSSsSSsS", 32);
    const Image differs = MakeImage(VK_FORMAT_R8_UNORM, rw, rh);
    const Image upscaled = MakeImage(VK_FORMAT_R32G32B32A32_SFLOAT, ow, oh);
    const Image color = MakeImage(VK_FORMAT_R32G32B32A32_SFLOAT, rw, rh);
    const Image mask = MakeImage(VK_FORMAT_R8G8B8A8_UNORM, rw, rh);
    const Image motion = MakeImage(VK_FORMAT_R16G16_SFLOAT, rw, rh);
    const Image full = MakeImage(VK_FORMAT_R8G8B8A8_UNORM, ow, oh);
    const Image one = MakeImage(VK_FORMAT_R16G16B16A16_SFLOAT, ow, oh);
    const Image history[2] = {MakeImage(VK_FORMAT_R8G8B8A8_UNORM, ow, oh),
                              MakeImage(VK_FORMAT_R8G8B8A8_UNORM, ow, oh)};
    const Buffer up = MakeBuffer(ow * oh * 16), col = MakeBuffer(rw * rh * 16), msk = MakeBuffer(rw * rh * 4),
                 mv = MakeBuffer(rw * rh * 4), bits = MakeBuffer(ow * oh * 4);
    const auto figure = [&](float u, float v, int frame) { // output points
        const float x = u - speed * frame;
        return strand ? std::fabs(x - 100.0f - 0.23f * v) < 0.5f : x > 100.0f + 0.23f * v && x < 200.0f;
    };
    const auto level = [&](bool f) { return f ? 0.02f : 0.06f; };
    std::vector<uint8_t> last;
    Cover result{0, 0};
    long counted = 0, compared = 0;
    const int frames = 32;
    for (int frame = 0; frame < frames; ++frame) {
        const float jx = Halton(frame % 32 + 1, 2) - 0.5f, jy = Halton(frame % 32 + 1, 3) - 0.5f;
        uint8_t* m = reinterpret_cast<uint8_t*>(msk.mapped);
        uint16_t* moved = reinterpret_cast<uint16_t*>(mv.mapped);
        for (uint32_t y = 0; y < oh; ++y)
            for (uint32_t x = 0; x < ow; ++x) {
                float sum = 0;
                for (int j = 0; j < 4; ++j)
                    for (int i = 0; i < 4; ++i) sum += level(figure(x + (i + 0.5f) / 4, y + (j + 0.5f) / 4, frame));
                const float c[4] = {sum / 16, sum / 16, sum / 16, 1};
                std::memcpy(up.mapped + (y * ow + x) * 4, c, 16);
            }
        for (uint32_t y = 0; y < rh; ++y)
            for (uint32_t x = 0; x < rw; ++x) {
                const bool f = figure((x + 0.5f - jx) * 2, (y + 0.5f - jy) * 2, frame);
                const float c[4] = {level(f), level(f), level(f), 1};
                std::memcpy(col.mapped + (y * rw + x) * 4, c, 16);
                const uint8_t texel[4] = {10, 20, uint8_t(f ? 0x35 : 0x02), uint8_t(f ? 9 : 1)};
                std::memcpy(m + (y * rw + x) * 4, texel, 4);
                // previous - current, render pixels: the figure's own
                moved[(y * rw + x) * 2] = ToHalfTest(f ? -speed / 2 : 0.0f);
                moved[(y * rw + x) * 2 + 1] = 0;
            }
        Copy(upscaled, up, true);
        Copy(color, col, true);
        Copy(mask, msk, true);
        Copy(motion, mv, true);
        const int count = frame + 1 + (cut_at >= 0 && frame >= cut_at ? 1 : 0);
        const struct {
            float sharpness;
            uint32_t alpha_from_reduced;
            float jitter[2];
            uint32_t mask_mode;
            float light, apart_from;
            uint32_t frame;
        } push{0.0f, 1u, {jx, jy}, 2u, 3.0f, 0.04f, covering ? uint32_t(count % 255 + 1) : 0u};
        const uint32_t nothing = 0;
        Dispatch(sides, {&mask, &differs}, &nothing, sizeof(nothing), rw, rh);
        Dispatch(pass, {&upscaled, &one, &color, &mask, &full, &differs, &history[(count ^ 1) & 1],
                        &history[count & 1], &motion},
                 &push, sizeof(push), ow, oh);
        Copy(full, bits, false);
        const uint8_t* got = reinterpret_cast<const uint8_t*>(bits.mapped);
        std::vector<uint8_t> now(size_t(ow) * oh);
        for (size_t i = 0; i < now.size(); ++i) now[i] = got[i * 4 + 3] >> 3 & 1;
        const bool after_cut = cut_at >= 0 ? frame == cut_at : frame >= frames - 12;
        if (after_cut)
            for (uint32_t y = 4; y + 4 < oh; ++y)
                for (uint32_t x = 4; x + 4 < ow; ++x) {
                    const bool truth = figure(x + 0.5f, y + 0.5f, frame);
                    bool near_edge = false;
                    for (int d = -2; d <= 2; ++d) near_edge |= figure(x + 0.5f + d, y + 0.5f, frame) != truth;
                    if (!near_edge) continue;
                    ++counted;
                    result.wrong += now[y * ow + x] != truth;
                    const int was = int(x) - int(std::lround(speed));
                    if (!last.empty() && was >= 0) ++compared, result.changed += now[y * ow + x] != last[y * ow + was];
                }
        last = std::move(now);
    }
    result.wrong *= 100.0 / counted;
    result.changed *= compared ? 100.0 / compared : 0;
    return result;
}

// ---- sharpening at a bright, colourful edge ----
// Neighbours of different hues: channels clamped each to its own neighbour could add up to more than
// any neighbour's brightness. Returns the brightest result against the brightest input around it.
static double Overshoot(const std::string& file) {
    const Pass pass = MakePass(file, 4, 1, 8);
    const uint32_t w = 320, h = 180;
    const Image in = MakeImage(VK_FORMAT_R32G32B32A32_SFLOAT, w, h);
    const Image out = MakeImage(VK_FORMAT_R16G16B16A16_SFLOAT, w, h);
    const Buffer up = MakeBuffer(w * h * 16), down = MakeBuffer(w * h * 8);
    // A dim middle among saturated neighbours, as at the edge of lit cloth or a lamp.
    const float palette[6][3] = {{100, 0, 0}, {0, 30, 0}, {0, 0, 300}, {0.2f, 0.2f, 0.2f},
                                 {8, 8, 8},   {0.02f, 0.01f, 0.01f}};
    uint32_t seed = 1;
    for (uint32_t i = 0; i < w * h; ++i) {
        seed = seed * 1103515245 + 12345;
        float* c = up.mapped + i * 4;
        std::memcpy(c, palette[(seed >> 16) % 6], 12);
        c[3] = 1;
    }
    Copy(in, up, true);
    const struct {
        float sharpness;
        uint32_t view;
    } push{2.0f, 0};
    Dispatch(pass, {&in, &in, &in, &in, &out}, &push, sizeof(push), w, h);
    Copy(out, down, false);
    const uint16_t* got = reinterpret_cast<const uint16_t*>(down.mapped);
    double worst = 0;
    for (uint32_t y = 1; y + 1 < h; ++y)
        for (uint32_t x = 1; x + 1 < w; ++x) {
            float most = 0;
            for (const uint32_t at : {y * w + x, y * w + x - 1, y * w + x + 1, (y - 1) * w + x,
                                      (y + 1) * w + x})
                most = std::max(most, Luma(up.mapped + at * 4));
            float c[3];
            for (int k = 0; k < 3; ++k) c[k] = FromHalf(got[(y * w + x) * 4 + k]);
            worst = std::max(worst, double(Luma(c)) / most);
        }
    return worst;
}

#include "test_upscale_replay.inc"

int main(int argc, char** argv) {
    const std::string spv = argc > 1 ? argv[1] : ".";
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.apiVersion = VK_API_VERSION_1_2;
    const char* ext[] = {"VK_KHR_portability_enumeration"};
    VkInstanceCreateInfo ii{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, nullptr,
                            VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR, &app, 0, nullptr, 1, ext};
    VkInstance& instance = vk_instance;
    VK(vkCreateInstance(&ii, nullptr, &instance));
    uint32_t n = 1;
    vkEnumeratePhysicalDevices(instance, &n, &phys);
    const float priority = 1;
    VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0, 0, 1, &priority};
    std::vector<const char*> dext{"VK_KHR_portability_subset", "VK_KHR_push_descriptor"};
    VkPhysicalDeviceFeatures features{};
    features.shaderStorageImageExtendedFormats = VK_TRUE;
    VkDeviceCreateInfo di{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, nullptr, 0, 1, &qi, 0, nullptr,
                          uint32_t(dext.size()), dext.data(), &features};
#ifdef WITH_FSR
    // FSR 3.1 wants more: all the device has of what it may ask for.
    VkPhysicalDeviceSynchronization2FeaturesKHR sync2{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES_KHR};
    VkPhysicalDeviceVulkan12Features f12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &sync2};
    VkPhysicalDeviceVulkan11Features f11{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, &f12};
    VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &f11};
    vkGetPhysicalDeviceFeatures2(phys, &f2);
    have_float16 = f12.shaderFloat16;
    dext.push_back("VK_KHR_synchronization2");
    di.pNext = &f2;
    di.pEnabledFeatures = nullptr;
    di.enabledExtensionCount = uint32_t(dext.size());
    di.ppEnabledExtensionNames = dext.data();
#endif
    VK(vkCreateDevice(phys, &di, nullptr, &dev));
    vkGetDeviceQueue(dev, 0, 0, &queue);
    push_set = reinterpret_cast<PFN_vkCmdPushDescriptorSetKHR>(vkGetDeviceProcAddr(dev, "vkCmdPushDescriptorSetKHR"));
    VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr, 0, 0};
    VK(vkCreateCommandPool(dev, &pi, nullptr, &pool));
    for (auto* s : {&nearest_s, &linear_s}) {
        VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        si.magFilter = si.minFilter = s == &linear_s ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
        si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        VK(vkCreateSampler(dev, &si, nullptr, s));
    }
    if (argc > 3 && std::string(argv[2]) == "replay") return ReplayFile(spv, argv[3], nullptr) ? 0 : 1;
    bool ok = true;
    const auto check = [&](const char* name, const Scene3D& s, uint32_t rw, uint32_t rh, float gain) {
        const Result r = Run(spv, s, rw, rh, 320, 180, 48, 0.0f);
        const bool pass = r.taau > r.single + gain;
        std::printf("%-34s TAAU %5.2f dB, one frame bilinear %5.2f dB, last two frames %5.2f dB  %s\n",
                    name, r.taau, r.single, r.flicker, pass ? "ok" : "FAIL");
        ok &= pass;
        return r;
    };
    const Result still = check("still, half resolution", {false, 0.0f}, 160, 90, 3.0f);
    check("still, half, reversed depth", {true, 0.0f}, 160, 90, 3.0f);
    check("pan 0.3 units/frame, half", {false, 0.3f}, 160, 90, 1.0f);
    check("pan, half, reversed depth", {true, 0.3f}, 160, 90, 1.0f);
    check("pan, quality (x1.5)", {false, 0.3f}, 214, 120, 1.0f);
    check("still, native (anti-aliasing)", {false, 0.0f}, 320, 180, 1.0f);
    // GSR 2 (Qualcomm's shaders): only that the inputs it gets here are right, so a low bar.
    for (const bool reversed : {false, true}) {
        const Result r = Run(spv, {reversed, 0.3f}, 160, 90, 320, 180, 48, 0.0f, true);
        const bool pass = r.taau > r.single + 0.5;
        std::printf("GSR 2, pan, half%-18s %5.2f dB, one frame bilinear %5.2f dB  %s\n",
                    reversed ? ", reversed depth" : "", r.taau, r.single, pass ? "ok" : "FAIL");
        ok &= pass;
    }
    if (still.flicker < 35.0) ok = false, std::puts("FAIL: a still picture flickers");
    // A post that moves by itself, camera still and camera panning, without and with the guard.
    for (const float pan : {0.0f, 0.3f}) {
        for (const bool gsr : {false, true}) {
            const Scene3D s{false, pan, 0.25f};
            const Result a = Run(spv, s, 160, 90, 320, 180, 32, 0.0f, gsr, false);
            const Result b = Run(spv, s, 160, 90, 320, 180, 32, 0.0f, gsr, true);
            std::printf("%s, mover, camera %s: trail error %.3f -> %.3f, inside %.3f -> %.3f, "
                        "whole %.2f -> %.2f dB\n",
                        gsr ? "GSR 2" : "TAAU ", pan == 0.0f ? "still  " : "panning", a.trail,
                        b.trail, a.inside, b.inside, a.taau, b.taau);
            ok &= b.trail <= a.trail * 1.02 && b.inside <= a.inside * 1.05;
        }
    }
    // With the figure's own vectors (ideal ones: what BB_SCENE_OBJECT_MOTION can give at best).
    for (const float pan : {0.0f, 0.3f}) {
        for (const bool gsr : {false, true}) {
            const Scene3D s{false, pan, 0.25f};
            const Result a = Run(spv, s, 160, 90, 320, 180, 32, 0.0f, gsr, true, false);
            const Result b = Run(spv, s, 160, 90, 320, 180, 32, 0.0f, gsr, true, true);
            std::printf("%s, mover, camera %s, its own vectors: trail error %.3f -> %.3f, inside "
                        "%.3f -> %.3f, whole %.2f -> %.2f dB\n",
                        gsr ? "GSR 2" : "TAAU ", pan == 0.0f ? "still  " : "panning", a.trail,
                        b.trail, a.inside, b.inside, a.taau, b.taau);
            ok &= b.inside <= a.inside * 1.02;
        }
    }
    // The guard on a still scene: it must cost nothing there (no shimmer).
    for (const bool gsr : {false, true}) {
        const Result a = Run(spv, {false, 0.0f}, 160, 90, 320, 180, 48, 0.0f, gsr, false);
        const Result b = Run(spv, {false, 0.0f}, 160, 90, 320, 180, 48, 0.0f, gsr, true);
        std::printf("%s, still scene, guard: %.2f -> %.2f dB, last two frames %.2f -> %.2f dB\n",
                    gsr ? "GSR 2" : "TAAU ", a.taau, b.taau, a.flicker, b.flicker);
        ok &= b.taau > a.taau - 0.2 && (b.flicker > a.flicker - 1.0 || b.flicker > 45.0);
    }
    // Lights in a still town at night: what comes after the upscaler must not make them dance.
    for (const bool gsr : {false, true}) {
        for (const bool flag_lights : {false, true}) {
            for (const uint32_t rw : {160u, 214u, 320u}) {
                Scene3D s;
                s.lights = true;
                s.flag_lights = flag_lights;
                const auto run = [&](After after, float level) {
                    return Run(spv, s, rw, rw * 9 / 16, 320, 180, 64, 0.0f, gsr, true, false, after, level);
                };
                const Result alone = run(After::None, 0.0f), loaded = run(After::NearestMask, 0.0f),
                             old = run(After::Unmix, 0.0f), now = run(After::Unmix, 3.0f);
                std::printf("%s, night lights %ux%u%s: change/jumping%% upscaler %.2f/%.2f, mask as loaded "
                            "%.2f/%.2f, mask step before %.2f/%.2f, now %.2f/%.2f; lit points %.0f, %.0f, %.0f\n",
                            gsr ? "GSR 2" : "TAAU ", rw, rw * 9 / 16, flag_lights ? " (lights flagged)" : "",
                            alone.change, alone.jumping, loaded.change, loaded.jumping, old.change,
                            old.jumping, now.change, now.jumping, alone.lit, old.lit, now.lit);
                // As steady as the upscaler itself, within what a lamp at a texel's edge gives, and
                // no light dimmer.
                ok &= now.change <= alone.change * 1.35 + 0.1 && now.lit >= old.lit - 2;
            }
        }
    }
    for (const float lerp : {0.25f, 1.0f}) {
        const Scene3D s{false, 0.0f, 0.25f};
        const Result r = Run(spv, s, 160, 90, 320, 180, 32, 0.0f, true, true, false, After::None, 3.0f, false, lerp);
        std::printf("GSR 2, mover without vectors, min lerp %.2f: trail error %.3f, inside %.3f\n", lerp,
                    r.trail, r.inside);
    }
    // The same behind leaves that sway: what the scene does by itself, what the upscaler adds, and
    // what the whole path adds.
    for (const bool flag_lights : {false, true}) {
        Scene3D s;
        s.lights = s.leaves = true;
        s.flag_lights = flag_lights;
        double nc, nj, bc, bj;
        Native(s, 320, 180, false, &nc, &nj);
        Native(s, 320, 180, true, &bc, &bj);
        std::printf("leaves in wind%s, native: change %.2f, jumping %.2f %% (with bloom %.2f, %.2f %%)\n",
                    flag_lights ? " (lights flagged)" : "", nc, nj, bc, bj);
        for (const bool gsr : {false, true}) {
            const auto run = [&](After after, float level, bool guard, bool vectors, bool bloom) {
                return Run(spv, s, 160, 90, 320, 180, 64, 0.0f, gsr, guard, vectors, after, level, bloom);
            };
            const auto say = [&](const char* name, const Result& r) {
                std::printf("  %s %-34s change %5.2f, jumping %5.2f %%, %.2f dB\n", gsr ? "GSR 2" : "TAAU ",
                            name, r.change, r.jumping, r.taau);
            };
            say("upscaler alone", run(After::None, 0, true, false, false));
            say("upscaler alone, no moved guard", run(After::None, 0, false, false, false));
            say("upscaler alone, leaves' vectors", run(After::None, 0, true, true, false));
            say("mask step before", run(After::Unmix, 0, true, false, false));
            say("mask step now", run(After::Unmix, 3, true, false, false));
            say("mask step off (as loaded)", run(After::NearestMask, 0, true, false, false));
            say("mask step now, bloom", run(After::Unmix, 3, true, false, true));
            say("upscaler alone, bloom", run(After::None, 0, true, false, true));
        }
        // Finer than a render pixel, and how much history GSR 2 keeps where nothing moves.
        Scene3D small = s;
        small.fine = 0.5f;
        double sc, sj;
        Native(small, 320, 180, false, &sc, &sj);
        std::printf("  leaves half the size, native: change %.2f, jumping %.2f %%\n", sc, sj);
        double jumping[3]{};
        const float lerps[3] = {0.25f, 0.6f, 1.0f};
        for (int i = 0; i < 3; ++i) {
            const Result r = Run(spv, small, 160, 90, 320, 180, 64, 0.0f, true, true, false, After::None,
                                 0.0f, false, lerps[i]);
            jumping[i] = r.jumping;
            std::printf("  GSR 2 alone, min lerp %.2f: change %.2f, jumping %.2f %%, %.2f dB\n", lerps[i],
                        r.change, r.jumping, r.taau);
        }
        ok &= jumping[2] < jumping[0];
    }
    // A colour is to come out as it went in, down to the dark of a night that the game's exposure
    // then lifts.
    // A colour is to come out as it went in, down to the dark of a night that the game's exposure
    // then lifts. TAAU, GSR 2 as upstream packs its colours, GSR 2 now.
    for (const int kind : {0, 1, 2}) {
        for (const float level : {1.0f, 0.1f, 0.03f, 0.01f, 0.003f, 0.001f}) {
            Scene3D s;
            s.flat[0] = 0.8f * level, s.flat[1] = 1.0f * level, s.flat[2] = 1.3f * level;
            s.cut_packing = kind == 1;
            const Result r = Run(spv, s, 160, 90, 320, 180, 24, 0.0f, kind != 0, false);
            const double off[3] = {r.mean[0] / s.flat[0], r.mean[1] / s.flat[1], r.mean[2] / s.flat[2]};
            std::printf("%s, one colour at %g: out/in %.3f %.3f %.3f\n",
                        kind == 0 ? "TAAU " : kind == 1 ? "GSR 2 before" : "GSR 2 now   ", level, off[0],
                        off[1], off[2]);
            // The hue (green against red and blue) and, within upstream's margin, the level.
            const double hue = 2 * off[1] / (off[0] + off[2]);
            if (kind != 1) ok &= std::fabs(hue - 1) < 0.02 && std::fabs(off[1] - 1) < 0.04;
            if (kind == 1 && level <= 0.003f) ok &= hue < 0.9; // what this is about
        }
    }
    // Lights standing before a wall, camera still and swaying: GSR 2 with upstream's cut of the
    // history at depth edges, and without it.
    for (const float sway : {0.0f, 0.3f}) {
        for (const bool still_samples : {false, true}) {
            double jumping[3]{};
            for (const int kind : {0, 1, 2}) {
                Scene3D s;
                s.lights = s.steps = true;
                s.sway = sway;
                s.no_jitter = still_samples;
                s.own_edges = kind == 1;
                jumping[kind] = Run(spv, s, 160, 90, 320, 180, 64, 0.0f, kind != 0, true).jumping;
            }
            std::printf("lights before the wall, sway %.1f, jitter %s: jumping TAAU %.2f %%, GSR 2 before "
                        "%.2f %%, now %.2f %%\n",
                        sway, still_samples ? "off" : "on ", jumping[0], jumping[1], jumping[2]);
            if (!still_samples) ok &= jumping[2] * 2 < jumping[1];
        }
    }
    // The game's one-point lines along a figure (not yet kept whole by either upscaler: told, not
    // asserted), and the longer history: less dancing, at what it costs the lines.
    for (const int kind : {0, 1, 2, 3}) {
        for (const float sway : {0.0f, 0.3f}) {
            Scene3D s;
            s.outline = true;
            s.sway = sway;
            s.own_edges = kind == 1;
            s.longer = kind == 3;
            const Result r = Run(spv, s, 160, 90, 320, 180, 64, 0.0f, kind != 0, true);
            const char* names[] = {"TAAU", "GSR 2 before", "GSR 2 now", "GSR 2 longer history"};
            std::printf("outline, %-20s sway %.1f: contrast kept light %3.0f %%, dark %3.0f %%; points over "
                        "a linear threshold %3.0f %%, %3.0f %%\n",
                        names[kind], sway, 100 * r.light_kept, 100 * r.dark_kept, 100 * r.light_line,
                        100 * r.dark_line);
        }
    }
    for (const float sway : {0.0f, 0.3f}) {
        Scene3D s;
        s.lights = s.steps = true;
        s.sway = sway;
        const double now = Run(spv, s, 160, 90, 320, 180, 64, 0.0f, true, true).jumping;
        s.longer = true;
        const double longer = Run(spv, s, 160, 90, 320, 180, 64, 0.0f, true, true).jumping;
        std::printf("lights before the wall, sway %.1f, GSR 2 with longer history: jumping %.2f %% -> %.2f %%\n",
                    sway, now, longer);
        ok &= longer < now;
    }
    // The replay of a recording (made here of the night scene): it reads, runs and tells the upscalers
    // and switches apart.
    {
        Scene3D s;
        s.lights = s.steps = true;
        s.sway = 0.3f;
        const std::string path = spv + "/night-record.bin";
        std::vector<ReplayResult> results;
        ok &= MakeRecording(s, path, 160, 90, 320, 180) && ReplayFile(spv, path, &results);
        if (!std::getenv("BB_KEEP_RECORD")) std::remove(path.c_str());
        // as before, now, edges=1, still=1, lerp=1, TAAU, FSR
        ok &= results.size() == 7 && results[1].jumping < results[0].jumping &&
              results[3].jumping <= results[1].jumping && results[5].jumping < results[0].jumping &&
              results[1].light_points > 20;
    }
    { // TAA (the Anti-aliasing row with the upscaler off): taau.comp with the scene drawn at the output's size.
        Scene3D still;
        const Result a = Run(spv, still, 320, 180, 320, 180, 48, 0.0f);
        // converged: it no longer changes from frame to frame, and its edges are nearer to the supersampled ones
        std::printf("TAA still: %.2f dB (one frame %.2f), edge error %.4f against %.4f without anti-aliasing, last two "
                    "frames %.1f dB\n",
                    a.taau, a.single, a.edge, a.edge_none, a.flicker);
        ok &= a.edge < 0.6 * a.edge_none && a.flicker > 40.0;
        Scene3D lines;
        lines.outline = true;
        const Result b = Run(spv, lines, 320, 180, 320, 180, 48, 0.0f);
        std::printf("TAA thin lines: light %.0f %%, dark %.0f %% shown, edge error %.4f against %.4f\n",
                    100 * b.light_line, 100 * b.dark_line, b.edge, b.edge_none);
        std::printf("  contrast kept: light %.2f, dark %.2f\n", b.light_kept, b.dark_kept);
        ok &= b.edge < 0.7 * b.edge_none && b.light_line > 0.9 && b.dark_kept > 0.6;
        for (float pan : {0.0f, 0.05f}) {
            Scene3D moving;
            moving.mover = 0.15f, moving.speed = pan;
            const Result c = Run(spv, moving, 320, 180, 320, 180, 48, 0.0f, false, true);
            std::printf("TAA moving figure, camera %s: trail error %.4f, inside %.4f, edge error %.4f against %.4f\n",
                        pan == 0.0f ? "still  " : "panning", c.trail, c.inside, c.edge, c.edge_none);
            // against one frame alone, which by definition leaves none (what is left of it is aliasing)
            moving.forget = true;
            const Result d = Run(spv, moving, 320, 180, 320, 180, 48, 0.0f, false, true);
            moving.forget = false;
            const Result e = Run(spv, moving, 320, 180, 320, 180, 48, 0.0f, false, true, true);
            std::printf("  one frame alone: trail %.4f, inside %.4f; with object vectors: trail %.4f, inside %.4f\n",
                        d.trail, d.inside, e.trail, e.inside);
            // camera still: no trail; panning, the upscalers' known share of one (docs/mt/upscale.md)
            ok &= c.edge < c.edge_none && c.trail < (pan == 0.0f ? 1.1 : 1.6) * d.trail;
        }
        ok &= TestMask(spv, 1280, 720, 1280, 720); // and the mask step at one size
    }
    ok &= TestMask(spv, 960, 540, 1920, 1080);  // performance
    ok &= TestMask(spv, 1280, 720, 1920, 1080); // quality
    const double rim_before = RimKept(spv, 0.0001f), rim_now = RimKept(spv, 0.04f);
    std::printf("a dim figure's one-point rim after the write back: %.0f %% of its points before, %.0f %% now\n",
                100 * rim_before, 100 * rim_now);
    ok &= rim_now > 0.99 && rim_before < 0.8;
    for (const bool strand : {false, true}) {
        for (const float speed : {0.0f, 1.0f, 3.0f}) {
            const Cover before = RunCover(spv, false, speed, strand), now = RunCover(spv, true, speed, strand);
            std::printf("path at %s, %.0f output points a frame: wrong %4.1f %% -> %4.1f %%, changed since the "
                        "frame before %4.1f %% -> %4.1f %%\n",
                        strand ? "a one-point strand" : "a figure's side ", speed, before.wrong, now.wrong,
                        before.changed, now.changed);
            ok &= now.wrong <= before.wrong * 0.9 && now.changed <= before.changed * 0.4;
        }
    }
    // No halo before bright ground with the side chosen over frames.
    ok &= TestMask(spv, 960, 540, 1920, 1080, true);
    ok &= TestMask(spv, 1280, 720, 1920, 1080, true);
    { // a cut (or a skipped frame): the first frame after it is that frame's own, as without coverage
        const Cover with = RunCover(spv, true, 0.0f, false, 20), without = RunCover(spv, false, 0.0f, false, 20);
        std::printf("first frame after a cut: wrong %.1f %% (without coverage %.1f %%)\n", with.wrong, without.wrong);
        ok &= with.wrong <= without.wrong * 1.05;
    }
    { // scene_path: one tone path for every point, or as drawn
        long set[3]{}, all[3]{};
        for (uint32_t path = 0; path < 3; ++path) RimKept(spv, 0.04f, path, &set[path], &all[path]);
        ok &= set[0] > 0 && set[0] < all[0] && set[1] == 0 && set[2] == all[2];
    }
    const double over = Overshoot(spv + "/scene_output.spv");
    std::printf("sharpening at colourful edges: brightest result %.3f times the brightest around it\n",
                over);
    ok &= over < 1.01;
    if (argc > 2) std::printf("the same with %s: %.3f times\n", argv[2], Overshoot(argv[2]));
    std::puts(ok ? "taau: ok" : "taau: FAILED");
    return ok ? 0 : 1;
}

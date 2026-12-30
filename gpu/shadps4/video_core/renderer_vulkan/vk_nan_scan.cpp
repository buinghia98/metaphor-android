// SPDX-License-Identifier: GPL-2.0-or-later
#include "video_core/renderer_vulkan/vk_nan_scan.h"

#include <array>
#include <bit>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "video_core/host_shaders/nan_scan_comp.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/renderer_vulkan/vk_shader_util.h"

namespace Vulkan {

namespace {
struct Push {
    u32 width, height;
    float limit;
    u32 small_image;
};

struct Result {
    u32 nans, infs, negatives, big, max_bits, pad[3];
    u32 first[8][4];
};

void Barrier(vk::CommandBuffer cmdbuf, const NanScan::Target& target, vk::ImageLayout from,
             vk::ImageLayout to) {
    const vk::ImageMemoryBarrier2 image{
        .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
        .srcAccessMask = vk::AccessFlagBits2::eMemoryWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
        .dstAccessMask = vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite,
        .oldLayout = from,
        .newLayout = to,
        .image = target.image,
        .subresourceRange = {vk::ImageAspectFlagBits::eColor, target.level, 1, target.layer, 1},
    };
    cmdbuf.pipelineBarrier2(
        vk::DependencyInfo{.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &image});
}
} // namespace

std::unique_ptr<NanScan> NanScan::Create(const Instance& instance, Scheduler& scheduler) {
    const char* env = std::getenv("BB_NAN_SCAN");
    if (!env || !*env) {
        return nullptr;
    }
    return std::make_unique<NanScan>(instance, scheduler, env);
}

bool NanScan::FloatFormat(vk::Format format) {
    switch (format) {
    case vk::Format::eR16Sfloat:
    case vk::Format::eR16G16Sfloat:
    case vk::Format::eR16G16B16A16Sfloat:
    case vk::Format::eR32Sfloat:
    case vk::Format::eR32G32Sfloat:
    case vk::Format::eR32G32B32A32Sfloat:
    case vk::Format::eB10G11R11UfloatPack32:
        return true;
    default:
        return false;
    }
}

NanScan::NanScan(const Instance& instance_, Scheduler& scheduler_, std::string trigger_)
    : instance{instance_}, scheduler{scheduler_}, trigger{std::move(trigger_)} {
    if (const char* env = std::getenv("BB_NAN_SCAN_LIMIT"); env && *env) {
        limit = std::strtof(env, nullptr);
    }
    const char* draws = std::getenv("BB_NAN_SCAN_DRAWS");
    draws_wanted = draws && draws[0] == '1';

    const auto device = instance.GetDevice();
    const std::array<vk::DescriptorSetLayoutBinding, 2> bindings{{
        {.binding = 0,
         .descriptorType = vk::DescriptorType::eSampledImage,
         .descriptorCount = 1,
         .stageFlags = vk::ShaderStageFlagBits::eCompute},
        {.binding = 1,
         .descriptorType = vk::DescriptorType::eStorageBuffer,
         .descriptorCount = 1,
         .stageFlags = vk::ShaderStageFlagBits::eCompute},
    }};
    set_layout = Check(device.createDescriptorSetLayoutUnique({
        .flags = vk::DescriptorSetLayoutCreateFlagBits::ePushDescriptorKHR,
        .bindingCount = static_cast<u32>(bindings.size()),
        .pBindings = bindings.data(),
    }));
    const vk::PushConstantRange range{.stageFlags = vk::ShaderStageFlagBits::eCompute,
                                      .offset = 0,
                                      .size = sizeof(Push)};
    pipeline_layout = Check(device.createPipelineLayoutUnique({
        .setLayoutCount = 1,
        .pSetLayouts = &*set_layout,
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &range,
    }));
    const auto module = CompileSPV(NAN_SCAN_COMP, device);
    pipeline = CreateComputePipeline(device, module, *pipeline_layout);
    device.destroyShaderModule(module);
    static_assert(sizeof(Result) <= SlotStride);
    results = std::make_unique<VideoCore::Buffer>(instance, 0, u64(MaxSlots) * SlotStride,
                                                  VideoCore::MemoryType::HostCached,
                                                  "NaN scan results");
    std::printf("NanScan: on, waiting for %s (limit %g, per draw %s)\n", trigger.c_str(), limit,
                draws_wanted ? "yes" : "no");
}

NanScan::~NanScan() = default;

void NanScan::OnDraw(bool display_target) {
    if (!display_target && display_before) {
        NewFrame();
    }
    display_before = display_target;
}

void NanScan::NewFrame() {
    if (scanning) {
        scheduler.EndRendering(); // the last pass is scanned now (OnPassEnd)
        scanning = false;
        pass_open = pass_split = false;
        scheduler.Record([](vk::CommandBuffer cmdbuf) {
            const vk::MemoryBarrier2 to_host{
                .srcStageMask = vk::PipelineStageFlagBits2::eComputeShader,
                .srcAccessMask = vk::AccessFlagBits2::eShaderWrite,
                .dstStageMask = vk::PipelineStageFlagBits2::eHost,
                .dstAccessMask = vk::AccessFlagBits2::eHostRead,
            };
            cmdbuf.pipelineBarrier2(
                vk::DependencyInfo{.memoryBarrierCount = 1, .pMemoryBarriers = &to_host});
        });
        std::printf("NanScan: frame recorded (%zu images%s, %u left out), waiting for the GPU\n",
                    records.size(), per_draw ? ", per draw" : "", dropped);
        scheduler.DeferOperation(
            [this, taken = std::move(records), was_per_draw = per_draw]() mutable {
                Report(std::move(taken), was_per_draw);
                busy.store(false, std::memory_order_release);
            });
        records.clear();
        return;
    }
    if (busy.load(std::memory_order_acquire)) {
        return;
    }
    const bool draws_frame = draws_pending.exchange(false, std::memory_order_acq_rel);
    if (!draws_frame && std::remove(trigger.c_str()) != 0) {
        return;
    }
    per_draw = draws_frame;
    scanning = true;
    busy.store(true, std::memory_order_relaxed);
    next_slot = order = dropped = 0;
    records.clear();
    pass_open = pass_split = false;
    scheduler.EndRendering();
    scheduler.Record([buffer = results->Handle()](vk::CommandBuffer cmdbuf) {
        cmdbuf.fillBuffer(buffer, 0, u64(MaxSlots) * SlotStride, 0);
        const vk::MemoryBarrier2 cleared{
            .srcStageMask = vk::PipelineStageFlagBits2::eClear,
            .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
            .dstStageMask = vk::PipelineStageFlagBits2::eComputeShader,
            .dstAccessMask = vk::AccessFlagBits2::eShaderRead | vk::AccessFlagBits2::eShaderWrite,
        };
        cmdbuf.pipelineBarrier2(
            vk::DependencyInfo{.memoryBarrierCount = 1, .pMemoryBarriers = &cleared});
    });
    std::printf("NanScan: scanning one frame%s\n", per_draw ? " per draw" : "");
}

void NanScan::BeforePass(bool new_pass, u64 vs, u64 ps, const Targets& targets) {
    if (!new_pass || !per_draw) {
        return;
    }
    const bool goes_on = pass_split && vs == last_vs && ps == last_ps;
    // What the images held before the pass, so that the first draw can be told from it.
    if (!goes_on && !targets.empty() &&
        bad.contains({vs, ps, targets[0].format, targets[0].width, targets[0].height})) {
        for (const auto& target : targets) {
            if (!target.cleared) {
                Scan(target, {.draws = 0, .vs = vs, .ps = ps, .baseline = true});
            }
        }
    }
}

bool NanScan::AfterDraw(u64 vs, u64 ps, const Targets& targets, bool new_pass) {
    // The same pass goes on after our cut when the attachments are the same ones.
    const bool goes_on = pass_split && targets.size() == pass_targets.size() &&
                         !targets.empty() && targets[0].image == pass_targets[0].image &&
                         targets[0].level == pass_targets[0].level &&
                         targets[0].layer == pass_targets[0].layer;
    if (!pass_open || new_pass) {
        if (!goes_on) {
            pass_vs = vs;
            pass_ps = ps;
            pass_draws = 0;
        }
        pass_targets = targets;
        pass_open = true;
    }
    pass_split = false;
    ++pass_draws;
    last_vs = vs;
    last_ps = ps;
    if (!per_draw || pass_targets.empty() ||
        !bad.contains({pass_vs, pass_ps, pass_targets[0].format, pass_targets[0].width,
                       pass_targets[0].height})) {
        return false;
    }
    pass_split = true;
    return true;
}

void NanScan::OnPassEnd() {
    if (!scanning || !pass_open) {
        return;
    }
    pass_open = false;
    // Per-draw mode scans only the passes it cuts.
    if (per_draw && !pass_split) {
        return;
    }
    const u32 number = per_draw && pass_draws > 1 ? order : ++order;
    for (const auto& target : pass_targets) {
        Scan(target, {.order = number,
                      .draws = pass_draws,
                      .draw_index = pass_draws,
                      .vs = per_draw ? last_vs : pass_vs,
                      .ps = per_draw ? last_ps : pass_ps});
    }
}

void NanScan::OnDispatch(u64 cs, const Targets& targets) {
    if (!scanning || per_draw || targets.empty()) {
        return;
    }
    const u32 number = ++order;
    for (const auto& target : targets) {
        Scan(target, {.order = number, .cs = cs});
    }
}

void NanScan::Scan(const Target& target, Record record) {
    if (next_slot == MaxSlots) {
        ++dropped;
        return;
    }
    record.target = target;
    record.per_draw = per_draw;
    record.slot = next_slot;
    if (target.proxy) {
        records.push_back(record);
        return;
    }
    ++next_slot;
    records.push_back(record);

    const auto device = instance.GetDevice();
    const vk::ImageViewUsageCreateInfo usage{.usage = vk::ImageUsageFlagBits::eSampled};
    const vk::ImageView view = Check(device.createImageView({
        .pNext = &usage,
        .image = target.image,
        .viewType = vk::ImageViewType::e2D,
        .format = target.format,
        .subresourceRange = {vk::ImageAspectFlagBits::eColor, target.level, 1, target.layer, 1},
    }));
    const bool move = target.layout == vk::ImageLayout::eColorAttachmentOptimal;
    const vk::ImageLayout read =
        move ? vk::ImageLayout::eShaderReadOnlyOptimal : target.layout;
    const Push push{target.width, target.height, limit,
                    u32(target.width <= 64 && target.height <= 64)};
    const u64 offset = u64(record.slot) * SlotStride;
    scheduler.Record([this, target, view, read, push, offset](vk::CommandBuffer cmdbuf) {
        Barrier(cmdbuf, target, target.layout, read);
        const vk::DescriptorImageInfo image_info{.imageView = view, .imageLayout = read};
        const vk::DescriptorBufferInfo buffer_info{results->Handle(), offset, sizeof(Result)};
        const std::array<vk::WriteDescriptorSet, 2> writes{{
            {.dstBinding = 0,
             .descriptorCount = 1,
             .descriptorType = vk::DescriptorType::eSampledImage,
             .pImageInfo = &image_info},
            {.dstBinding = 1,
             .descriptorCount = 1,
             .descriptorType = vk::DescriptorType::eStorageBuffer,
             .pBufferInfo = &buffer_info},
        }};
        cmdbuf.bindPipeline(vk::PipelineBindPoint::eCompute, *pipeline);
        cmdbuf.pushDescriptorSetKHR(vk::PipelineBindPoint::eCompute, *pipeline_layout, 0, writes);
        cmdbuf.pushConstants(*pipeline_layout, vk::ShaderStageFlagBits::eCompute, 0, sizeof(push),
                             &push);
        cmdbuf.dispatch((push.width + 63) / 64, (push.height + 63) / 64, 1);
        Barrier(cmdbuf, target, read, target.layout);
    });
    scheduler.DeferOperation([device, view] { device.destroyImageView(view); });
}

void NanScan::Report(std::vector<Record> taken, bool was_per_draw) {
    results->Invalidate(0, u64(MaxSlots) * SlotStride);
    std::set<Key> found;
    std::map<std::pair<u64, u32>, std::array<u32, 3>> last; // image -> NaN, Inf, big
    std::set<u64> blamed;
    u32 bad_lines = 0;
    for (const auto& record : taken) {
        const auto& target = record.target;
        const std::string format = vk::to_string(target.format);
        if (target.proxy) {
            std::printf("NanScan: #%u ps %016llx target %#llx %s: an upscaler proxy, not read "
                        "(set the upscaler to none)\n",
                        record.order, (unsigned long long)record.ps,
                        (unsigned long long)target.address, format.c_str());
            continue;
        }
        Result r;
        std::memcpy(&r, results->mapped_data.data() + u64(record.slot) * SlotStride, sizeof(r));
        const bool is_bad = r.nans || r.infs || r.big;
        const std::pair<u64, u32> image{target.address, target.level << 16 | target.layer};
        std::string note;
        if (was_per_draw) {
            const std::array<u32, 3> now{r.nans, r.infs, r.big};
            auto& before = last[image];
            const bool grew = now[0] > before[0] || now[1] > before[1] || now[2] > before[2];
            const bool changed = now != before;
            before = now;
            if (record.baseline) {
                if (!is_bad) {
                    continue;
                }
                note = " (before the pass)";
            } else if (!changed) {
                continue;
            } else if (grew && blamed.insert(target.address).second) {
                note = " <-- first draw that adds bad texels to this image";
            }
        }
        std::string who;
        char text[96];
        if (record.cs) {
            std::snprintf(text, sizeof(text), "dispatch cs %016llx", (unsigned long long)record.cs);
        } else if (was_per_draw && !record.baseline) {
            std::snprintf(text, sizeof(text), "draw %u vs %016llx ps %016llx", record.draw_index,
                          (unsigned long long)record.vs, (unsigned long long)record.ps);
        } else {
            std::snprintf(text, sizeof(text), "pass vs %016llx ps %016llx draws %u",
                          (unsigned long long)record.vs, (unsigned long long)record.ps,
                          record.draws);
        }
        std::printf("NanScan: #%u %s target %#llx mip %u layer %u %s %ux%u nan %u inf %u neg %u "
                    "big %u max %g%s%s\n",
                    record.order, text, (unsigned long long)target.address, target.level,
                    target.layer, format.c_str(), target.width, target.height, r.nans, r.infs,
                    r.negatives, r.big, std::bit_cast<float>(r.max_bits),
                    is_bad ? " BAD" : "", note.c_str());
        if (target.width <= 64 && target.height <= 64) {
            const u32 count = std::min(8u, target.width * target.height);
            std::string values;
            for (u32 i = 0; i < count; ++i) {
                std::snprintf(text, sizeof(text), " (%g %g %g %g)",
                              std::bit_cast<float>(r.first[i][0]),
                              std::bit_cast<float>(r.first[i][1]),
                              std::bit_cast<float>(r.first[i][2]),
                              std::bit_cast<float>(r.first[i][3]));
                values += text;
            }
            std::printf("NanScan: #%u first texels%s\n", record.order, values.c_str());
        }
        if (is_bad) {
            ++bad_lines;
            if (!record.cs && record.draws > 1) {
                found.insert({record.vs, record.ps, target.format, target.width, target.height});
            }
        }
    }
    std::printf("NanScan: end of the frame%s, %u bad lines\n", was_per_draw ? " (per draw)" : "",
                bad_lines);
    std::fflush(stdout);
    if (draws_wanted && !was_per_draw && !found.empty()) {
        bad = std::move(found);
        draws_pending.store(true, std::memory_order_release);
        std::printf("NanScan: %zu bad passes with several draws are scanned per draw next\n",
                    bad.size());
    }
}

} // namespace Vulkan

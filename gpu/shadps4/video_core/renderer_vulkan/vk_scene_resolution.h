// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <array>
#include <memory>
#include <optional>
#include <tuple>
#include <functional>
#include <unordered_map>
#include <unordered_set>
#include "video_core/renderer_vulkan/scene_resolution.h"
#include "video_core/texture_cache/image.h"

namespace VideoCore { class TextureCache; }
namespace Vulkan {
class Instance;
class Runtime;
class Scheduler;

// Reduced raster targets, with native-size images retained for unmodified guest compute,
// integer texture loads, copies and CPU readbacks. All native access passes Runtime::Transit.
class SceneTargets {
public:
    SceneTargets(const Instance&, Scheduler&, Runtime&, VideoCore::TextureCache&);
    using Lookup = std::function<VideoCore::Image*(VideoCore::ImageId, u64)>;
    SceneTargets(const Instance&, Scheduler&, Runtime&, Lookup);
    ~SceneTargets();
    /// The size of the scene's proxies, and of those drawn after it (an upscaler's output below 1080p); one size
    /// when the second is not given.
    bool SetSize(SceneResolution::Size scene, std::optional<SceneResolution::Size> after = {});
    /// Which of the two the frame is at now. An image may have a proxy of each; its newest content is in one of
    /// them or in the native image (one place counts as written: the other is stale then).
    void SetPhase(bool after_scene);
    /// The size of the proxies being drawn now.
    SceneResolution::Size Size() const { return size; }
    bool Reduced() const { return size != SceneResolution::Size{}; }
    /// A reduced proxy can stand in for the image: a 1920x1080 scene target or, scaled by
    /// the same factor, a half-resolution (960x540) one (toggle SceneHalfRes).
    bool Eligible(const VideoCore::Image&) const;
    /// Eligible at the full scene size (1920x1080): the upscaler's inputs, the scene start.
    bool EligibleScene(const VideoCore::Image&) const;
    /// The proxy size of an eligible image: the scene size divided like the native size.
    SceneResolution::Size ProxySize(const VideoCore::Image&, u32 level = 0) const;
    struct Target {
        vk::Image image;
        vk::ImageView view;
        vk::ImageLayout layout;
        vk::ImageUsageFlags usage;
    };
    /// bbport: the whole single-level image is about to be overwritten: a proxy newer than it
    /// need not be written back first (Runtime::ClearImage).
    void NativeOverwrite(const VideoCore::Image&);
    /// bbport: whether attaching the image at the size being drawn would first copy its old content (a fill from
    /// the native image, or the other size's proxy back), and whether the native image is older than a proxy.
    /// A draw that replaces the whole target needs neither (Rasterizer::ReplacedTargets).
    [[nodiscard]] bool WouldCopy(const VideoCore::Image&, u32 level) const;
    [[nodiscard]] bool NativeStale(const VideoCore::Image&) const;
    /// `cleared`: the pass clears the proxy whole (its loadOp), so it is not filled from the
    /// native image, whose deferred clear the caller has taken.
    Target Attachment(VideoCore::ImageId, const VideoCore::ImageViewInfo&, bool cleared = false, bool writes = true);
    /// bbport: the proxy of `image` is about to be written by a compute pass or a transfer: it holds the newest
    /// content from then on (nothing is copied into it first: the caller writes all of it, or has Read() it).
    /// In General layout.
    Target Overwrite(VideoCore::ImageId, const VideoCore::ImageViewInfo&);
    Target Read(VideoCore::ImageId, const VideoCore::ImageViewInfo&,
                vk::PipelineStageFlags2 = vk::PipelineStageFlagBits2::eComputeShader,
                vk::AccessFlags2 = vk::AccessFlagBits2::eShaderRead);
    void NativeAccess(VideoCore::Image&, vk::AccessFlags2);
    /// PORT-PAD3: the newest content of a depth picture (not its stencil) into another of the same format, of any size
    /// and samples, by the nearest texel. `dst` is and stays a depth and stencil attachment. `rows`: so often, one below
    /// the other (`size` is that of one).
    void EnlargeDepth(VideoCore::ImageId, vk::Image dst, vk::Extent2D size, u32 samples, u32 rows = 1);
    /// The proxy of `image` for sampling when it holds the current content (else nullopt: the
    /// native image is current). Transitions only after other use (attachment, copy).
    /// Mipmapped targets have one proxy per level: views of one level only.
    std::optional<Target> SampleProxy(const VideoCore::Image& image,
                                      const VideoCore::ImageViewInfo& info);
    /// Whether SampleProxy would return the proxy of `image` for these levels.
    [[nodiscard]] bool ProxyCurrent(const VideoCore::Image& image, u32 level = 0,
                                    u32 levels = 1) const;
    /// SampleProxy for a view obtained before (valid while Generation() is unchanged): the
    /// layout to sample it in.
    vk::ImageLayout PrepareSample(const VideoCore::Image& image, u32 level = 0);
    /// Changes when proxies and their views are destroyed (SetSize).
    [[nodiscard]] u64 Generation() const noexcept {
        return generation;
    }
    /// Whether NativeAccess has work for this image (a reduced-size proxy exists).
    [[nodiscard]] bool Tracks(u64 image_uid) const {
        return !copying && tracked.contains(image_uid);
    }
    void ResolveAll();
    /// bbport: drops the proxies whose native image the texture cache no longer has (evicted while
    /// areas load); they were kept for good, their memory leaked over a session (upstream
    /// bloodborne_pc 0.6). Destroyed once the GPU is past the work recorded so far.
    void CleanupStaleEntries();
    bool debug = false; ///< BB_SCENE_DEBUG frame: print resolves and fills
private:
    struct Entry {
        VideoCore::ImageId source{};
        u64 uid = 0;
        u32 level = 0; ///< mip level of the native image this proxy stands for
        bool after = false; ///< of the size drawn after the scene
        VideoCore::UniqueImage image;
        std::vector<std::pair<VideoCore::ImageViewInfo, vk::UniqueImageView>> views;
        vk::ImageLayout layout = vk::ImageLayout::eUndefined;
        SceneResolution::Coherence state;
    };
    static constexpr u64 Key(u64 uid, u32 level, bool after) {
        return uid << 5 | level << 1 | u64(after);
    }
    /// The proxy of the other size, when two are in use; else null.
    Entry* Sibling(u64 uid, u32 level) const;
    /// The proxy holding the image's content for sampling: of the size being drawn, else the other; null: neither.
    Entry* Holder(u64 uid, u32 level) const;
    Entry& Get(VideoCore::ImageId, u32 level = 0, bool cleared = false);
    vk::ImageView View(Entry&, const VideoCore::Image&, const VideoCore::ImageViewInfo&);
    /// `why` (a literal) names the resolve in the profile: who asked for the native image.
    void Copy(Entry&, VideoCore::Image&, bool to_native, const char* why = nullptr);
    // Depth/stencil formats without blit support (D32S8 on RADV) are resampled by a
    // fullscreen draw writing gl_FragDepth and, with stencil export, the stencil value.
    vk::FormatFeatureFlags Features(vk::Format) const;
    bool Blittable(vk::Format) const;
    bool ShaderResampled(const VideoCore::Image&) const;
    void Resample(vk::Image src, vk::Image dst, const VideoCore::Image& original,
                  vk::Extent2D dst_size, bool with_stencil = true, u32 samples = 1, u32 rows = 1);
    vk::Pipeline ResamplePipeline(vk::Format, bool stencil, u32 samples);
    void CreateResampleResources();
    void Transition(Entry&, vk::ImageAspectFlags, vk::ImageLayout,
                    vk::PipelineStageFlags2, vk::AccessFlags2);
    const Instance& instance;
    Scheduler& scheduler;
    Runtime& runtime;
    Lookup lookup;
    SceneResolution::Size size; ///< of the phase the frame is at
    SceneResolution::Size sizes[2];
    bool phase = false; ///< after the scene, and the sizes differ
    std::unordered_map<u64, std::unique_ptr<Entry>> entries; ///< by Key(uid, level)
    std::unordered_set<u64> tracked; ///< uids with proxies
    bool copying = false;
    bool force_stencil_bits = false; ///< test the portable resampler on any driver
    u64 generation = 0;
    mutable std::unordered_map<vk::Format, vk::FormatFeatureFlags> format_features;
    mutable std::array<vk::FormatFeatureFlags, 256> format_table{};
    mutable std::array<bool, 256> format_known{};
    std::array<std::pair<u64, Entry*>, 8> recent{}; ///< last entries by Key
    u32 recent_next = 0;
    vk::UniqueShaderModule fs_tri_vert, depth_frag, depth_stencil_frag, stencil_bits_frag;
    vk::UniqueDescriptorSetLayout resample_set_layout;
    vk::UniquePipelineLayout resample_layout;
    std::vector<std::pair<std::tuple<vk::Format, bool, u32>, vk::UniquePipeline>> resample_pipelines;
};
} // namespace Vulkan

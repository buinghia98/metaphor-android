// SPDX-License-Identifier: GPL-2.0-or-later
// Part of test_taau_mac.cpp: a recording of the game's upscaler inputs (record_format.h) through
// GSR 2, TAAU and FSR 3.1. tests/replay_upscale.sh <file>. Recordings are the player's pictures:
// they stay out of the repository.
//
// What is told for each, over the second half of the recording:
//  - jumping: points that change by more than 12 of 255 from one output picture to the next, the
//    camera's and the things' motion taken along;
//  - thin lines: of the points where the reference has a line one or two points wide (light or dark),
//    the share where the output has at least half of its contrast.
// The reference is gathered from all frames' own samples at their jittered places, each moved along
// by the motion vectors to the last frame: right where the vectors are and nothing is revealed.
// The colours are shown with a curve whose exposure is taken from the first frame.

struct ReplayResult {
    double jumping = 0, change = 0, light = 0, dark = 0;
    size_t light_points = 0, dark_points = 0;
    bool ran = true;
};

struct ReplaySwitches {
    const char* name;
    int mode; // 0 GSR 2, 1 TAAU, 2 FSR 3.1
    bool exact = true, edges = false, still = false;
    float lerp = 0.25f;
};

static uint16_t ToHalf(float v) {
    uint32_t x;
    std::memcpy(&x, &v, 4);
    const uint32_t sign = x >> 16 & 0x8000, rest = x & 0x7fffffff;
    if (rest >= 0x47800000) return uint16_t(sign | (rest > 0x7f800000 ? 0x7e00 : 0x7c00));
    if (rest < 0x38800000) { // subnormal or zero
        const float a = std::fabs(v);
        return uint16_t(sign | uint32_t(std::lround(a * 16777216.0f)));
    }
    return uint16_t(sign | ((rest - 0x38000000 + 0x1000) >> 13));
}

static void UploadBytes(const Image& image, const Buffer& buffer, const void* from, size_t n) {
    std::memcpy(buffer.mapped, from, n);
    Copy(image, buffer, true);
}

static std::vector<float> ReadHalfPicture(const Image& image, const Buffer& buffer) {
    Copy(image, buffer, false);
    const uint16_t* h = reinterpret_cast<const uint16_t*>(buffer.mapped);
    std::vector<float> out(size_t(image.w) * image.h * 4);
    for (size_t i = 0; i < out.size(); ++i) out[i] = FromHalf(h[i]);
    return out;
}

struct Replay {
    const UpscaleRecord::Recording& rec;
    uint32_t w, h, ow, oh;
    UpscaleRecord::Sizes sizes;
    float exposure = 1.0f;

    explicit Replay(const UpscaleRecord::Recording& r)
        // BB_REPLAY_RATIO1=1: resolved at the size the scene was drawn at, as TAA does (no upscaling).
        : rec{r}, w{r.header.width}, h{r.header.height},
          ow{std::getenv("BB_REPLAY_RATIO1") ? r.header.width : r.header.out_width},
          oh{std::getenv("BB_REPLAY_RATIO1") ? r.header.height : r.header.out_height},
          sizes{UpscaleRecord::Sizes::Of(r.header)} {
        std::vector<float> levels;
        for (size_t i = 0; i < size_t(w) * h; i += 7) {
            const uint16_t* c = reinterpret_cast<const uint16_t*>(rec.bytes[0].data()) + i * 4;
            const float rgb[3] = {FromHalf(c[0]), FromHalf(c[1]), FromHalf(c[2])};
            levels.push_back(std::max(Luma(rgb), 0.0f));
        }
        std::nth_element(levels.begin(), levels.begin() + levels.size() / 2, levels.end());
        exposure = 0.18f / std::max(levels[levels.size() / 2], 1e-5f);
    }

    float Show(const float* c) const {
        const float l = std::max(Luma(c), 0.0f) * exposure;
        return 255.0f * std::pow(std::min(1.0f, l / (1.0f + l * 0.25f)), 1 / 2.2f);
    }
    const uint16_t* Color(size_t f) const { return reinterpret_cast<const uint16_t*>(rec.bytes[f].data()); }
    const uint8_t* Depth(size_t f) const { return rec.bytes[f].data() + sizes.color; }
    const uint8_t* Motion(size_t f) const { return Depth(f) + sizes.depth; }
    const uint8_t* Distance(size_t f) const { return Motion(f) + sizes.motion; }
    /// Previous minus current, render pixels, at a place of frame f's picture (0..1).
    void MotionAt(size_t f, float u, float v, float* m) const {
        const uint32_t x = std::min(uint32_t(std::max(u, 0.0f) * w), w - 1),
                       y = std::min(uint32_t(std::max(v, 0.0f) * h), h - 1);
        const uint16_t* t = reinterpret_cast<const uint16_t*>(Motion(f)) + (size_t(y) * w + x) * 2;
        m[0] = FromHalf(t[0]), m[1] = FromHalf(t[1]);
    }

    /// The reference's shown brightness at the last frame's output points.
    std::vector<float> Reference() const {
        std::vector<float> sum(size_t(ow) * oh * 3, 0.0f), weight(size_t(ow) * oh, 0.0f);
        const size_t last = rec.frames.size() - 1;
        for (size_t f = 0; f <= last; ++f) {
            const auto& frame = rec.frames[f];
            for (uint32_t y = 0; y < h; ++y)
                for (uint32_t x = 0; x < w; ++x) {
                    float u = (x + 0.5f - frame.jitter[0]) / w, v = (y + 0.5f - frame.jitter[1]) / h;
                    for (size_t k = f + 1; k <= last; ++k) {
                        float m[2];
                        MotionAt(k, u, v, m);
                        u -= m[0] / w, v -= m[1] / h;
                    }
                    const float px = u * ow - 0.5f, py = v * oh - 0.5f;
                    const uint16_t* c = Color(f) + (size_t(y) * w + x) * 4;
                    float rgb[3] = {FromHalf(c[0]), FromHalf(c[1]), FromHalf(c[2])};
                    for (float& k : rgb) k = std::max(k, 0.0f);
                    const float squash = 1.0f / (1.0f + Luma(rgb));
                    for (int j = int(std::floor(py)) - 0; j <= int(std::floor(py)) + 1; ++j)
                        for (int i = int(std::floor(px)) - 0; i <= int(std::floor(px)) + 1; ++i) {
                            if (i < 0 || j < 0 || i >= int(ow) || j >= int(oh)) continue;
                            const float dx = i - px, dy = j - py, wk = std::exp(-6.0f * (dx * dx + dy * dy));
                            const size_t at = size_t(j) * ow + i;
                            for (int k = 0; k < 3; ++k) sum[at * 3 + k] += rgb[k] * squash * wk;
                            weight[at] += wk;
                        }
                }
        }
        std::vector<float> out(size_t(ow) * oh, 0.0f);
        for (size_t i = 0; i < out.size(); ++i) {
            if (weight[i] <= 0) continue;
            float c[3] = {sum[i * 3] / weight[i], sum[i * 3 + 1] / weight[i], sum[i * 3 + 2] / weight[i]};
            const float back = 1.0f / std::max(1.0f - Luma(c), 1e-4f);
            for (float& k : c) k *= back;
            out[i] = Show(c);
        }
        return out;
    }

    /// Output points over a place where the last frame's mask is not the same all around: figures' edges.
    std::vector<uint8_t> MaskEdges() const {
        const size_t f = rec.frames.size() - 1;
        const uint32_t* m = reinterpret_cast<const uint32_t*>(Distance(f) + sizes.distance);
        std::vector<uint8_t> out(size_t(ow) * oh, 0);
        for (uint32_t y = 0; y < oh; ++y)
            for (uint32_t x = 0; x < ow; ++x) {
                const int cx = x * w / ow, cy = y * h / oh;
                const uint32_t mine = m[cy * w + cx] >> 16; // blue and alpha: what the tone mapping reads
                for (int j = -1; j <= 1; ++j)
                    for (int i = -1; i <= 1; ++i) {
                        const int tx = std::clamp(cx + i, 0, int(w) - 1), ty = std::clamp(cy + j, 0, int(h) - 1);
                        out[size_t(y) * ow + x] |= (m[ty * w + tx] >> 16 & 0x80f0) != (mine & 0x80f0);
                    }
            }
        return out;
    }

    /// The share of the reference's line points that `shown` has; light and dark apart.
    void Lines(const std::vector<float>& reference, const std::vector<float>& shown, ReplayResult& r,
               const std::vector<uint8_t>* only = nullptr) const {
        const int across[4][2] = {{1, 0}, {0, 1}, {1, 1}, {1, -1}};
        size_t light = 0, dark = 0, light_here = 0, dark_here = 0;
        for (uint32_t y = 2; y + 2 < oh; ++y)
            for (uint32_t x = 2; x + 2 < ow; ++x) {
                const size_t i = size_t(y) * ow + x;
                float best = 0;
                size_t a = 0, b = 0;
                for (const auto& d : across) {
                    const size_t p = size_t(y + 2 * d[1]) * ow + x + 2 * d[0],
                                 q = size_t(y - 2 * d[1]) * ow + x - 2 * d[0];
                    const float one = reference[i] - reference[p], two = reference[i] - reference[q];
                    if (one * two > 0 && std::min(std::fabs(one), std::fabs(two)) > std::fabs(best)) {
                        best = one > 0 ? std::min(one, two) : std::max(one, two);
                        a = p, b = q;
                    }
                }
                if (std::fabs(best) <= 20.0f || (only && !(*only)[i])) continue;
                const float mine = shown[i] - (shown[a] + shown[b]) * 0.5f;
                const bool here = mine * best > 0 && std::fabs(mine) >= std::fabs(best) * 0.5f;
                if (best > 0) ++light, light_here += here;
                else ++dark, dark_here += here;
            }
        r.light_points = light, r.dark_points = dark;
        r.light = light ? 100.0 * light_here / light : 0;
        r.dark = dark ? 100.0 * dark_here / dark : 0;
    }
};

#ifdef WITH_FSR
static FfxVkPortableImage FsrImage(const Image& image, VkImageAspectFlags aspect,
                                   FfxVkPortableResourceState state) {
    FfxVkPortableImage d{};
    d.structSize = sizeof(d);
    d.image = image.image;
    d.format = image.format;
    d.extent = {image.w, image.h};
    d.mipCount = d.arrayLayers = 1;
    d.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
              VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    d.aspect = aspect;
    d.state = state;
    return d;
}
#endif

// BB_REPLAY_DUMP=<folder>: pictures as PPM files (the player's: never into the repository).
static const char* DumpFolder() { return std::getenv("BB_REPLAY_DUMP"); }
static void Dump(const std::string& name, const Replay& r, const float* rgba, uint32_t w, uint32_t h) {
    std::FILE* f = std::fopen((std::string(DumpFolder()) + "/" + name + ".ppm").c_str(), "wb");
    if (!f) return;
    std::fprintf(f, "P6\n%u %u\n255\n", w, h);
    for (size_t i = 0; i < size_t(w) * h; ++i) {
        unsigned char px[3];
        for (int k = 0; k < 3; ++k) {
            const float c = std::max(rgba[i * 4 + k], 0.0f) * r.exposure;
            px[k] = static_cast<unsigned char>(255.0f * std::pow(std::min(1.0f, c / (1 + c * 0.25f)), 1 / 2.2f));
        }
        std::fwrite(px, 1, 3, f);
    }
    std::fclose(f);
}
static std::vector<float> Halves(const void* from, size_t n) {
    std::vector<float> out(n);
    const uint16_t* h = static_cast<const uint16_t*>(from);
    for (size_t i = 0; i < n; ++i) out[i] = FromHalf(h[i]);
    return out;
}

/// The mask step (scene_sides.comp, scene_write.comp) on an upscaled picture, as the game's write back
/// does it; `unmix`: the edge pixels' colour made one side's.
static std::vector<float> WriteBack(const std::string& spv, const Replay& r, const Image& upscaled, size_t f,
                                    uint32_t mode, std::vector<uint8_t>* bits = nullptr) {
    const uint32_t w = r.w, h = r.h, ow = r.ow, oh = r.oh;
    const Pass sides = MakeKinds(spv + "/scene_sides.spv", "Ss", 4);
    const Pass write = MakeKinds(spv + "/scene_write.spv", "SsSSsSSsS", 32);
    const Image differs = MakeImage(VK_FORMAT_R8_UNORM, w, h), mask = MakeImage(VK_FORMAT_R8G8B8A8_UNORM, w, h);
    const Image color = MakeImage(VK_FORMAT_R16G16B16A16_SFLOAT, w, h);
    const Image full = MakeImage(VK_FORMAT_R8G8B8A8_UNORM, ow, oh), one = MakeImage(VK_FORMAT_R16G16B16A16_SFLOAT, ow, oh);
    const Buffer up = MakeBuffer(size_t(w) * h * 8), down = MakeBuffer(size_t(ow) * oh * 8);
    UploadBytes(color, up, r.Color(f), r.sizes.color);
    UploadBytes(mask, up, r.Distance(f) + r.sizes.distance, r.sizes.mask);
    struct {
        float sharpness;
        uint32_t alpha_from_reduced;
        float jitter[2];
        uint32_t mask_mode;
        float light, apart_from;
        uint32_t frame;
    } push{0.0f, 1u, {r.rec.frames[f].jitter[0], r.rec.frames[f].jitter[1]}, mode == 2 ? 2u : mode == 3 ? 2u : 1u,
           3.0f, mode == 3 ? 0.0001f : 0.04f, 0u};
    const uint32_t nothing = 0;
    Dispatch(sides, {&mask, &differs}, &nothing, sizeof(nothing), w, h);
    Dispatch(write, {&upscaled, &one, &color, &mask, &full, &differs, &NoCover(), &NoCover(), &NoCover()}, &push, sizeof(push), ow, oh);
    if (bits) {
        const Buffer m = MakeBuffer(size_t(ow) * oh * 4);
        Copy(full, m, false);
        bits->resize(size_t(ow) * oh);
        for (size_t p = 0; p < bits->size(); ++p) (*bits)[p] = reinterpret_cast<const uint8_t*>(m.mapped)[p * 4 + 3] >> 3 & 1;
    }
    return ReadHalfPicture(one, down);
}

/// The tone mapping's side the write back gives each point, over all frames, on the upscaled
/// pictures `up` wrote: at figures' edges the share that changes from one frame to the next (motion
/// taken along) and the share that is a tooth of a saw (not as the points two to its left and right,
/// or above and below, while those two agree). Without and with the side gathered over frames.
struct PathPicture {
    const Replay& r;
    Pass sides, write;
    Image differs, mask, color, motion, full, one, history[2];
    Buffer up, bits;
    std::vector<uint8_t> last;
    double changed = 0, teeth = 0;
    size_t counted = 0, compared = 0;
    bool covering;

    PathPicture(const std::string& spv, const Replay& r_, bool covering_)
        : r{r_}, sides{MakeKinds(spv + "/scene_sides.spv", "Ss", 4)},
          write{MakeKinds(spv + "/scene_write.spv", "SsSSsSSsS", 32)},
          differs{MakeImage(VK_FORMAT_R8_UNORM, r.w, r.h)}, mask{MakeImage(VK_FORMAT_R8G8B8A8_UNORM, r.w, r.h)},
          color{MakeImage(VK_FORMAT_R16G16B16A16_SFLOAT, r.w, r.h)},
          motion{MakeImage(VK_FORMAT_R16G16_SFLOAT, r.w, r.h)},
          full{MakeImage(VK_FORMAT_R8G8B8A8_UNORM, r.ow, r.oh)},
          one{MakeImage(VK_FORMAT_R16G16B16A16_SFLOAT, r.ow, r.oh)},
          history{MakeImage(VK_FORMAT_R8G8B8A8_UNORM, r.ow, r.oh), MakeImage(VK_FORMAT_R8G8B8A8_UNORM, r.ow, r.oh)},
          up{MakeBuffer(size_t(r.w) * r.h * 8)}, bits{MakeBuffer(size_t(r.ow) * r.oh * 4)}, covering{covering_} {}

    void Frame(const Image& upscaled, size_t f) {
        const uint32_t w = r.w, h = r.h, ow = r.ow, oh = r.oh;
        UploadBytes(color, up, r.Color(f), r.sizes.color);
        UploadBytes(motion, up, r.Motion(f), r.sizes.motion);
        UploadBytes(mask, up, r.Distance(f) + r.sizes.distance, r.sizes.mask);
        struct {
            float sharpness;
            uint32_t alpha_from_reduced;
            float jitter[2];
            uint32_t mask_mode;
            float light, apart_from;
            uint32_t frame;
        } push{0.0f, 1u, {r.rec.frames[f].jitter[0], r.rec.frames[f].jitter[1]}, 2u, 3.0f, 0.04f,
               covering ? uint32_t(f + 1) : 0u};
        const uint32_t nothing = 0;
        Dispatch(sides, {&mask, &differs}, &nothing, sizeof(nothing), w, h);
        Dispatch(write, {&upscaled, &one, &color, &mask, &full, &differs, &history[(f + 1) & 1], &history[f & 1], &motion},
                 &push, sizeof(push), ow, oh);
        Copy(full, bits, false);
        std::vector<uint8_t> now(size_t(ow) * oh);
        for (size_t p = 0; p < now.size(); ++p) now[p] = reinterpret_cast<const uint8_t*>(bits.mapped)[p * 4 + 3] >> 3 & 1;
        if (f > r.rec.frames.size() / 2 && !last.empty()) {
            const uint32_t* m = reinterpret_cast<const uint32_t*>(r.Distance(f) + r.sizes.distance);
            for (uint32_t y = 2; y + 2 < oh; ++y)
                for (uint32_t x = 2; x + 2 < ow; ++x) {
                    const int cx = x * w / ow, cy = y * h / oh;
                    bool edge = false; // the mask's bit (alpha & 8) is not one around this place
                    for (int j = -1; j <= 1 && !edge; ++j)
                        for (int k = -1; k <= 1; ++k)
                            edge |= (m[std::clamp(cy + j, 0, int(h) - 1) * w + std::clamp(cx + k, 0, int(w) - 1)] >> 27 & 1) !=
                                    (m[cy * w + cx] >> 27 & 1);
                    if (!edge) continue;
                    const size_t p = size_t(y) * ow + x;
                    ++counted;
                    teeth += (now[p - 2] == now[p + 2] && now[p] != now[p - 2]) ||
                             (now[p - 2 * ow] == now[p + 2 * ow] && now[p] != now[p - 2 * ow]);
                    float mv[2];
                    r.MotionAt(f, (x + 0.5f) / ow, (y + 0.5f) / oh, mv);
                    const int px = int(std::lround(x + mv[0] * ow / w)), py = int(std::lround(y + mv[1] * oh / h));
                    if (px < 0 || py < 0 || px >= int(ow) || py >= int(oh)) continue;
                    ++compared;
                    changed += now[p] != last[size_t(py) * ow + px];
                }
        }
        last = std::move(now);
    }
};

// (mode 0 none of this, 2 the write back as it is, 3 with every edge unmixed as before)
static ReplayResult RunReplay(const std::string& spv, const Replay& r, const std::vector<float>& reference,
                              const ReplaySwitches& sw) {
    const uint32_t w = r.w, h = r.h, ow = r.ow, oh = r.oh;
    const Pass moved_pass = MakePass(spv + "/scene_moved.spv", 4, 2, 24);
    const Pass convert_pass = MakeConvert(spv + "/gsr2_convert.spv");
    const Pass gsr_pass = MakePass(spv + "/gsr2_upscale.spv", 3, 2, 64);
    const Pass taau_pass = MakePass(spv + "/taau.spv", 6, 2, 32);
    const Pass output_pass = MakePass(spv + "/scene_output.spv", 4, 1, 8);
    const Image color = MakeImage(VK_FORMAT_R16G16B16A16_SFLOAT, w, h);
    const Image depth = MakeImage(VK_FORMAT_R32_SFLOAT, w, h), depth01 = MakeImage(VK_FORMAT_R32_SFLOAT, w, h);
    const Image motion = MakeImage(VK_FORMAT_R16G16_SFLOAT, w, h), distance = MakeImage(VK_FORMAT_R16G16_SFLOAT, w, h);
    const Image moved = MakeImage(VK_FORMAT_R8_UNORM, w, h);
    const Image keep[2] = {MakeImage(VK_FORMAT_R16G16_SFLOAT, w, h), MakeImage(VK_FORMAT_R16G16_SFLOAT, w, h)};
    const Image history[2] = {MakeImage(VK_FORMAT_R16G16B16A16_SFLOAT, ow, oh),
                              MakeImage(VK_FORMAT_R16G16B16A16_SFLOAT, ow, oh)};
    const Image aux[2] = {MakeImage(VK_FORMAT_R16G16B16A16_SFLOAT, ow, oh),
                          MakeImage(VK_FORMAT_R16G16B16A16_SFLOAT, ow, oh)};
    const Image out = MakeImage(VK_FORMAT_R16G16B16A16_SFLOAT, ow, oh);
    const Image mdc = MakeImage(VK_FORMAT_R16G16B16A16_SFLOAT, w, h);
    const Image ycocg = MakeImage(VK_FORMAT_R32_UINT, w, h);
    const Buffer up = MakeBuffer(size_t(w) * h * 8), down = MakeBuffer(size_t(ow) * oh * 8);
    ReplayResult result;
#ifdef WITH_FSR
    FfxVkPortableUpscaleContext* fsr = nullptr;
#endif
    std::vector<float> depth_linear(size_t(w) * h), last, shown;
    float previous_jitter[2]{};
    uint32_t current = 0;
    size_t counted = 0;
    std::unique_ptr<PathPicture> paths[2];
    if (r.rec.frames[0].has_mask)
        for (int k = 0; k < 2; ++k) paths[k] = std::make_unique<PathPicture>(spv, r, k == 1);
    for (size_t f = 0; f < r.rec.frames.size(); ++f) {
        const auto& m = r.rec.frames[f];
        const bool reset = f == 0 || m.reset;
        UploadBytes(color, up, r.Color(f), r.sizes.color);
        UploadBytes(depth, up, r.Depth(f), r.sizes.depth);
        UploadBytes(motion, up, r.Motion(f), r.sizes.motion);
        UploadBytes(distance, up, r.Distance(f), r.sizes.distance);
        const float* d = reinterpret_cast<const float*>(r.Depth(f));
        for (size_t i = 0; i < depth_linear.size(); ++i) depth_linear[i] = m.reversed ? 1.0f - d[i] : d[i];
        UploadBytes(depth01, up, depth_linear.data(), depth_linear.size() * 4);
        const uint32_t previous = current ^ 1;
        const bool guard = m.moved_guard;
        if (guard) {
            struct {
                float jitter[2], previous_jitter[2];
                uint32_t reset, use_title;
            } push{{m.jitter[0], m.jitter[1]}, {previous_jitter[0], previous_jitter[1]}, reset, 0};
            Dispatch(moved_pass, {&distance, &motion, &keep[previous], &motion, &moved, &keep[current]},
                     &push, sizeof(push), w, h);
        }
        previous_jitter[0] = m.jitter[0], previous_jitter[1] = m.jitter[1];
        const float tangent = 1.0f / std::max(std::fabs(m.projection[5]), 1e-3f);
        if (sw.mode == 0) {
            struct {
                uint32_t render[2], display[2];
                float render_rcp[2], display_rcp[2], jitter[2], pre_exposure, fov_h, min_lerp;
                uint32_t same_camera, reset, history_filter;
            } g{{w, h}, {ow, oh}, {1.0f / w, 1.0f / h}, {1.0f / ow, 1.0f / oh}, {m.jitter[0], m.jitter[1]},
                1.0f, tangent * w / h, sw.lerp, 1u, reset, 0u};
            auto c = g;
            c.history_filter = (guard ? 1u : 0u) | (sw.exact ? 2u : 0u) | (sw.edges ? 4u : 0u);
            g.history_filter = 1u | (sw.exact ? 2u : 0u) | (sw.still ? 4u : 0u);
            Dispatch(convert_pass, {&color, &depth01, &motion, &mdc, &ycocg, guard ? &moved : &motion},
                     &c, sizeof(c), w, h);
            Dispatch(gsr_pass, {&history[previous], &mdc, &ycocg, &out, &history[current]}, &g, sizeof(g),
                     ow, oh, 1u << 0 | 1u << 1);
        } else if (sw.mode == 1) {
            struct {
                float render[2], output[2], jitter[2];
                uint32_t reset, reactive;
            } push{{float(w), float(h)}, {float(ow), float(oh)}, {m.jitter[0], m.jitter[1]}, reset,
                      uint32_t(guard) | (w == ow ? 2u : 0u)}; // (one size: TAA)
            Dispatch(taau_pass, {&color, &motion, &distance, &history[previous], &aux[previous],
                                 guard ? &moved : &motion, &history[current], &aux[current]},
                     &push, sizeof(push), ow, oh, 1u << 3 | 1u << 4);
            const struct {
                float sharpness;
                uint32_t view;
            } op{0.0f, 0};
            Dispatch(output_pass, {&history[current], &motion, &aux[current], &distance, &out}, &op,
                     sizeof(op), ow, oh);
        } else {
#ifdef WITH_FSR
            FfxVkPortableUpscaleCreateInfo create{};
            create.structSize = sizeof(create);
            create.flags = FFX_VK_PORTABLE_CONTEXT_HDR_COLOR_INPUT | FFX_VK_PORTABLE_CONTEXT_AUTO_EXPOSURE |
                           (m.reversed ? FFX_VK_PORTABLE_CONTEXT_DEPTH_INVERTED : 0) |
                           (m.infinite ? FFX_VK_PORTABLE_CONTEXT_DEPTH_INFINITE : 0);
            create.maxRenderSize = {w, h};
            create.maxOutputSize = {ow, oh};
            if (!fsr) {
                FfxVkPortableDeviceInfo info{};
                info.structSize = sizeof(info);
                info.instance = vk_instance;
                info.physicalDevice = phys;
                info.device = dev;
                info.getDeviceProcAddr = vkGetDeviceProcAddr;
                info.queue = queue;
                info.queueFamilyIndex = 0;
                info.shaderFloat16Enabled = have_float16;
                info.subgroupSizeControlEnabled = VK_FALSE;
                info.synchronization2Enabled = VK_TRUE;
                info.shaderStorageImageWriteWithoutFormatEnabled = VK_TRUE;
                if (ffxVkPortableUpscaleContextCreate(&info, &create, &fsr) != FFX_VK_PORTABLE_OK) {
                    result.ran = false;
                    return result;
                }
            }
            bool failed = false;
            Submit([&](VkCommandBuffer cmd) {
                Barrier(cmd);
                FfxVkPortableUpscaleDispatchInfo info{};
                info.structSize = sizeof(info);
                info.commandBuffer = cmd;
                const auto read = FFX_VK_PORTABLE_RESOURCE_STATE_GENERIC_READ;
                info.color = FsrImage(color, VK_IMAGE_ASPECT_COLOR_BIT, read);
                info.depth = FsrImage(depth, VK_IMAGE_ASPECT_COLOR_BIT, read);
                info.motionVectors = FsrImage(motion, VK_IMAGE_ASPECT_COLOR_BIT, read);
                info.output = FsrImage(out, VK_IMAGE_ASPECT_COLOR_BIT,
                                       FFX_VK_PORTABLE_RESOURCE_STATE_UNORDERED_ACCESS);
                info.exposure.structSize = sizeof(info.exposure);
                info.reactiveMask.structSize = sizeof(info.reactiveMask);
                info.transparencyAndCompositionMask.structSize = sizeof(info.transparencyAndCompositionMask);
                if (guard) info.reactiveMask = FsrImage(moved, VK_IMAGE_ASPECT_COLOR_BIT, read);
                info.jitterOffset = {m.jitter[0], m.jitter[1]};
                info.motionVectorScale = {1.0f, 1.0f};
                info.renderSize = {w, h};
                info.outputSize = {ow, oh};
                info.frameTimeMilliseconds = m.frame_ms;
                info.preExposure = m.pre_exposure;
                info.cameraNear = m.near_plane;
                info.cameraFar = m.far_plane;
                info.cameraVerticalFovRadians = 2.0f * std::atan(tangent);
                info.viewSpaceToMeters = 1.0f;
                info.reset = reset ? VK_TRUE : VK_FALSE;
                info.frameId = f;
                failed = ffxVkPortableUpscaleContextRecordDispatch(fsr, &info) != FFX_VK_PORTABLE_OK;
                Barrier(cmd);
            });
            if (failed) {
                result.ran = false;
                return result;
            }
#else
            result.ran = false;
            return result;
#endif
        }
        current = previous;
        for (auto& p : paths)
            if (p) p->Frame(out, f);
        const std::vector<float> picture = ReadHalfPicture(out, down);
        if (DumpFolder() && f + 1 == r.rec.frames.size()) {
            std::string name = sw.name;
            for (char& c : name) c = std::isalnum(static_cast<unsigned char>(c)) ? c : '_';
            Dump("up_" + name, r, picture.data(), ow, oh);
            if (r.rec.frames[f].has_mask) {
                Dump("wb_" + name, r, WriteBack(spv, r, out, f, 2).data(), ow, oh);
                Dump("wbbefore_" + name, r, WriteBack(spv, r, out, f, 3).data(), ow, oh);
                std::vector<uint8_t> bits;
                WriteBack(spv, r, out, f, 2, &bits);
                std::vector<float> grey(bits.size() * 4);
                for (size_t p = 0; p < bits.size(); ++p)
                    grey[p * 4] = grey[p * 4 + 1] = grey[p * 4 + 2] = (bits[p] ? 4.0f : 0.02f) / r.exposure;
                Dump("path_" + name, r, grey.data(), ow, oh);
            }
        }
        shown.assign(size_t(ow) * oh, 0.0f);
        for (size_t i = 0; i < shown.size(); ++i) shown[i] = r.Show(&picture[i * 4]);
        if (f + 1 == r.rec.frames.size() && r.rec.frames[f].has_mask) {
            // The same lines at figures' edges, on the upscaled picture and after each write back.
            const std::vector<uint8_t> edges = r.MaskEdges();
            const char* names[] = {"upscaled", "written back", "as before"};
            const uint32_t modes[] = {0, 2, 3};
            for (int k = 0; k < 3; ++k) {
                const std::vector<float> c = k ? WriteBack(spv, r, out, f, modes[k]) : picture;
                std::vector<float> s2(size_t(ow) * oh);
                for (size_t p = 0; p < s2.size(); ++p) s2[p] = r.Show(&c[p * 4]);
                ReplayResult at;
                r.Lines(reference, s2, at, &edges);
                std::printf("    %-20s edges, %-9s light lines %3.0f %% of %zu, dark lines %3.0f %% of %zu\n",
                            sw.name, names[k], at.light, at.light_points, at.dark, at.dark_points);
            }
        }
        if (f > r.rec.frames.size() / 2 && !last.empty()) {
            size_t jumps = 0;
            double change = 0;
            for (uint32_t y = 0; y < oh; ++y)
                for (uint32_t x = 0; x < ow; ++x) {
                    float mv[2];
                    r.MotionAt(f, (x + 0.5f) / ow, (y + 0.5f) / oh, mv);
                    const float px = std::clamp(x + mv[0] * ow / w, 0.0f, float(ow - 1)),
                                py = std::clamp(y + mv[1] * oh / h, 0.0f, float(oh - 1));
                    const uint32_t x0 = uint32_t(px), y0 = uint32_t(py), x1 = std::min(x0 + 1, ow - 1),
                                   y1 = std::min(y0 + 1, oh - 1);
                    const float fx = px - x0, fy = py - y0;
                    const float then = (last[y0 * ow + x0] * (1 - fx) + last[y0 * ow + x1] * fx) * (1 - fy) +
                                       (last[y1 * ow + x0] * (1 - fx) + last[y1 * ow + x1] * fx) * fy;
                    const float diff = std::fabs(shown[size_t(y) * ow + x] - then);
                    change += diff;
                    jumps += diff > 12;
                }
            result.jumping += 100.0 * jumps / shown.size();
            result.change += change / shown.size();
            ++counted;
        }
        last = shown;
    }
#ifdef WITH_FSR
    if (fsr) ffxVkPortableUpscaleContextDestroy(fsr);
#endif
    if (counted) result.jumping /= counted, result.change /= counted;
    r.Lines(reference, shown, result);
    if (paths[0] && DumpFolder()) {
        std::string name = sw.name;
        for (char& c : name) c = std::isalnum(static_cast<unsigned char>(c)) ? c : '_';
        for (int k = 0; k < 2; ++k) {
            std::vector<float> grey(paths[k]->last.size() * 4);
            for (size_t p = 0; p < paths[k]->last.size(); ++p)
                grey[p * 4] = grey[p * 4 + 1] = grey[p * 4 + 2] = (paths[k]->last[p] ? 4.0f : 0.02f) / r.exposure;
            Dump(std::string(k ? "gathered_" : "single_") + name, r, grey.data(), ow, oh);
        }
    }
    if (paths[0])
        for (int k = 0; k < 2; ++k)
            std::printf("    %-20s tone path at figures' edges, %-18s changes %5.2f %% a frame, teeth %5.2f %%\n",
                        sw.name, k ? "gathered over frames" : "from one frame",
                        100.0 * paths[k]->changed / std::max<size_t>(paths[k]->compared, 1),
                        100.0 * paths[k]->teeth / std::max<size_t>(paths[k]->counted, 1));
    return result;
}

/// Prints the table; false when the file cannot be read.
static bool ReplayFile(const std::string& spv, const std::string& path, std::vector<ReplayResult>* results) {
    UpscaleRecord::Recording recording;
    if (!recording.Load(path) || recording.frames.size() < 2) {
        std::printf("replay: cannot read %s\n", path.c_str());
        return false;
    }
    const Replay r{recording};
    uint32_t gaps = 0;
    for (size_t i = 1; i < recording.frames.size(); ++i)
        gaps += recording.frames[i].frame != recording.frames[i - 1].frame + 1;
    float least = 0;
    for (size_t i = 0; i < size_t(r.w) * r.h * 4; ++i)
        least = std::min(least, FromHalf(r.Color(0)[i]));
    std::printf("replay: %zu frames %ux%u to %ux%u, %u gaps, reversed depth %u, moved guard %u, object "
                "motion %u, pre-exposure %g, lowest colour value %g\n",
                recording.frames.size(), r.w, r.h, r.ow, r.oh, gaps, recording.frames[0].reversed,
                recording.frames[0].moved_guard, recording.frames[0].object_motion,
                recording.frames[0].pre_exposure, least);
    const std::vector<float> reference = r.Reference();
    if (DumpFolder()) {
        for (size_t f = 0; f < recording.frames.size(); ++f) {
            const std::string n = std::to_string(f);
            Dump("in" + n, r, Halves(r.Color(f), size_t(r.w) * r.h * 4).data(), r.w, r.h);
            if (recording.frames[f].has_output)
                Dump("device" + n, r,
                     Halves(r.Distance(f) + r.sizes.distance + r.sizes.mask, size_t(r.ow) * r.oh * 4).data(),
                     r.ow, r.oh);
        }
    }
    const ReplaySwitches all[] = {
        {"GSR 2 as before", 0, false, true, false},
        {"GSR 2 now", 0, true, false, false},
        {"GSR 2 gsr2_edges=1", 0, true, true, false},
        {"GSR 2 gsr2_still=1", 0, true, false, true},
        {"GSR 2 gsr2_lerp=1", 0, true, false, false, 1.0f},
        {"TAAU", 1},
        {"FSR 3.1", 2},
    };
    for (const auto& sw : all) {
        const ReplayResult x = RunReplay(spv, r, reference, sw);
        if (results) results->push_back(x);
        if (!x.ran) {
            std::printf("  %-20s does not run here\n", sw.name);
            continue;
        }
        std::printf("  %-20s jumping %5.2f %%, change %5.2f, light lines %3.0f %% of %zu, dark lines %3.0f "
                    "%% of %zu\n",
                    sw.name, x.jumping, x.change, x.light, x.light_points, x.dark, x.dark_points);
    }
    return true;
}

/// A recording made of the test's own night scene, through the same file format.
static bool MakeRecording(const Scene3D& scene, const std::string& path, uint32_t w, uint32_t h,
                          uint32_t ow, uint32_t oh) {
    UpscaleRecord::Header header;
    header.width = w, header.height = h, header.out_width = ow, header.out_height = oh;
    const auto sizes = UpscaleRecord::Sizes::Of(header);
    std::vector<std::vector<uint8_t>> data;
    std::vector<UpscaleRecord::Picture> pictures;
    for (uint32_t f = 0; f < UpscaleRecord::Frames; ++f) {
        UpscaleRecord::Frame m;
        m.frame = f;
        m.reset = f == 0;
        m.moved_guard = 1;
        const uint32_t phases = JitterPhases(w, ow);
        m.jitter[0] = Halton(f % phases + 1, 2) - 0.5f, m.jitter[1] = Halton(f % phases + 1, 3) - 0.5f;
        const Mat4 p = scene.Proj();
        std::copy(p.begin(), p.end(), m.projection);
        const DepthRange range = RangeOf(p, {});
        m.near_plane = range.near_plane, m.far_plane = range.far_plane;
        m.reversed = range.reversed, m.infinite = range.infinite;
        data.emplace_back(sizes.Inputs(), 0);
        uint16_t* color = reinterpret_cast<uint16_t*>(data.back().data());
        float* depth = reinterpret_cast<float*>(data.back().data() + sizes.color);
        uint16_t* motion = reinterpret_cast<uint16_t*>(data.back().data() + sizes.color + sizes.depth);
        uint16_t* distance = motion + sizes.motion / 2;
        for (uint32_t y = 0; y < h; ++y)
            for (uint32_t x = 0; x < w; ++x) {
                float rgb[3], d = 0;
                scene.Trace(f, (x + 0.5f - m.jitter[0]) / w * 2 - 1, (y + 0.5f - m.jitter[1]) / h * 2 - 1,
                            rgb, &d);
                const size_t at = size_t(y) * w + x;
                for (int k = 0; k < 3; ++k) color[at * 4 + k] = ToHalf(rgb[k]);
                color[at * 4 + 3] = ToHalf(1);
                depth[at] = d;
                const float slid = f ? (scene.Shift(f) - scene.Shift(f - 1)) * w / 320.0f : 0.0f;
                motion[at * 2] = ToHalf(slid);
                const float away = std::fabs(p[11] / (d + p[10]));
                distance[at * 2] = ToHalf(away), distance[at * 2 + 1] = ToHalf(away);
            }
        pictures.push_back({m, nullptr});
    }
    for (size_t i = 0; i < data.size(); ++i) pictures[i].bytes = data[i].data();
    return UpscaleRecord::Write(path, header, pictures);
}

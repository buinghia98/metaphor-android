// SPDX-License-Identifier: GPL-2.0-or-later
// bbport: graphics settings that change while the game runs. The app writes bbport/graphics.state (key=value lines,
// the last one "end=1", written aside and renamed; BB_GRAPHICS_STATE_FILE); the presenting thread reads it twice a
// second. What the game was started with is BB_GRAPHICS_STATE_START, the same text: only a key the player changes from
// it is applied, so a BB_ variable set by hand stays until then. (tests/test_live.cpp)
#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <map>
#include <string>
#include <vector>

namespace BbLive {

/// Levers of the GPU's work, by hand in graphics.state (docs/mt/perf.md "The town at night"); -1: as started.
inline std::atomic<int> hidden_cull{-1};  ///< hidden draws left out (BB_HIDDEN_CULL)
inline std::atomic<int> shadow_cull{-1};  ///< casters beside the light left out (BB_SHADOW_CULL)
inline std::atomic<int> screen_shape{-1};    ///< 0: show 16:9 on a screen of another shape (bbport_output.h)
inline std::atomic<int> scene_overwrite{-1}; ///< 0: a scene target's old content is copied even under a whole draw
inline std::atomic<int> pass_winding{-1};    ///< 0: a full-screen strip with culling on is not proven to cover
inline std::atomic<int> depth_reads{-1};  ///< 0: a depth proxy only read is resolved as if it were written
inline std::atomic<int> distant_points{-1}; ///< camera tolerance of simpler models, hundredths of a raster point
inline std::atomic<int> shadow_texels{-1};  ///< shadow lists' tolerance, hundredths of a texel
inline std::atomic<int> scene_percent{-1};  ///< the scene's size under an upscaler, percent of 1920x1080 a side

/// The frame limit and VSync changed while the game runs (-1: as started). A new limit waits in fps_wanted until the
/// presenting thread takes it between two frames (Commit), so that every reader changes at that one point.
inline std::atomic<int> fps_wanted{-1};
inline std::atomic<int> fps_limit{-1};
inline std::atomic<int> vsync{-1};
/// The size of the final picture chosen while the game runs (width<<32 | height; 0: none waiting). The window takes it.
inline std::atomic<unsigned long long> screen{0};

/// "WxH" packed as `screen`; 0 when it is no size the output can have.
inline unsigned long long Size(const std::string& text) {
    unsigned long long w = 0, h = 0;
    std::size_t i = 0;
    for (; i < text.size() && text[i] >= '0' && text[i] <= '9' && w <= 16384; ++i) w = w * 10 + (text[i] - '0');
    if (i >= text.size() || text[i] != 'x') return 0;
    for (++i; i < text.size() && text[i] >= '0' && text[i] <= '9' && h <= 16384; ++i) h = h * 10 + (text[i] - '0');
    if (i != text.size() || w < 320 || h < 180 || w > 4096 || h > 4096) return 0;
    return w << 32 | h;
}

/// Texture quality chosen while the game runs: the guest's levels left out (-1: as started). The texture cache uploads
/// what is on the chip again, a little each frame (texture_cache.cpp FollowTextureQuality).
inline std::atomic<int> texture_skip{-1};
/// Distant models chosen while the game runs: 1 simpler, 0 exact (-1: as started; vk_mesh_lod.cpp).
inline std::atomic<int> simpler_models{-1};
/// Diagnosis of the upscaler path on a scene that is on screen (docs/mt/upscale.md): the mask step
/// and its colour made one-sided. -1: as started (BB_SCENE_MASK, BB_SCENE_UNMIX), 0 off, 1 on.
inline std::atomic<int> scene_mask{-1};
inline std::atomic<int> scene_unmix{-1};
/// A depth pre-pass opens the scene, so that it is drawn at the colour passes' size.
/// -1: BB_SCENE_PREPASS.
inline std::atomic<int> scene_prepass{-1};
/// From which linear luminance a texel is a light to the mask step; 0: never. -1: BB_SCENE_LIGHTS.
inline std::atomic<float> scene_lights{-1.0f};
/// How far apart an edge's two sides are before its colour is made one side's. -1: BB_SCENE_UNMIX_FROM.
inline std::atomic<float> scene_unmix_from{-1.0f};
/// Diagnosis: 1 every point on the tone mapping's exposure path, 2 every point past it; -1, 0: as drawn.
inline std::atomic<int> scene_path{-1};
/// The upscaler takes the tone mapping's output, not its input (docs/mt/upscale.md). -1: BB_SCENE_AFTER_TONE.
inline std::atomic<int> scene_after_tone{-1};
/// The mask step's side at edges by coverage gathered over frames. -1: BB_SCENE_EDGE_COVER.
inline std::atomic<int> scene_edge_cover{-1};
/// GSR 2's minLerpContribution (history kept outside the colour box where nothing moves), 0 to 1.
/// -1: BB_GSR2_MIN_LERP, else 0.25.
inline std::atomic<float> gsr2_lerp{-1.0f};
/// GSR 2 packs its colors so that dark ones keep their hue (-1: BB_GSR2_EXACT), and cuts its history
/// at depth edges as upstream does (-1: BB_GSR2_EDGES).
inline std::atomic<int> gsr2_exact{-1};
inline std::atomic<int> gsr2_edges{-1};
/// More history where nearly nothing moves. -1: BB_GSR2_STILL.
inline std::atomic<int> gsr2_still{-1};
/// PORT-PAD3 SGSR 1: where the game's SMAA is made. 1: on the small picture, before the upscale; 0: on the upscaled one;
/// 2: left out. -1: BB_SGSR_SMAA, else 1.
inline std::atomic<int> sgsr_smaa{-1};
/// PORT-PAD3: the game's SMAA drawn small reads its edges from the small picture they were drawn into. 0: from a copy
/// stretched to 1920x1080, as before (its searches then go wrong); 1: always; 2: only before SGSR 1.
/// -1: BB_SMAA_SMALL, else 2.
inline std::atomic<int> smaa_small{-1};
/// PORT-PAD3 FSR 3.1's velocityFactor (AMD's own constant is 1; 0 to 8). -1: BB_FSR_VELOCITY, else the built-in value.
inline std::atomic<float> fsr_velocity{-1.0f};
/// PORT-PAD3 diagnosis of FSR 3.1, bits: 1 without the HDR flag, 2 without auto exposure, 4 no moved guard,
/// 8 motion always 0, 16 AMD's debug view.
inline std::atomic<int> fsr_test{0};
/// The upscaler's texture detail bias in a title's scene passes; 0: none, as before.
inline std::atomic<int> scene_mip_bias{-1};
/// The figures' own motion vectors used by the upscaler; only where they were made at the start
/// (BB_SCENE_OBJECT_MOTION=1, metaphor.ini object_motion=1). -1: used, 0: not.
inline std::atomic<int> object_motion{-1};
/// PORT-PAD3 Native FG (upscale/vk_native_fg.h). -1: BB_NATIVE_FG (off), BB_NATIVE_FG_UI (1: under the interface),
/// BB_NATIVE_FG_VIEW (0; 1 sides, 2 vectors, 3 edges, 4 no interface, 5 interface, 7 generated only, 8 the real frame
/// through the generated one's path), BB_NATIVE_FG_RULES (bits).
inline std::atomic<int> native_fg{-1};
inline std::atomic<int> native_fg_ui{-1};
inline std::atomic<int> native_fg_view{-1};
inline std::atomic<int> native_fg_rules{-1};
/// Words floating in the scene move by their own depth in the generated frame (SGSR 1 and object motion only).
/// -1: BB_NATIVE_FG_WORDS (off).
inline std::atomic<int> native_fg_words{-1};
/// By hand, to look: how many interface draws count as scene (-1: the rule in vk_native_fg.cpp).
inline std::atomic<int> native_fg_skip{-1};
/// The interface as a layer of its own, filled by its own draws. -1: BB_NATIVE_FG_LAYER (0). 0 off, 1 the generated
/// frame takes it; to measure: 2 filled only, 3 filled and compared with the real frame, 4 as 1 and compared whole.
inline std::atomic<int> native_fg_layer{-1};
/// Words floating in the world and speech bubbles in a 1080p layer of their own, outside SGSR 1 and Native FG
/// (upscale/vk_world_layer.h). -1: BB_NATIVE_FG_WORLD (0). 0 off, 1 on, 2 with four samples a pixel.
inline std::atomic<int> native_fg_world{-1};
/// That layer in the generated frame: 1 drawn once more where it stands half-way (upscale/world_between.h), also after an
/// upscaler with a history; 0 as in the real frame; 2 as 1, places in the log. -1: BB_NATIVE_FG_WORLD_MOVE (1).
inline std::atomic<int> native_fg_world_move{-1};
/// Diagnosis of the shown pictures' order, bits (bb_order_probe.h). -1: BB_ORDER_TEST.
/// PORT-PAD3: pictures a second told to the app instead of the real rate; 0: none, -1: the real one.
inline std::atomic<int> pace_test{-1};
inline std::atomic<int> order_test{-1};
/// PORT-PAD3: the pad is read just in time (bb_input_live.h). -1: BB_INPUT_TIMING. 0 off, 1 on, 2-99 its reserve, 100+n: n ms after the slot.
inline std::atomic<int> input_timing{-1};
/// PORT-PAD3: Native FG leaves out a generated picture when more than so many stand at the app. -1: BB_NATIVE_FG_DRAIN. 0 off;
/// negative below that: once, by hand.
inline std::atomic<int> native_fg_drain{-1};
/// Pre-rendered films (bb_film_order.h), bits: 1 never an older picture after a newer one, 2 the game's frames moved off
/// the film's beat; -1: both. film_shift: milliseconds, once, by hand.
inline std::atomic<int> film_order{-1};
inline std::atomic<int> film_shift{0};
/// Figures that move by themselves are kept apart from what is behind them in the generated frame (nfg/resolve2.comp,
/// FIGURES); the rules' static candidate is not used then. -1: BB_NATIVE_FG_FIGURE (0). 0 off, 1 on.
inline std::atomic<int> native_fg_figure{-1};

/// Measuring on the device without a restart (docs/mt/perf.md "The city"). 1: the mesh lists' report every 5 s, who
/// writes GPU-written ranges, and one frame's passes and proxy copies named in the log. 0: off.
inline std::atomic<int> diagnose{0};
/// The G-buffer probe (vk_pass_probe.h Mode, the picture is wrong while on); -1: BB_PASS_PROBE(_FILE).
inline std::atomic<int> probe{-1};

/// The mesh lists' "written by the GPU" by the bytes written, not by their pages (docs/mt/perf.md "The city").
/// -1: BB_MESH_EXACT (off).
inline std::atomic<int> mesh_exact{-1};

/// The levels a texture quality leaves out; -1: not one of its names. "auto": `small_device` leaves out one.
inline int TextureSkip(const std::string& quality, bool small_device) {
    if (quality == "full") return 0;
    if (quality == "half") return 1;
    if (quality == "quarter") return 2;
    return quality == "auto" ? (small_device ? 1 : 0) : -1;
}

/// Counts changes of the two above, for readers that only act on a change.
inline std::atomic<unsigned> revision{0};

inline bool Commit() {
    const int wanted = fps_wanted.load(std::memory_order_acquire);
    if (wanted == fps_limit.load(std::memory_order_relaxed)) return false;
    fps_limit.store(wanted, std::memory_order_release);
    revision.fetch_add(1, std::memory_order_release);
    return true;
}

/// The vblank rate that fits a frame limit (src/runtime_title.c runtime_title_vblank_hz).
inline unsigned VblankHz(int fps) {
    if (fps <= 0 || 60 % fps == 0) return 60;
    if (90 % fps == 0) return 90;
    if (120 % fps == 0) return 120;
    return unsigned(fps);
}

/// The present thread's slots under a frame limit (videoout/driver.cpp).
struct Slots {
    using Time = std::chrono::steady_clock::time_point;
    std::chrono::nanoseconds period{0}; ///< 0: no limit
    Time next{}, last{};
    bool hold_beat = true; ///< a flip taken a little late keeps the slots where they were
    bool catch_up = false; ///< BB_PACE_CATCHUP

    bool Due(Time now) const {
        return period.count() == 0 || now >= next;
    }
    void Took(Time now) {
        last = now;
        if (period.count() == 0) return;
        if (hold_beat && now > next && now - next < std::chrono::milliseconds(2)) {
            next += period;
        } else {
            next = catch_up ? std::max(next + period, now - period) : std::max(next, now) + period;
        }
    }
    /// A new limit: the next frame a new period after the last one, so that no frame follows too soon or too late.
    void Change(std::chrono::nanoseconds now_period) {
        period = now_period;
        next = last + period;
    }
};

/// A CPU list such as "0,3-7"; empty when there is none or it cannot be read.
inline std::vector<int> Cpus(const std::string& list) {
    std::vector<int> out;
    int from = -1, value = -1;
    for (std::size_t i = 0; i <= list.size(); ++i) {
        const char c = i < list.size() ? list[i] : ',';
        if (c >= '0' && c <= '9') {
            value = (value < 0 ? 0 : value * 10) + (c - '0');
            if (value > 1023) return {};
        } else if (c == '-' && value >= 0 && from < 0) {
            from = value;
            value = -1;
        } else if (c == ',' && value >= 0 && value >= from) {
            for (int cpu = from < 0 ? value : from; cpu <= value; ++cpu) out.push_back(cpu);
            from = value = -1;
        } else {
            return {};
        }
    }
    return out;
}

using Values = std::map<std::string, std::string>;

/// The file's keys; empty when it is missing its "end=1" (not wholly written) or holds nothing.
inline Values Parse(const std::string& text) {
    Values out;
    for (std::size_t at = 0; at < text.size();) {
        const std::size_t end = text.find('\n', at);
        if (end == std::string::npos) break; // a line without its end is not wholly written
        const std::string line = text.substr(at, end - at);
        at = end + 1;
        if (line == "end=1") return out;
        const std::size_t eq = line.find('=');
        if (eq != std::string::npos && eq != 0) out[line.substr(0, eq)] = line.substr(eq + 1);
    }
    return {};
}

/// What to apply: feed each reading; a text is taken when it was read twice in a row (quick changes one after another
/// settle first, as the menu's 0.4 s rest), and only the keys that differ from what holds are returned.
class Follower {
public:
    void Start(const std::string& text) {
        holds = Parse(text);
        started = holds;
    }
    Values Read(const std::string& text) {
        const Values now = Parse(text);
        const bool rests = !now.empty() && now == last;
        last = now;
        Values changed;
        if (!rests) return changed;
        for (const auto& [key, value] : now) {
            const auto it = holds.find(key);
            if (it == holds.end() || it->second != value) changed[key] = value;
            holds[key] = value;
        }
        // A key that was added while the game ran and is gone again: back to its default, told by
        // an empty value. (The app writes all of its own keys every time.)
        for (auto it = holds.begin(); it != holds.end();) {
            if (now.contains(it->first) || started.contains(it->first)) {
                ++it;
                continue;
            }
            changed[it->first] = "";
            it = holds.erase(it);
        }
        return changed;
    }

private:
    Values holds, last, started;
};

/// Reads the state file when half a second has passed and applies what changed (the presenting thread only).
void Poll();

} // namespace BbLive

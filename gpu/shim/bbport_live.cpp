// SPDX-License-Identifier: GPL-2.0-or-later
#include "bbport_live.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#ifdef __linux__
#include <dirent.h>
#include <sched.h>
#include <sys/sysinfo.h>
#include <unistd.h>
#endif

#include "bbport_place.h"
#include "bbport_power.h"
#include "bbport_arena_read.h"
#include "bbport_settings.h"
#include "video_core/renderer_vulkan/bb_effects.h"
#include "video_core/renderer_vulkan/vk_soft_half_live.h"
#include "video_core/renderer_vulkan/vk_submit_pace.h"

extern "C" void runtime_sema_barrier_sleep(int on); // bb-probe (runtime_sema.c)

namespace BbLive {
namespace {

/// Every thread of the process onto the CPUs listed (all of them when the list is empty); new threads inherit it.
void Affinity(const std::string& list) {
#ifdef __linux__
    cpu_set_t set;
    CPU_ZERO(&set);
    const std::vector<int> cpus = Cpus(list);
    if (cpus.empty()) {
        if (!list.empty()) return; // unreadable: as it is
        const long count = sysconf(_SC_NPROCESSORS_CONF);
        for (long c = 0; c < count && c < CPU_SETSIZE; ++c) CPU_SET(c, &set);
    } else {
        for (const int c : cpus) {
            if (c < CPU_SETSIZE) CPU_SET(c, &set);
        }
    }
    int moved = 0, refused = 0;
    if (DIR* const tasks = opendir("/proc/self/task")) {
        while (const dirent* const entry = readdir(tasks)) {
            const int tid = std::atoi(entry->d_name);
            if (tid > 0) (sched_setaffinity(tid, sizeof(set), &set) == 0 ? moved : refused)++;
        }
        closedir(tasks);
    }
    std::printf("Live: %d threads moved, %d refused\n", moved, refused);
    BbPlace::Mask allowed = 0;
    for (const int c : cpus) {
        if (c < 64) allowed |= BbPlace::Mask{1} << c;
    }
    BbPlace::SetAllowed(allowed); // the placement again, within them
#else
    (void)list;
#endif
}

// Keys that are on no settings page: written into graphics.state by hand to find a fault. An empty
// value (the line removed): as the game was started.
bool ApplyByHand(const std::string& key, const std::string& value) {
    const int number = value.empty() ? -1 : value == "1" ? 1 : 0;
    if (key == "jitter") {
        auto& jitter = BbSettings::Get().jitter;
        static const bool started = jitter.load();
        jitter = number < 0 ? started : number == 1;
    } else if (key == "scene_mask") {
        scene_mask = number;
    } else if (key == "scene_unmix") {
        scene_unmix = number;
    } else if (key == "scene_edge_cover") {
        scene_edge_cover = value.empty() ? -1 : number;
    } else if (key == "scene_after_tone") {
        scene_after_tone = value.empty() ? -1 : number;
    } else if (key == "scene_path") {
        const int path = value.empty() ? -1 : std::atoi(value.c_str());
        scene_path = path >= 0 && path <= 2 ? path : -1;
    } else if (key == "scene_unmix_from") {
        const float from = value.empty() ? -1.0f : float(std::atof(value.c_str()));
        scene_unmix_from = from >= 0.0f ? from : -1.0f;
    } else if (key == "scene_lights") {
        const float level = value.empty() ? -1.0f : float(std::atof(value.c_str()));
        scene_lights = level >= 0.0f ? level : -1.0f;
    } else if (key == "gsr2_lerp") {
        const float share = value.empty() ? -1.0f : float(std::atof(value.c_str()));
        gsr2_lerp = share >= 0.0f && share <= 1.0f ? share : -1.0f;
    } else if (key == "gsr2_exact") {
        gsr2_exact = number;
    } else if (key == "gsr2_still") {
        gsr2_still = number;
    } else if (key == "gsr2_edges") {
        gsr2_edges = number;
    } else if (key == "sgsr_smaa") { // PORT-PAD3
        const int where = value.empty() ? -1 : std::atoi(value.c_str());
        sgsr_smaa = where >= 0 && where <= 2 ? where : -1;
    } else if (key == "smaa_small") { // PORT-PAD3
        const int where = value.empty() ? -1 : std::atoi(value.c_str());
        smaa_small = where >= 0 && where <= 2 ? where : -1;
    } else if (key == "fsr_velocity") { // PORT-PAD3
        const float factor = value.empty() ? -1.0f : float(std::atof(value.c_str()));
        fsr_velocity = factor >= 0.0f && factor <= 8.0f ? factor : -1.0f;
    } else if (key == "fsr_test") { // PORT-PAD3
        fsr_test = value.empty() ? 0 : std::atoi(value.c_str()) & 31;
    } else if (key == "scene_prepass") {
        scene_prepass = number;
    } else if (key == "scene_mip_bias") {
        scene_mip_bias = number;
    } else if (key == "native_fg") { // PORT-PAD3
        native_fg = number;
    } else if (key == "native_fg_ui") {
        native_fg_ui = value.empty() ? -1 : std::atoi(value.c_str());
    } else if (key == "native_fg_words") {
        native_fg_words = value.empty() ? -1 : std::atoi(value.c_str());
    } else if (key == "native_fg_skip") {
        native_fg_skip = value.empty() ? -1 : std::atoi(value.c_str());
    } else if (key == "native_fg_world") {
        native_fg_world = value.empty() ? -1 : std::atoi(value.c_str());
    } else if (key == "native_fg_world_move") {
        native_fg_world_move = value.empty() ? -1 : std::atoi(value.c_str());
    } else if (key == "film_order") { // PORT-PAD3
        film_order = value.empty() ? -1 : std::atoi(value.c_str());
    } else if (key == "film_shift") {
        film_shift = std::atoi(value.c_str()) % 100;
    } else if (key == "input_timing") {
        input_timing = value.empty() ? -1 : std::atoi(value.c_str());
    } else if (key == "native_fg_drain") {
        native_fg_drain = value.empty() ? -1 : std::atoi(value.c_str());
    } else if (key == "pace_test") {
        pace_test = value.empty() ? -1 : std::atoi(value.c_str());
        revision.fetch_add(1, std::memory_order_release);
    } else if (key == "order_test") {
        order_test = value.empty() ? -1 : std::atoi(value.c_str());
    } else if (key == "native_fg_layer") {
        native_fg_layer = value.empty() ? -1 : std::atoi(value.c_str());
    } else if (key == "native_fg_figure") {
        native_fg_figure = value.empty() ? -1 : std::atoi(value.c_str());
    } else if (key == "native_fg_view" || key == "native_fg_rules") {
        const int chosen = value.empty() ? -1 : std::atoi(value.c_str());
        (key == "native_fg_view" ? native_fg_view : native_fg_rules) = chosen >= 0 && chosen < 64 ? chosen : -1;
    } else if (key == "object_motion") {
        object_motion = number;
    } else if (key == "hidden_cull") {
        hidden_cull = number;
    } else if (key == "shadow_cull") {
        shadow_cull = number;
    } else if (key == "depth_reads") {
        depth_reads = number;
    } else if (key == "upscaled_smaa") {
        Vulkan::Effects::upscaled_smaa = value.empty() ? -1 : number;
    } else if (key == "screen_shape") {
        screen_shape = value.empty() ? -1 : number;
    } else if (key == "scene_overwrite") {
        scene_overwrite = value.empty() ? -1 : number;
    } else if (key == "pass_winding") {
        pass_winding = value.empty() ? -1 : number;

    } else if (key == "mesh_exact") {
        mesh_exact = number;
    } else if (key == "diagnose") {
        diagnose = number == 1;
    } else if (key == "probe") {
        // In the order of PassProbe::Mode; an empty value gives it back to the environment.
        static constexpr const char* Modes[] = {"off",  "stats",     "scissor", "discard",
                                               "nofs", "onetarget", "tiny",    "compact"};
        int mode = value.empty() ? -1 : -2;
        for (int i = 0; i < 8; ++i) {
            if (value == Modes[i]) mode = i;
        }
        if (mode != -2) probe = mode;
    } else if (key == "distant_points" || key == "shadow_texels") {
        const float f = value.empty() ? -1.0f : float(std::atof(value.c_str()));
        (key == "distant_points" ? distant_points : shadow_texels) = f >= 0.1f && f <= 16.0f ? int(f * 100.0f) : -1;
    } else if (key == "scene_percent") {
        const int percent = value.empty() ? -1 : std::atoi(value.c_str());
        scene_percent = percent >= 34 && percent <= 100 ? percent : -1;
    } else if (key == "cpu_hint") {
        if (value != "honest" && value != "off" && value != "now" && !value.empty()) return true;
        BbPower::hint = value == "honest" ? BbPower::Hint::Honest : value == "off" ? BbPower::Hint::Off : BbPower::Hint::Now;
    } else if (key == "submit_reuse") {
        BbPower::submit_reuse = number == 1;
    } else if (key == "arena_read") { // PORT-PAD3 (bbport_arena_read.h)
        if (!value.empty() && (number < 0 || number > 2)) return true;
        BbArenaRead::mode = value.empty() ? BbArenaRead::FromEnv() : number;
    } else if (key == "draw_prep") {
        BbPower::draw_prep = number != 0;
    } else if (key == "wake_batch_us") {
        const int us = value.empty() ? 0 : std::atoi(value.c_str());
        if (us < 0 || us > 1000) return true;
        BbPower::wake_batch_us = us;
    } else if (key == "job_barrier_sleep") {
        runtime_sema_barrier_sleep(number);
    } else if (key == "cpu_place") {
        if (!BbPlace::SetMode(value)) return true; // no such mode: nothing changes, and no line in the log
    } else {
        return false;
    }
    std::printf("Live: %s=%s\n", key.c_str(), value.empty() ? "(as started)" : value.c_str());
    return true;
}

void Apply(const std::string& key, const std::string& value) {
    if (ApplyByHand(key, value)) {
        return;
    }
    auto& s = BbSettings::Get();
    const int number = std::atoi(value.c_str());
    const bool on = number != 0;
    if (key == "show_fps") {
        s.show_fps = on;
    } else if (key == "upscaler") {
        const int upscaler = BbSettings::UpscalerFromName(value);
        if (upscaler >= 0) s.upscaler = upscaler;
    } else if (key == "preset") {
        if (number >= 0 && number < BbSettings::PresetCount) s.preset = number;
    } else if (key == "sharpen") {
        s.sharpen = on;
    } else if (key == "sharpness") {
        const float f = float(std::atof(value.c_str()));
        if (f >= 0.0f && f <= 2.0f) s.sharpness = f;
    } else if (key == "fps_limit") {
        if (number < 30 || number > 240) return;
        fps_wanted = number; // taken by the presenting thread between two frames
    } else if (key == "vsync") {
        vsync = on ? 1 : 0;
        revision.fetch_add(1, std::memory_order_release);
    } else if (key == "screen") {
        const unsigned long long size = Size(value);
        if (size == 0) return;
        screen = size;
    } else if (key == "texture_quality") {
        bool small = false;
#ifdef __ANDROID__
        struct sysinfo si {};
        small = sysinfo(&si) == 0 && std::uint64_t(si.totalram) * si.mem_unit <= (std::uint64_t{12} << 30);
#endif
        const int skip = TextureSkip(value, small);
        if (skip < 0) return;
        texture_skip = skip;
    } else if (key == "distant_models") {
        if (value != "simpler" && value != "exact") return;
        simpler_models = value == "simpler" ? 1 : 0;
    } else if (key == "thor_cpus") {
        Affinity(value);
    } else if (key == "smaa") {
        Vulkan::Effects::aa = on ? 1 : 0;
    } else if (key == "aa") {
        // (Empty: the key smaa says.)
        const int mode = Vulkan::Effects::ParseAa(value);
        if (mode < 0 && !value.empty()) return;
        Vulkan::Effects::chosen = mode;
    } else if (key == "effects") {
        const int level = Vulkan::Effects::Parse(value);
        if (level < 0) return;
        Vulkan::Effects::live = level;
    } else if (key == "soft_half") {
        Vulkan::SoftHalfLive::on = on ? 1 : 0;
    } else if (key == "submit_within_frame") {
        SubmitPace::live_on = on ? 1 : 0;
    } else {
        return;
    }
    std::printf("Live: %s=%s\n", key.c_str(), value.c_str());
}

} // namespace

void Poll() {
    static const char* const path = std::getenv("BB_GRAPHICS_STATE_FILE");
    static std::chrono::steady_clock::time_point next{};
    static Follower follower;
    static bool started = false;
    const auto now = std::chrono::steady_clock::now();
    if (!path || !*path || now < next) {
        return;
    }
    next = now + std::chrono::milliseconds(500);
    if (!started) {
        started = true;
        if (const char* const start = std::getenv("BB_GRAPHICS_STATE_START")) {
            follower.Start(std::string(start) + "\n");
        }
    }
    std::FILE* const file = std::fopen(path, "rb");
    if (!file) {
        return;
    }
    char text[2048];
    const std::size_t n = std::fread(text, 1, sizeof(text), file);
    std::fclose(file);
    for (const auto& [key, value] : follower.Read(std::string(text, n))) {
        Apply(key, value);
    }
}

} // namespace BbLive

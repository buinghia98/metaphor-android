// SPDX-License-Identifier: GPL-2.0-or-later
// bbport: the "Effects" setting (docs/mt/perf.md): fewer effects for more frames a second. From
// BB_EFFECTS=full|reduced|low at the start, then from the running game's settings (bbport_live.h).
#pragma once

#include <atomic>
#include <cstdlib>
#include <string_view>

namespace Vulkan::Effects {

enum Level : int { Full = 0, Reduced = 1, Low = 2 };

/// -1: not one of the three.
inline int Parse(std::string_view name) {
    return name == "full" ? Full : name == "reduced" ? Reduced : name == "low" ? Low : -1;
}

inline std::atomic<int> live{-1}; ///< -1: as started

inline int Current() {
    static const int started = [] {
        const char* env = std::getenv("BB_EFFECTS");
        const int level = env ? Parse(env) : -1;
        if (level >= 0) return level;
        const char* skip = std::getenv("BB_SMAA_SKIP"); // the switch from before the setting
        return skip && skip[0] == '1' ? int(Reduced) : int(Full);
    }();
    const int now = live.load(std::memory_order_relaxed);
    return now >= 0 ? now : started;
}

/// The "Anti-aliasing" row, for an upscaler that is off: none, the game's SMAA, or temporal anti-aliasing at the
/// drawn size (upscale/vk_title_upscaler.cpp). Two keys of graphics.state say it (bbport_live.h): `aa` wins when it
/// has a value, else `smaa` (0/1, the row as it was before TAA). At the start: BB_AA=0|off|smaa|taa.
enum Aa : int { AaOff = 0, AaSmaa = 1, AaTaa = 2 };
inline std::atomic<int> aa{-1};     ///< key smaa: 0 or 1; -1: as started
inline std::atomic<int> chosen{-1}; ///< key aa: an Aa; -1: not said

/// -1: not one of the three (and for an empty value).
inline int ParseAa(std::string_view name) {
    return name == "off" || name == "0" ? AaOff : name == "smaa" || name == "1" ? AaSmaa : name == "taa" ? AaTaa : -1;
}

inline int AaMode() {
    static const int started = [] {
        const char* env = std::getenv("BB_AA");
        const int mode = env ? ParseAa(env) : -1;
        return mode >= 0 ? mode : int(AaSmaa);
    }();
    if (const int mode = chosen.load(std::memory_order_relaxed); mode >= 0) return mode;
    const int smaa = aa.load(std::memory_order_relaxed);
    if (smaa >= 0) return smaa ? AaSmaa : AaOff;
    return started;
}

/// The game's SMAA is left out of a picture an upscaler made from a smaller one, at every Effects level: the
/// upscaler has smoothed it (Thor, city, GSR 2 at 1080p: 23.7 to 24.2 fps, no difference seen). graphics.state
/// upscaled_smaa=1: the level says, as before.
inline std::atomic<int> upscaled_smaa{-1};
/// The Effects level as SMAA sees it.
inline int SmaaLevel() {
    const int level = Current();
    return upscaled_smaa.load(std::memory_order_relaxed) != 1 && level < Reduced ? int(Reduced) : level;
}

inline bool SmaaWanted() { return AaMode() == AaSmaa; }

/// Whether TAA resolves this frame (the title's upscaler says): it needs a scene it knows.
inline std::atomic<bool> taa_running{false};
/// Whether the game's SMAA passes are wanted now: chosen, or TAA chosen where it cannot work (a menu, a scene whose
/// tone mapping is not known), so that no picture is left without anti-aliasing.
inline bool SmaaNow() { return AaMode() == AaSmaa || (AaMode() == AaTaa && !taa_running.load(std::memory_order_relaxed)); }

/// The game's anti-aliasing (SMAA edges and weights; its blend pass then copies the picture).
/// Upscaler off: the Anti-aliasing row alone says. With one on, the Effects level: Reduced leaves it out only where
/// the upscaler made the picture from a smaller one, so its history has smoothed it already; Low always.
inline bool LeaveOutSmaa(int level, bool upscaled_from_smaller, bool upscaler_off, bool wanted) {
    if (upscaler_off) return !wanted;
    return level >= Low || (level == Reduced && upscaled_from_smaller);
}

} // namespace Vulkan::Effects

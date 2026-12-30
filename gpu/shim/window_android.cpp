// bbport: the "window" of the Bionic game process: no SDL, no surface. See sdl_window.h.
#ifdef __ANDROID__
#include <cstdio>
#include <cstdlib>
#include <android/hardware_buffer.h>
#include "bbport_live.h"
#include "bbport_output.h"
#include "bbport_title.h"
#include "sdl_window.h"

namespace Frontend {

namespace {
/// BB_SCREEN_W / BB_SCREEN_H: the app's screen in pixels, set by the launcher script; the size of the
/// AHB swapchain. Not both valid (320..16384): the fallback is 1920x1080.
bool ScreenFromEnv(s32& width, s32& height) {
    const char* w = std::getenv("BB_SCREEN_W");
    const char* h = std::getenv("BB_SCREEN_H");
    if (!w || !h) {
        return false;
    }
    const long wl = std::strtol(w, nullptr, 10);
    const long hl = std::strtol(h, nullptr, 10);
    if (wl < 320 || hl < 180 || wl > 16384 || hl > 16384) {
        return false;
    }
    width = static_cast<s32>(wl);
    height = static_cast<s32>(hl);
    return true;
}
} // namespace

WindowSDL::WindowSDL(s32, s32, const char*) : width{1920}, height{1080} {
    s32 w = 1920, h = 1080;
    const bool from_env = ScreenFromEnv(w, h);
    width = w;
    height = h;
    // Headless for the instance: no VK_KHR_*_surface extension, no surface (the AHB swapchain).
    BbOutput::Set(u32(w), u32(h));
    BbOutput::Start(u32(w), u32(h), std::string_view{runtime_title()->key} == "metaphor");
    window_info.type = WindowSystemType::Headless;
    std::printf("Output size %dx%d (%s)\n", w, h,
                from_env ? "BB_SCREEN_W/BB_SCREEN_H" : "default, BB_SCREEN_W/BB_SCREEN_H unset");
}

bool WindowSDL::PollEvents() {
    // A new size of the final picture (bbport_live.h): taken when a buffer of it can be had. The presenter sees the
    // window's size change and makes its swapchain, frames and frame generation for it; the app shows the old picture
    // until the first new one, and scales either to its surface.
    if (const unsigned long long size = BbLive::screen.exchange(0)) {
        const u32 w = u32(size >> 32), h = u32(size);
        AHardwareBuffer_Desc desc{};
        desc.width = w;
        desc.height = h;
        desc.layers = 1;
        desc.format = AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM;
        desc.usage = AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE | AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT |
                     AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY;
        AHardwareBuffer* probe = nullptr;
        if (AHardwareBuffer_allocate(&desc, &probe) == 0) {
            AHardwareBuffer_release(probe);
            width = s32(w);
            height = s32(h);
            BbOutput::Set(w, h);
            std::printf("Output size %ux%u (chosen while running)\n", w, h);
        } else {
            std::printf("Output size %ux%u: no buffer of this size can be had; %dx%d stays\n", w, h, GetWidth(),
                        GetHeight());
        }
    }
    return true;
}

void WindowSDL::BeginTextInput(const std::string&, const std::string&) {}

int WindowSDL::PollTextInput(std::string&) {
    return 2;
}

} // namespace Frontend
#endif

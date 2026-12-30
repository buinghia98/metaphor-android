// SPDX-License-Identifier: GPL-2.0-or-later
// PORT-PAD3: two things of AMD's FSR 3.1.4 its portable wrapper (third_party/fsr-vulkan, a submodule left as it is) has no
// parameter for: the constant velocityFactor and the debug view. gpu/CMakeLists.txt renames the one call the wrapper makes
// to this function, which sets them and goes on to AMD's.
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>

#include <FidelityFX/host/ffx_fsr3upscaler.h>
#include <fsr3upscaler/ffx_fsr3upscaler_private.h>

#include "bbport_live.h"
#include "video_core/renderer_vulkan/upscale/fsr_tune.h"

namespace Vulkan::FsrTune {
std::atomic<float> velocity{-1.0f};
}

extern "C" FfxErrorCode bbFsr3UpscalerContextDispatch(FfxFsr3UpscalerContext* context,
                                                      const FfxFsr3UpscalerDispatchDescription* description) {
    static bool changed = false; // (one context at a time, one recording thread)
    // (Not ffxFsr3UpscalerSetConstant: it holds the factor to 0..1, and here more than 1 is wanted.)
    if (const float factor = Vulkan::FsrTune::velocity.load(std::memory_order_relaxed); factor >= 0.0f) {
        auto& held = reinterpret_cast<FfxFsr3UpscalerContext_Private*>(context)->constants.velocityFactor;
        // Once: AMD's setter must be seen to write where this file believes the constant to be.
        static const bool known = [&] {
            float probe = 0.75f;
            ffxFsr3UpscalerSetConstant(context, FFX_FSR3UPSCALER_CONFIGURE_UPSCALE_KEY_FVELOCITYFACTOR, &probe);
            const bool same = held == probe;
            std::printf("FSR 3.1 velocityFactor: %s\n", same ? "can be set" : "NOT where expected, left alone");
            probe = 1.0f;
            ffxFsr3UpscalerSetConstant(context, FFX_FSR3UPSCALER_CONFIGURE_UPSCALE_KEY_FVELOCITYFACTOR, &probe);
            return same;
        }();
        if (known) held = factor;
        changed = known;
    } else if (changed) { // the key taken out again
        float amd = 1.0f;
        ffxFsr3UpscalerSetConstant(context, FFX_FSR3UPSCALER_CONFIGURE_UPSCALE_KEY_FVELOCITYFACTOR, &amd);
        changed = false;
    }
    if (!(BbLive::fsr_test.load(std::memory_order_relaxed) & 16)) {
        return ffxFsr3UpscalerContextDispatch(context, description);
    }
    FfxFsr3UpscalerDispatchDescription with = *description;
    with.flags |= FFX_FSR3UPSCALER_DISPATCH_DRAW_DEBUG_VIEW;
    return ffxFsr3UpscalerContextDispatch(context, &with);
}

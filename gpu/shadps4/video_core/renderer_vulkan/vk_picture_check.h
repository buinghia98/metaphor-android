// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <chrono>
#include <string>
#include <vector>

#include "common/types.h"
#include "video_core/renderer_vulkan/bb_axis_watch.h"

namespace VideoCore {
class BufferCache;
class TextureCache;
} // namespace VideoCore

namespace Vulkan {

class MeshLod;

/// bbport: finds out where a wrong picture comes from while the game runs (docs/mt/stretched.md). Always on:
/// the axis watch. At a change it reports, and when the file BB_PICTURE_CHECK names appears: the words in
/// it say what to do. BB_PICTURE_WATCH=0: only the file.
class PictureCheck {
public:
    PictureCheck(VideoCore::BufferCache& buffers, VideoCore::TextureCache& textures);

    /// A G-buffer draw's local-to-world matrix (recording thread).
    void Seen(VAddr indices, u32 count, VAddr constants, const BbAxisWatch::Matrix& world);
    /// Between two submissions, with nothing being recorded.
    void Poll(MeshLod* lists);

private:
    void Order(const std::string& words, MeshLod* lists);

    VideoCore::BufferCache& buffers;
    VideoCore::TextureCache& textures;
    BbAxisWatch::Watch watch;
    std::chrono::steady_clock::time_point looked{};
    u32 reports = 0, searches = 0;
    bool compare = false;    ///< asked for by the watch
    u32 collecting_from = 0; ///< the frame the ranges are noted from; 0: not noting
};

} // namespace Vulkan

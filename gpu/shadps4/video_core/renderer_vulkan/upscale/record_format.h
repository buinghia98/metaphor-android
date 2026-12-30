// SPDX-License-Identifier: GPL-2.0-or-later
// bbport (docs/mt/upscale.md): a recording of what a title's upscaler was given over consecutive
// frames, for replaying it offscreen (tests/test_taau_mac.cpp). The file, the trigger and the limits;
// no Vulkan here. A recording is the player's own picture: it stays out of the repository.
//
// While the game runs: create the file `upscaler-record.go` beside graphics.state. The recording is
// written there as upscaler-record-<n>.bin. Nothing is made or written without that file.
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#include <vector>

namespace UpscaleRecord {

constexpr uint32_t Version = 2, Frames = 32;
/// Which frames also keep the written-back picture (bit per frame).
constexpr uint32_t OutputFrames = 1u << 7 | 1u << 15 | 1u << 23 | 1u << 31;

struct Header {
    char magic[8] = {'M', 'T', 'U', 'P', 'R', 'E', 'C', '1'};
    uint32_t version = Version, frames = 0;
    uint32_t width = 0, height = 0, out_width = 0, out_height = 0;
};

/// Before each frame's pictures. Matrices row by row, as Scene::Mat4.
struct Frame {
    uint32_t frame = 0;  ///< the game's frame number: a gap means frames are not consecutive
    uint32_t mode = 0;   ///< BbSettings::Upscaler
    uint32_t preset = 0;
    uint32_t reset = 0, camera_still = 0, reversed = 0, object_motion = 0, moved_guard = 0;
    uint32_t has_mask = 0, has_output = 0;
    float jitter[2]{}, ndc_sign[2]{};
    float depth_scale = 1, depth_offset = 0;
    float pre_exposure = 1, frame_ms = 16.6f, sharpness = 0;
    float near_plane = 1, far_plane = 10000; ///< Scene::RangeOf, with `reversed` above
    uint32_t infinite = 0;
    float projection[16]{}, view[16]{}, reproject[16]{};
};

/// A frame's pictures follow it, rows without gaps: the scene colour (render size, RGBA16F as in the
/// image, negatives and all), the depth (R32F), the motion and the view distances (RG16F each, as
/// scene_motion.comp made them), the tone path's mask (RGBA8, when has_mask) and the written-back
/// colour (output size, RGBA16F, when has_output).
struct Sizes {
    size_t color, depth, motion, distance, mask, output;
    static Sizes Of(const Header& h) {
        const size_t render = size_t(h.width) * h.height, out = size_t(h.out_width) * h.out_height;
        return {render * 8, render * 4, render * 4, render * 4, render * 4, out * 8};
    }
    size_t Inputs() const { return color + depth + motion + distance + mask; }
    size_t FrameBytes(bool with_output) const { return Inputs() + (with_output ? output : 0); }
};

inline uint64_t TotalBytes(const Header& h) {
    const Sizes s = Sizes::Of(h);
    uint64_t total = sizeof(Header);
    for (uint32_t i = 0; i < Frames; ++i) {
        total += sizeof(Frame) + s.FrameBytes(OutputFrames >> i & 1);
    }
    return total;
}

/// Whether the trigger is there; it is taken (removed) by the answer.
inline bool Triggered(const std::string& directory) {
    const std::string go = directory + "/upscaler-record.go";
    return !directory.empty() && ::access(go.c_str(), F_OK) == 0 && ::unlink(go.c_str()) == 0;
}

/// Empty: a recording of `bytes` fits (the limit, BB_RECORD_LIMIT_MB, and the disk with 512 MB left
/// over); else why not.
inline std::string Refusal(const std::string& directory, uint64_t bytes, uint64_t limit_mb) {
    if (bytes > limit_mb << 20) {
        return "larger than the limit of " + std::to_string(limit_mb) + " MB";
    }
    struct statvfs fs {};
    if (::statvfs(directory.c_str(), &fs) != 0) return "the folder cannot be asked for its space";
    const uint64_t free = uint64_t(fs.f_bavail) * fs.f_frsize;
    if (free < bytes + (512ull << 20)) {
        return "only " + std::to_string(free >> 20) + " MB free";
    }
    return {};
}

/// The first upscaler-record-<n>.bin not there yet.
inline std::string FreeName(const std::string& directory) {
    for (int n = 1;; ++n) {
        const std::string name = directory + "/upscaler-record-" + std::to_string(n) + ".bin";
        if (::access(name.c_str(), F_OK) != 0) return name;
    }
}

struct Picture {
    Frame frame;
    const uint8_t* bytes; ///< Sizes::FrameBytes(frame.has_output) of them
};

/// Writes through a .part file, so that a whole file is a whole recording.
inline bool Write(const std::string& path, Header header, const std::vector<Picture>& pictures) {
    const std::string part = path + ".part";
    std::FILE* f = std::fopen(part.c_str(), "wb");
    if (!f) return false;
    header.frames = uint32_t(pictures.size());
    const Sizes sizes = Sizes::Of(header);
    bool ok = std::fwrite(&header, sizeof(header), 1, f) == 1;
    for (const Picture& p : pictures) {
        const size_t n = sizes.FrameBytes(p.frame.has_output);
        ok = ok && std::fwrite(&p.frame, sizeof(Frame), 1, f) == 1 && std::fwrite(p.bytes, 1, n, f) == n;
    }
    ok = std::fclose(f) == 0 && ok;
    if (ok) ok = std::rename(part.c_str(), path.c_str()) == 0;
    if (!ok) std::remove(part.c_str());
    return ok;
}

struct Recording {
    Header header;
    std::vector<Frame> frames;
    std::vector<std::vector<uint8_t>> bytes;

    bool Load(const std::string& path) {
        std::FILE* f = std::fopen(path.c_str(), "rb");
        if (!f) return false;
        bool ok = std::fread(&header, sizeof(header), 1, f) == 1 &&
                  std::string(header.magic, 8) == "MTUPREC1" && header.version == Version &&
                  header.frames <= 256 && header.width && header.width <= 8192 && header.height &&
                  header.height <= 8192 && header.out_width <= 8192 && header.out_height <= 8192;
        const Sizes sizes = Sizes::Of(header);
        for (uint32_t i = 0; ok && i < header.frames; ++i) {
            Frame frame;
            ok = std::fread(&frame, sizeof(frame), 1, f) == 1;
            if (!ok) break;
            std::vector<uint8_t> data(sizes.FrameBytes(frame.has_output));
            ok = std::fread(data.data(), 1, data.size(), f) == data.size();
            frames.push_back(frame);
            bytes.push_back(std::move(data));
        }
        std::fclose(f);
        return ok;
    }
};

} // namespace UpscaleRecord

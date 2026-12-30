// SPDX-License-Identifier: GPL-2.0-or-later
// record_format.h: nothing without the trigger, the limits, and a recording read back as written.
#undef NDEBUG
#include <cassert>
#include <cstdio>
#include <cstring>
#include <dirent.h>

#include "video_core/renderer_vulkan/upscale/record_format.h"

using namespace UpscaleRecord;

static int Entries(const std::string& directory) {
    DIR* d = opendir(directory.c_str());
    int n = 0;
    while (const dirent* e = readdir(d)) n += e->d_name[0] != '.';
    closedir(d);
    return n;
}

int main() {
    char name[] = "/tmp/upscale-record-XXXXXX";
    const std::string dir = mkdtemp(name);
    // Not asked for: nothing is taken, nothing is made.
    assert(!Triggered(dir) && !Triggered("") && Entries(dir) == 0);
    std::fclose(std::fopen((dir + "/upscaler-record.go").c_str(), "wb"));
    assert(Triggered(dir) && Entries(dir) == 0 && !Triggered(dir)); // taken once

    Header h;
    h.width = 960, h.height = 540, h.out_width = 1920, h.out_height = 1080;
    const uint64_t bytes = TotalBytes(h);
    std::printf("32 frames of 960x540 to 1920x1080: %llu MB\n", (unsigned long long)(bytes >> 20));
    assert(bytes > (430ull << 20) && bytes < (455ull << 20));
    assert(Refusal(dir, bytes, 100).find("limit") != std::string::npos);
    assert(!Refusal(dir, 1ull << 60, 1ull << 41).empty()); // no disk has room

    h.width = 8, h.height = 4, h.out_width = 16, h.out_height = 8;
    const Sizes sizes = Sizes::Of(h);
    std::vector<std::vector<uint8_t>> data;
    std::vector<Picture> pictures;
    for (uint32_t i = 0; i < 9; ++i) {
        Frame f;
        f.frame = 100 + i;
        f.jitter[0] = 0.125f * i;
        f.has_output = OutputFrames >> i & 1;
        data.emplace_back(sizes.FrameBytes(f.has_output), uint8_t(i + 1));
        pictures.push_back({f, nullptr});
    }
    for (size_t i = 0; i < data.size(); ++i) pictures[i].bytes = data[i].data();
    const std::string path = FreeName(dir);
    assert(Write(path, h, pictures) && Entries(dir) == 1 && FreeName(dir) != path);
    Recording r;
    assert(r.Load(path) && r.header.frames == 9 && r.header.width == 8);
    assert(r.frames[7].has_output == 1 && r.frames[3].has_output == 0 && r.frames[8].frame == 108);
    assert(r.frames[5].jitter[0] == 0.625f && r.bytes == data);
    Recording cut;
    assert(truncate(path.c_str(), 200) == 0 && !cut.Load(path));
    std::remove(path.c_str());
    rmdir(dir.c_str());
    std::puts("PASS: upscale record");
    return 0;
}

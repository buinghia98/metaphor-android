// SPDX-License-Identifier: GPL-2.0-or-later
// The button legend's drawings (BB_BUTTON_LEGEND): no game data here, only our own pictures.
// c++ -std=c++20 -O2 -Igpu/shadps4 tests/test_button_legend.cpp
//     gpu/shadps4/video_core/texture_cache/bb_button_legend.cpp
//     gpu/shadps4/video_core/texture_cache/bb_legend_prompt.cpp -o /tmp/t && /tmp/t
// With an argument, writes each sheet in each style there as .rgba (raw RGBA8).
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include "video_core/texture_cache/bb_button_legend.h"

using namespace BbLegend;

static int failures = 0;
#define CHECK(x) \
    do { if (!(x)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #x); ++failures; } } while (0)

// A decoder for the two BC7 modes the encoder writes.
static void Decode(const uint8_t* block, uint8_t out[64]) {
    int bit = 0;
    const auto get = [&](int count) {
        int v = 0;
        for (int i = 0; i < count; ++i, ++bit) v |= (block[bit / 8] >> (bit % 8) & 1) << i;
        return v;
    };
    static constexpr int W4[16] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};
    static constexpr int W2[4] = {0, 21, 43, 64};
    int mode = 0;
    while (mode < 8 && !get(1)) ++mode;
    const auto mix = [](int a, int b, int w) { return uint8_t(((64 - w) * a + w * b + 32) >> 6); };
    if (mode == 6) {
        int e[2][4];
        for (int c = 0; c < 4; ++c) e[0][c] = get(7), e[1][c] = get(7);
        for (auto& end : e) { const int p = get(1); for (int& v : end) v = v << 1 | p; }
        for (int i = 0; i < 16; ++i) {
            const int k = get(i ? 4 : 3);
            for (int c = 0; c < 4; ++c) out[4 * i + c] = mix(e[0][c], e[1][c], W4[k]);
        }
    } else if (mode == 5) {
        CHECK(get(2) == 0);
        int e[2][3], a[2];
        for (int c = 0; c < 3; ++c) e[0][c] = get(7), e[1][c] = get(7);
        a[0] = get(8), a[1] = get(8);
        for (auto& end : e) for (int& v : end) v = v << 1 | v >> 6;
        for (int i = 0; i < 16; ++i) {
            const int k = get(i ? 2 : 1);
            for (int c = 0; c < 3; ++c) out[4 * i + c] = mix(e[0][c], e[1][c], W2[k]);
        }
        for (int i = 0; i < 16; ++i) out[4 * i + 3] = mix(a[0], a[1], W2[get(i ? 2 : 1)]);
    } else {
        CHECK(!"mode");
    }
}

// Live switching as the texture cache does it: a change marks the sheet's image as written, so it
// is uploaded from the game's memory again, and the current style is drawn over it.
struct Chip {
    const Sheet& sheet;
    const GameSet* game;
    const std::vector<uint8_t>& guest;
    std::vector<uint8_t> image{};
    void Upload() {
        image = guest;
        for (const Region& r : Build(sheet, Current(), game)) {
            for (int y = 0; y < r.h / 4; ++y) {
                std::memcpy(image.data() + size_t((r.y / 4 + y) * (sheet.width / 4) + r.x / 4) * 16,
                            r.data.data() + size_t(y * (r.w / 4)) * 16, size_t(r.w / 4) * 16);
            }
        }
    }
};

static std::vector<uint8_t> Noise(size_t bytes, unsigned seed) {
    std::vector<uint8_t> out(bytes);
    for (auto& b : out) seed = seed * 1103515245 + 12345, b = uint8_t(seed >> 16);
    return out;
}

static void Switching() {
    const std::string state = std::string(std::getenv("TMPDIR") ? std::getenv("TMPDIR") : "/tmp") +
                              "/test_button_legend.state";
    const auto say = [&](const char* word) {
        FILE* f = std::fopen(state.c_str(), "wb");
        std::fputs(word, f);
        std::fclose(f);
    };
    say("playstation\n");
    setenv("BB_BUTTON_LEGEND_STATE_FILE", state.c_str(), 1); // before the first Current()
    CHECK(Live() && Current() == Style::PlayStation && !Refresh());
    say("");
    CHECK(!Refresh()); // a file not finished changes nothing
    say("xbo");
    CHECK(!Refresh() && Current() == Style::PlayStation);

    const GameSet set{Noise(128 * 128 * 16, 7), Noise(512 * 512 * 4, 9)};
    for (const GameSet* game : {static_cast<const GameSet*>(nullptr), &set}) {
        for (const Sheet& sheet : Sheets()) {
            const auto guest = Noise(size_t(sheet.width / 4) * (sheet.height / 4) * 16, 3);
            Chip chip{sheet, game, guest};
            say("playstation");
            Refresh();
            chip.Upload();
            CHECK(chip.image == guest);
            say("xbox");
            CHECK(Refresh());
            chip.Upload();
            const auto xbox = chip.image;
            CHECK(xbox != guest);
            if (game && sheet.width == 512) CHECK(xbox == game->blocks); // the game's own set whole
            say("nintendo\n");
            CHECK(Refresh());
            chip.Upload();
            CHECK(chip.image != xbox && chip.image != guest);
            say("playstation");
            CHECK(Refresh());
            chip.Upload();
            CHECK(chip.image == guest); // back to the original bytes
            // several changes before the sheet is used again: only the last one counts
            for (const char* word : {"xbox", "nintendo", "playstation", "nintendo", "xbox"}) {
                say(word);
                Refresh();
            }
            chip.Upload();
            CHECK(chip.image == xbox);
            // chosen while the sheet is not loaded: it applies when it comes
            say("playstation");
            Refresh();
            say("xbox");
            Refresh();
            Chip later{sheet, game, guest};
            later.Upload();
            CHECK(later.image == xbox);
        }
    }
    std::remove(state.c_str());
}

int main(int argc, char** argv) {
    Switching();
    // Names by position: bottom A/B, right B/A, left X/Y, top Y/X.
    using B = Button;
    const auto is = [](Style s, B b, const char* name) { return std::string_view(Name(s, b)) == name; };
    CHECK(is(Style::Xbox, B::Cross, "A") && is(Style::Nintendo, B::Cross, "B"));
    CHECK(is(Style::Xbox, B::Circle, "B") && is(Style::Nintendo, B::Circle, "A"));
    CHECK(is(Style::Xbox, B::Square, "X") && is(Style::Nintendo, B::Square, "Y"));
    CHECK(is(Style::Xbox, B::Triangle, "Y") && is(Style::Nintendo, B::Triangle, "X"));
    CHECK(is(Style::Xbox, B::L2, "LT") && is(Style::Nintendo, B::R2, "ZR"));
    CHECK(Parse(nullptr) == Style::PlayStation && Parse("playstation") == Style::PlayStation);
    CHECK(Parse("xbox") == Style::Xbox && Parse("nintendo") == Style::Nintendo);

    // The fingerprint does not depend on the order of the blocks, nor on zero padding.
    uint8_t a[80]{}, b[96]{};
    for (int i = 0; i < 48; ++i) a[i] = uint8_t(i * 7 + 1);
    std::memcpy(b, a + 32, 16);
    std::memcpy(b + 48, a, 16);
    std::memcpy(b + 80, a + 16, 16);
    CHECK(Fingerprint(a, sizeof(a)) == Fingerprint(b, sizeof(b)));
    b[80] ^= 1;
    CHECK(Fingerprint(a, sizeof(a)) != Fingerprint(b, sizeof(b)));
    CHECK(!Find(512, 512, a, sizeof(a)));

    for (const Sheet& sheet : Sheets()) {
        for (const Cell& c : sheet.cells) {
            CHECK(c.x >= 0 && c.y >= 0 && c.x + c.w <= sheet.width && c.y + c.h <= sheet.height);
            for (const Cell& d : sheet.cells) {
                CHECK(&c == &d || c.x + c.w <= d.x || d.x + d.w <= c.x || c.y + c.h <= d.y ||
                      d.y + d.h <= c.y);
            }
        }
        CHECK(Build(sheet, Style::PlayStation).empty());
        for (const Style style : {Style::Xbox, Style::Nintendo}) {
            const auto rgba = Draw(sheet, style);
            if (argc > 1) {
                std::string path = std::string(argv[1]) + "/" + sheet.name + "-" +
                                   (style == Style::Xbox ? "xbox" : "nintendo") + ".rgba";
                if (FILE* f = std::fopen(path.c_str(), "wb")) {
                    std::fwrite(rgba.data(), 1, rgba.size(), f);
                    std::fclose(f);
                }
            }
            for (const Cell& c : sheet.cells) { // every cell has a picture
                int seen = 0;
                for (int y = c.y; y < c.y + c.h; ++y)
                    for (int x = c.x; x < c.x + c.w; ++x) seen += rgba[size_t(y * sheet.width + x) * 4 + 3] > 128;
                CHECK(seen > 20);
            }
            const auto regions = Build(sheet, style);
            CHECK(regions.size() == sheet.cells.size());
            double error = 0;
            size_t values = 0;
            for (const Region& r : regions) {
                CHECK(r.x % 4 == 0 && r.y % 4 == 0 && r.w % 4 == 0 && r.h % 4 == 0 && r.w > 0 && r.h > 0);
                CHECK(r.x + r.w <= sheet.width && r.y + r.h <= sheet.height);
                CHECK(r.data.size() == size_t(r.w / 4) * (r.h / 4) * 16);
                for (int by = 0; by < r.h / 4; ++by) {
                    for (int bx = 0; bx < r.w / 4; ++bx) {
                        uint8_t got[64];
                        Decode(r.data.data() + size_t(by * (r.w / 4) + bx) * 16, got);
                        for (int i = 0; i < 16; ++i) {
                            const uint8_t* want =
                                rgba.data() + size_t((r.y + 4 * by + i / 4) * sheet.width + r.x + 4 * bx + i % 4) * 4;
                            for (int c = 0; c < 4; ++c) {
                                if (c < 3 && want[3] < 128) continue;
                                const double d = got[4 * i + c] - want[c];
                                error += d * d, ++values;
                            }
                        }
                    }
                }
            }
            const double rms = values ? __builtin_sqrt(error / values) : 0;
            std::printf("%s %s: %zu pictures, BC7 error %.1f of 255 (rms)\n", sheet.name,
                        style == Style::Xbox ? "xbox" : "nintendo", regions.size(), rms);
            CHECK(rms < 16);
        }
    }
    std::printf(failures ? "button legend: %d FAILURES\n" : "button legend: PASS\n", failures);
    return failures != 0;
}

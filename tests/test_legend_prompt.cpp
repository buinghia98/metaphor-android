// SPDX-License-Identifier: GPL-2.0-or-later
// The button at the speech bubble (BB_BUTTON_LEGEND, bb_legend_prompt.h): meshes made up here, nothing of the game.
// c++ -std=c++20 -O2 -Igpu/shadps4 tests/test_legend_prompt.cpp gpu/shadps4/video_core/texture_cache/bb_legend_prompt.cpp
//     gpu/shadps4/video_core/texture_cache/bb_button_legend.cpp -o /tmp/t && /tmp/t [bb-guide's buttons.bin [folder]]
// With the file: that its meshes are taken. With a folder: each set is written there as text, to look at.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include <unistd.h>

#include "video_core/texture_cache/bb_button_legend.h"

using namespace BbLegend;

static int failures = 0;
#define CHECK(x) \
    do { if (!(x)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #x); ++failures; } } while (0)

static double Area(const PromptMesh& m, size_t t) {
    const float* p[3];
    for (int i = 0; i < 3; ++i) p[i] = &m.points[3 * m.indices[t + i]];
    return ((p[1][0] - p[0][0]) * (p[2][1] - p[0][1]) - (p[2][0] - p[0][0]) * (p[1][1] - p[0][1])) / 2.0;
}
static double Area(const PromptMesh& m) {
    double sum = 0;
    for (size_t t = 0; t < m.indices.size(); t += 3) sum += Area(m, t);
    return sum;
}
static bool Inside(const PromptMesh& m, double x, double y) {
    for (size_t t = 0; t < m.indices.size(); t += 3) {
        bool in = true;
        for (int i = 0; i < 3 && in; ++i) {
            const float *a = &m.points[3 * m.indices[t + i]], *b = &m.points[3 * m.indices[t + (i + 1) % 3]];
            in = (b[0] - a[0]) * (y - a[1]) - (b[1] - a[1]) * (x - a[0]) >= 0;
        }
        if (in) return true;
    }
    return false;
}

// Our own drawings: they fit in the game's draws, face the same way, and sign and disk fill one circle without overlap.
static void Drawings() {
    for (const char letter : {'X', 'Y'}) {
        const PromptSet set = DrawPrompt(letter);
        for (int part = 0; part < 2; ++part) {
            const PromptMesh& m = set.parts[part];
            CHECK(FitsPrompt(m, PromptKinds[part]));
            for (size_t t = 0; t < m.indices.size(); t += 3) CHECK(Area(m, t) > 0);
        }
        const double circle = 3.14159265 * 0.1053 * 0.1053, sign = Area(set.parts[0]), disk = Area(set.parts[1]);
        std::printf("own %c: sign %zu/%zu, disk %zu/%zu corners/indices, sign %.0f %% of the circle\n", letter,
                    set.parts[0].points.size() / 3, set.parts[0].indices.size(), set.parts[1].points.size() / 3,
                    set.parts[1].indices.size(), 100 * sign / circle);
        CHECK(std::fabs(sign + disk - circle) < circle * 0.002);
        CHECK(sign > circle * 0.1 && sign < circle * 0.3);
        // The letter: all of X's four ends, Y's two above and one below; nothing at its sides.
        const double x = 0.2223, y = -0.0811;
        const auto on = [&](double dx, double dy) {
            const bool is = Inside(set.parts[0], x + dx, y + dy);
            CHECK(is != Inside(set.parts[1], x + dx, y + dy));
            return is;
        };
        CHECK(on(-0.030, 0.045) && on(0.030, 0.045) && !on(0, 0.045));
        CHECK(!on(-0.04, 0.001) && !on(0.04, 0.001));
        CHECK(on(0.030, -0.045) == (letter == 'X') && on(-0.030, -0.045) == (letter == 'X'));
        CHECK(on(0, -0.045) == (letter == 'Y'));
    }
}

static std::vector<uint8_t> File(const PromptSet& set) {
    std::vector<uint8_t> out{'B', 'B', 'P', 'R', 'M', '1', 0, 0};
    const auto put = [&](const void* p, size_t n) {
        out.insert(out.end(), static_cast<const uint8_t*>(p), static_cast<const uint8_t*>(p) + n);
    };
    for (const PromptMesh& m : set.parts) {
        const uint32_t head[2] = {uint32_t(m.points.size() / 3), uint32_t(m.indices.size())};
        put(head, 8), put(m.colour.data(), 12);
        put(m.points.data(), m.points.size() * 4), put(m.indices.data(), m.indices.size() * 2);
    }
    return out;
}

static void Reading() {
    PromptSet made = DrawPrompt('Y'), read;
    made.parts[0].colour = {0.5f, 0.25f, 0.75f};
    const auto file = File(made);
    CHECK(ReadPrompt(file, read) && read.parts[0].points == made.parts[0].points &&
          read.parts[1].indices == made.parts[1].indices && read.parts[0].colour == made.parts[0].colour);
    for (size_t n = 0; n < file.size(); n += 7) {
        CHECK(!ReadPrompt(std::span(file).first(n), read) && read.parts[0].points.empty());
    }
    auto bad = file;
    bad.push_back(0);
    CHECK(!ReadPrompt(bad, read)); // more than it says
    made.parts[1].indices[4] = 60000;
    CHECK(!ReadPrompt(File(made), read)); // a corner that is not there
    made = DrawPrompt('Y');
    made.parts[0].points[3] = NAN;
    CHECK(!ReadPrompt(File(made), read));

    // Which set: the game's for Xbox, ours for Nintendo or when there is none.
    GameSet game;
    CHECK(MakePrompt(Style::Xbox, &game).parts[0].points == DrawPrompt('Y').parts[0].points);
    game.prompt = DrawPrompt('Y');
    game.prompt.parts[0].colour = {0.5f, 0.25f, 0.75f};
    CHECK(MakePrompt(Style::Xbox, &game).parts[0].colour == game.prompt.parts[0].colour);
    CHECK(MakePrompt(Style::Nintendo, &game).parts[0].points == DrawPrompt('X').parts[0].points);
    CHECK(MakePrompt(Style::PlayStation, &game).parts[0].points.empty() && !CurrentPrompt(Style::PlayStation));
}

// A draw of a made-up "game" mesh as the rasterizer handles it, through a change of the style and back.
static void Drawing() {
    constexpr uint32_t Stride = 20, At = 4;
    std::vector<uint16_t> indices(PromptKinds[0].indices);
    for (size_t i = 0; i < indices.size(); ++i) indices[i] = uint16_t(i * 37 % PromptKinds[0].vertices);
    std::vector<uint8_t> vertices(size_t(PromptKinds[0].vertices) * Stride);
    for (size_t i = 0; i < vertices.size(); ++i) vertices[i] = uint8_t(i * 31 + i / 256);
    std::array<PromptKind, 2> kinds = PromptKinds;
    CHECK(FindPrompt(indices.data(), uint32_t(indices.size()), false, kinds) == -1); // as many, another mesh
    kinds[0].index_print = PromptIndexPrint(indices.data(), kinds[0].indices, false);
    CHECK(FindPrompt(indices.data(), uint32_t(indices.size()), false, kinds) == 0);
    const std::vector<uint32_t> wide(indices.begin(), indices.end());
    CHECK(FindPrompt(wide.data(), uint32_t(wide.size()), true, kinds) == 0);
    std::swap(indices[5], indices[6]);
    CHECK(FindPrompt(indices.data(), uint32_t(indices.size()), false, kinds) == -1);
    std::swap(indices[5], indices[6]);
    const uint64_t print = PromptPointPrint(vertices.data() + At, kinds[0].vertices, Stride);
    vertices[At + Stride * 9]++;
    CHECK(PromptPointPrint(vertices.data() + At, kinds[0].vertices, Stride) != print);
    vertices[At + Stride * 9]--;
    vertices[Stride * 9]++; // not a position
    CHECK(PromptPointPrint(vertices.data() + At, kinds[0].vertices, Stride) == print);

    const auto before = indices;
    const auto before_vertices = vertices;
    for (const Style style : {Style::Xbox, Style::Nintendo, Style::PlayStation}) {
        const PromptSet set = MakePrompt(style, nullptr);
        if (style == Style::PlayStation) {
            CHECK(set.parts[0].points.empty()); // nothing is put in place of the game's
            continue;
        }
        const PromptMesh& mesh = set.parts[0];
        std::vector<uint16_t> list(indices.size());
        std::vector<uint8_t> corners(vertices.size());
        WritePromptIndices(mesh, uint32_t(list.size()), list.data());
        WritePromptVertices(mesh, kinds[0], vertices.data(), Stride, At, corners.data());
        PromptMesh drawn{.points = {}, .indices = list};
        for (uint32_t i = 0; i < kinds[0].vertices; ++i) {
            float p[3];
            std::memcpy(p, &corners[i * Stride + At], 12);
            drawn.points.insert(drawn.points.end(), p, p + 3);
            CHECK(!std::memcmp(&corners[i * Stride], &vertices[i * Stride], At)); // the rest of a vertex stays
            CHECK(!std::memcmp(&corners[i * Stride + At + 12], &vertices[i * Stride + At + 12], Stride - At - 12));
        }
        CHECK(std::fabs(Area(drawn) - Area(mesh)) < 1e-6); // what fills the list up shows nothing
        CHECK(Inside(drawn, 0.2223 + 0.030, -0.0811 + 0.045));
    }
    CHECK(indices == before && vertices == before_vertices); // the game's own bytes, untouched

    // The colour, sent as its power 2.2 (or as stored); another one stays.
    for (const float power : {2.2f, 1.0f}) {
        float rgb[4] = {std::pow(PromptSignColour[0], power), std::pow(PromptSignColour[1], power),
                        std::pow(PromptSignColour[2], power), 0.5f};
        CHECK(ChangePromptColour({0.2f, 0.4f, 0.6f}, rgb));
        CHECK(std::fabs(rgb[1] - std::pow(0.4f, power)) < 1e-6f && rgb[3] == 0.5f);
        CHECK(!ChangePromptColour({0.2f, 0.4f, 0.6f}, rgb));
    }
    float dark[3] = {0.043f, 0.043f, 0.043f};
    CHECK(!ChangePromptColour({1, 1, 1}, dark) && dark[0] == 0.043f);
    CHECK(MaybePrompt(1050) && MaybePrompt(2103) && !MaybePrompt(1053) && !MaybePrompt(0));
}

// What is counted for the log, and the reading of the state file's second line.
static void Counting() {
    PromptTally tally;
    CHECK(!tally.Left());
    tally.Note(0, PromptTally::Replaced), tally.Note(0, PromptTally::Over), tally.Note(0, PromptTally::Colour);
    CHECK(!tally.Left());
    tally.Note(PromptTally::PartOf(2103), PromptTally::Unread);
    CHECK(tally.Left() && tally.parts[1][PromptTally::Unread] == 1 && PromptTally::PartOf(1050) == 0);

    const char* path = std::getenv("BB_BUTTON_LEGEND_STATE_FILE");
    const auto write = [&](const char* text) { std::ofstream(path) << text; };
    CHECK(Current() == Style::Xbox && CurrentPromptRule() == PromptRule::Prints); // as main wrote it
    write("xbox\npages\n");
    CHECK(!Refresh() && CurrentPromptRule() == PromptRule::Pages && Current() == Style::Xbox);
    write("xbox\nbytes\n");
    CHECK(!Refresh() && CurrentPromptRule() == PromptRule::Bytes);
    write("xbox\n");
    CHECK(!Refresh() && CurrentPromptRule() == PromptRule::Prints);
    write("playstation\n");
    CHECK(Refresh() && Current() == Style::PlayStation && !CurrentPrompt(Current()));
    std::remove(path);
}

int main(int argc, char** argv) {
    Drawings();
    Reading();
    Drawing();
    const std::string state = "/tmp/legend-prompt-state." + std::to_string(getpid());
    setenv("BB_BUTTON_LEGEND_STATE_FILE", state.c_str(), 1);
    std::ofstream(state) << "xbox\n";
    Counting();
    GameSet game;
    if (argc > 1) {
        CHECK(LoadGameSet(argv[1], game));
        for (int part = 0; part < 2; ++part) {
            CHECK(FitsPrompt(game.prompt.parts[part], PromptKinds[part]));
        }
        CHECK(MakePrompt(Style::Xbox, &game).parts[0].points == game.prompt.parts[0].points);
        std::printf("the file's: sign %zu/%zu, disk %zu/%zu corners/indices\n", game.prompt.parts[0].points.size() / 3,
                    game.prompt.parts[0].indices.size(), game.prompt.parts[1].points.size() / 3,
                    game.prompt.parts[1].indices.size());
    }
    if (argc > 2) {
        for (const Style style : {Style::Xbox, Style::Nintendo}) {
            for (const GameSet* from : {static_cast<const GameSet*>(nullptr), static_cast<const GameSet*>(&game)}) {
                std::ofstream out(std::string(argv[2]) + (style == Style::Xbox ? "/xbox" : "/nintendo") + (from ? "-game.txt" : "-own.txt"));
                for (const PromptMesh& m : MakePrompt(style, from).parts) {
                    for (size_t i = 0; i < m.indices.size(); ++i) out << m.points[3 * m.indices[i]] << ' ' << m.points[3 * m.indices[i] + 1] << ' ';
                    out << m.colour[0] << ' ' << m.colour[1] << ' ' << m.colour[2] << '\n';
                }
            }
        }
    }
    std::printf(failures ? "legend prompt: %d FAILURES\n" : "legend prompt: PASS\n", failures);
    return failures != 0;
}

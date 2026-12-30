// SPDX-License-Identifier: GPL-2.0-or-later
#include <algorithm>
#include <cmath>
#include <cstring>

#include "video_core/texture_cache/bb_button_legend.h"
#include "video_core/texture_cache/bb_legend_prompt.h"

namespace BbLegend {
namespace {

constexpr uint64_t PrintStart = 0xCBF29CE484222325ull, PrintStep = 0x100000001B3ull;

struct Point {
    double x, y;
};
constexpr double Pi = 3.14159265358979323846;
// The game's disk: middle and radius in its mesh's own space (all at depth 0). Up is +y.
constexpr Point Middle{0.2223, -0.0811};
constexpr double Radius = 0.1053;
// Our letters: as high and wide as the game's Xbox one; stroke as in our other drawings.
constexpr double High = 0.103, Wide = 0.098, Stroke = 0.028;

double Angle(Point p) {
    const double a = std::atan2(p.y, p.x);
    return a < 0 ? a + 2 * Pi : a;
}
double Cross(Point a, Point b) {
    return a.x * b.y - a.y * b.x;
}

/// Where the ray from (0, 0) at this angle leaves the outline: every ray meets it once.
Point Leave(const std::vector<Point>& outline, double angle) {
    const Point ray{std::cos(angle), std::sin(angle)};
    double best = 0;
    for (size_t i = 0; i < outline.size(); ++i) {
        const Point a = outline[i], b = outline[(i + 1) % outline.size()];
        const Point edge{b.x - a.x, b.y - a.y};
        const double turn = Cross(ray, edge);
        if (std::fabs(turn) < 1e-12) continue;
        const double far = Cross(a, edge) / turn, along = Cross(a, ray) / turn;
        if (far > 0 && along > -1e-9 && along < 1 + 1e-9) best = std::max(best, far);
    }
    return {ray.x * best, ray.y * best};
}

void Put(PromptMesh& mesh, Point middle, Point p) {
    mesh.points.insert(mesh.points.end(), {float(middle.x + p.x), float(middle.y + p.y), 0.0f});
}

uint32_t Word(const uint8_t* p) {
    uint32_t v;
    std::memcpy(&v, p, 4);
    return v;
}

} // namespace

uint64_t PromptIndexPrint(const void* indices, uint32_t count, bool wide) {
    const auto* bytes = static_cast<const uint8_t*>(indices);
    uint64_t print = PrintStart;
    for (uint32_t i = 0; i < (count & ~1u); ++i) {
        uint32_t value = 0;
        std::memcpy(&value, bytes + size_t(i) * (wide ? 4 : 2), wide ? 4 : 2);
        print = (print ^ value) * PrintStep;
    }
    return print;
}

uint64_t PromptPointPrint(const uint8_t* vertices, uint32_t count, uint32_t stride) {
    uint64_t print = PrintStart;
    for (uint32_t i = 0; i < count; ++i) {
        for (uint32_t k = 0; k < 3; ++k) {
            print = (print ^ Word(vertices + size_t(i) * stride + 4 * k)) * PrintStep;
        }
    }
    return print;
}

int FindPrompt(const void* indices, uint32_t count, bool wide,
               std::span<const PromptKind, 2> kinds) {
    for (int part = 0; part < 2; ++part) {
        if (count == kinds[part].indices &&
            PromptIndexPrint(indices, count, wide) == kinds[part].index_print) {
            return part;
        }
    }
    return -1;
}

bool FitsPrompt(const PromptMesh& mesh, const PromptKind& kind) {
    const size_t points = mesh.points.size() / 3;
    return points && points <= kind.vertices && mesh.points.size() % 3 == 0 &&
           !mesh.indices.empty() && mesh.indices.size() <= kind.indices &&
           mesh.indices.size() % 3 == 0 &&
           std::ranges::all_of(mesh.points, [](float v) { return std::fabs(v) < 1.0f; }) &&
           std::ranges::all_of(mesh.colour, [](float v) { return v >= 0.0f && v <= 1.0f; }) &&
           std::ranges::all_of(mesh.indices, [&](uint16_t i) { return i < points; });
}

PromptSet DrawPrompt(char letter) {
    // The outline counterclockwise around the point where the strokes meet.
    std::vector<Point> outline;
    Point meet = Middle;
    const double s = Stroke / 2, a = Wide / 2 - s;
    PromptSet set;
    if (letter == 'X') {
        const double h = High / 2, notch = s * h / a;
        outline = {{s, 0},      {a + s, h},   {a - s, h},   {0, notch},  {s - a, h},  {-a - s, h},
                   {-s, 0},     {-a - s, -h}, {s - a, -h},  {0, -notch}, {a - s, -h}, {a + s, -h}};
        set.parts[0].colour = {0.20f, 0.64f, 0.72f};
    } else {
        const double up = High * 0.55, down = High - up;
        meet.y -= (up - down) / 2;
        outline = {{s, -down}, {s, 0},       {a + s, up}, {a - s, up},  {0, s * up / a},
                   {s - a, up}, {-a - s, up}, {-s, 0},     {-s, -down}};
        set.parts[0].colour = {0.87f, 0.82f, 0.16f};
    }
    set.parts[1].colour = {0.24f, 0.24f, 0.24f};
    // Sign and disk share the outline's corners, so no gap shows between them.
    std::vector<Point> circle;
    for (int i = 0; i < 120; ++i) {
        const double turn = 2 * Pi * i / 120;
        circle.push_back({Middle.x - meet.x + Radius * std::cos(turn),
                          Middle.y - meet.y + Radius * std::sin(turn)});
    }
    std::vector<double> angles;
    for (const auto& list : {outline, circle}) {
        for (const Point p : list) angles.push_back(Angle(p));
    }
    std::ranges::sort(angles);
    angles.erase(std::unique(angles.begin(), angles.end(),
                             [](double x, double y) { return y - x < 1e-6; }),
                 angles.end());
    const auto count = uint16_t(angles.size());
    auto& [sign, disk] = set.parts;
    Put(sign, meet, {0, 0});
    for (const double angle : angles) {
        const Point inner = Leave(outline, angle);
        Put(sign, meet, inner);
        Put(disk, meet, inner);
        Put(disk, meet, Leave(circle, angle));
    }
    for (uint16_t i = 0; i < count; ++i) {
        const auto next = uint16_t((i + 1) % count);
        sign.indices.insert(sign.indices.end(), {0, uint16_t(i + 1), uint16_t(next + 1)});
        const auto in = uint16_t(2 * i), in2 = uint16_t(2 * next);
        disk.indices.insert(disk.indices.end(), {in, uint16_t(in + 1), uint16_t(in2 + 1), in,
                                                 uint16_t(in2 + 1), in2});
    }
    return set;
}

PromptSet MakePrompt(Style style, const GameSet* game) {
    if (style == Style::PlayStation) return {};
    if (style == Style::Xbox && game && !game->prompt.parts[0].points.empty()) return game->prompt;
    return DrawPrompt(style == Style::Xbox ? 'Y' : 'X');
}

const PromptSet* CurrentPrompt(Style style) {
    if (style == Style::PlayStation) return nullptr;
    static const std::array<PromptSet, 2> sets{MakePrompt(Style::Xbox, CurrentGameSet()),
                                               MakePrompt(Style::Nintendo, CurrentGameSet())};
    return &sets[style == Style::Nintendo];
}

void WritePromptIndices(const PromptMesh& mesh, uint32_t count, uint16_t* out) {
    const size_t own = std::min<size_t>(mesh.indices.size(), count);
    std::memcpy(out, mesh.indices.data(), own * 2);
    std::fill(out + own, out + count, own ? out[own - 1] : uint16_t(0));
}

void WritePromptVertices(const PromptMesh& mesh, const PromptKind& kind, const uint8_t* original,
                         uint32_t stride, uint32_t at, uint8_t* out) {
    std::memcpy(out, original, size_t(kind.vertices) * stride);
    const size_t points = std::min<size_t>(mesh.points.size() / 3, kind.vertices);
    for (size_t i = 0; i < points; ++i) {
        std::memcpy(out + i * stride + at, mesh.points.data() + 3 * i, 12);
    }
}

bool ChangePromptColour(const std::array<float, 3>& to, float* rgb) {
    for (const float power : {2.2f, 1.0f}) {
        bool same = true;
        for (int c = 0; c < 3; ++c) {
            same &= std::fabs(rgb[c] - std::pow(PromptSignColour[c], power)) < 0.004f;
        }
        if (!same) continue;
        for (int c = 0; c < 3; ++c) rgb[c] = std::pow(to[c], power);
        return true;
    }
    return false;
}

bool ReadPrompt(std::span<const uint8_t> data, PromptSet& set) {
    set = {};
    if (data.size() < 8 || std::memcmp(data.data(), "BBPRM1\0\0", 8)) return false;
    data = data.subspan(8);
    PromptSet read;
    for (size_t part = 0; part < 2; ++part) {
        PromptMesh& mesh = read.parts[part];
        if (data.size() < 20) return false;
        const uint32_t points = Word(data.data()), indices = Word(data.data() + 4);
        if (points > PromptKinds[part].vertices || indices > PromptKinds[part].indices) return false;
        std::memcpy(mesh.colour.data(), data.data() + 8, 12);
        data = data.subspan(20);
        const size_t size = size_t(points) * 12 + size_t(indices) * 2;
        if (data.size() < size) return false;
        mesh.points.resize(size_t(points) * 3);
        mesh.indices.resize(indices);
        std::memcpy(mesh.points.data(), data.data(), size_t(points) * 12);
        std::memcpy(mesh.indices.data(), data.data() + size_t(points) * 12, size_t(indices) * 2);
        data = data.subspan(size);
        if (!FitsPrompt(mesh, PromptKinds[part])) return false;
    }
    if (!data.empty()) return false;
    set = std::move(read);
    return true;
}

} // namespace BbLegend

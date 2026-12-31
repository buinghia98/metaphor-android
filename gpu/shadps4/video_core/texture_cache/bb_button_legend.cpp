// SPDX-License-Identifier: GPL-2.0-or-later
// Our own drawings: discs, plates and a few letters made of strokes, computed here.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>

#include "video_core/texture_cache/bb_button_legend.h"

namespace BbLegend {
namespace {

// ---- the sheets -----------------------------------------------------------------------------
// Places of the cells, measured on the game's sheets (numbers only).
using enum Look;
using B = Button;

constexpr Cell MainCells[] = {
    // the battle menu's larger pictures
    {0, 340, 50, 50, BigLetter, B::Circle},    {0, 394, 50, 50, BigLetter, B::Cross},
    {0, 448, 50, 50, BigLetter, B::Square},    {54, 232, 50, 50, BigLetter, B::Triangle},
    {56, 64, 50, 50, BigLetter, B::Triangle},  {0, 232, 50, 50, BigStick, B::L3},
    {0, 286, 50, 50, BigStick, B::R3},         {0, 176, 52, 52, BigRound, B::Options},
    {0, 64, 52, 52, TiltPlate, B::R1},         {0, 120, 52, 52, TiltPlate, B::R2},
    // black on the screen's light parts
    {64, 0, 50, 50, BlackText, B::L1},         {56, 118, 50, 50, BlackText, B::R1},
    {0, 0, 60, 60, BlackRound, B::Options},
    // the legends
    {172, 0, 50, 50, DarkRound, B::Circle},    {164, 108, 50, 50, WhiteRound, B::Circle},
    {164, 162, 50, 50, DarkRound, B::Cross},   {162, 270, 50, 50, WhiteRound, B::Cross},
    {380, 108, 50, 50, DarkRound, B::Square},  {434, 108, 50, 50, WhiteRound, B::Square},
    {326, 162, 50, 50, DarkRound, B::Triangle}, {380, 162, 50, 50, WhiteRound, B::Triangle},
    {56, 172, 50, 50, DarkPlate, B::L1},       {54, 286, 50, 50, WhitePlate, B::L1},
    {54, 340, 50, 50, DarkPlate, B::L2},       {54, 394, 50, 50, WhitePlate, B::L2},
    {110, 108, 50, 50, DarkPlate, B::R1},      {110, 162, 50, 50, WhitePlate, B::R1},
    {108, 280, 50, 50, DarkPlate, B::R2},      {108, 334, 50, 50, WhitePlate, B::R2},
    {54, 448, 50, 50, DarkStick, B::L3},       {108, 226, 50, 50, WhiteStick, B::L3},
    {108, 388, 50, 50, DarkStick, B::R3},      {108, 442, 50, 50, WhiteStick, B::R3},
    {434, 54, 50, 50, DarkRound, B::Options},  {218, 108, 50, 50, WhiteRound, B::Options},
    {272, 108, 50, 50, DarkRound, B::Touchpad}, {326, 108, 50, 50, WhiteRound, B::Touchpad},
    {218, 162, 50, 50, DarkRound, B::Touchpad}, {272, 162, 50, 50, WhiteRound, B::Touchpad},
};
constexpr Cell MessageCells[] = {
    {0, 0, 48, 48, MsgPlate, B::L1},        {0, 50, 48, 48, MsgPlate, B::L2},
    {0, 100, 48, 48, MsgStick, B::L3},      {50, 100, 48, 48, MsgRound, B::Options},
    {50, 149, 48, 48, MsgPlate, B::R1},     {50, 198, 48, 48, MsgPlate, B::R2},
    {99, 50, 48, 48, MsgStick, B::R3},      {149, 50, 48, 48, MsgRound, B::Cross},
    {198, 50, 48, 48, MsgRound, B::Square}, {99, 100, 48, 47, MsgRound, B::Circle},
    {99, 149, 48, 48, MsgRound, B::Triangle}, {149, 100, 48, 47, MsgRound, B::Touchpad},
};
constexpr Cell TabCells[] = {
    {30, 0, 19, 18, WhiteText, B::L2},
    {30, 19, 19, 17, WhiteText, B::R2},
};

/// The sheets of the PS4 files (the platform's own and the common one).
constexpr uint64_t MainPrints[] = {0x27586815417756c3ull, 0x9d02debe9238a55full};
constexpr uint64_t MessagePrints[] = {0xee55420dadf6f3a4ull, 0x8eb4a2911f813c94ull};
constexpr uint64_t TabPrints[] = {0x850d5649ad21b7b9ull};

constexpr Sheet AllSheets[] = {
    {"buttons", 512, 512, MainCells, MainPrints},
    {"message icons", 256, 256, MessageCells, MessagePrints},
    {"tab plates", 64, 64, TabCells, TabPrints},
};

// ---- drawing --------------------------------------------------------------------------------

struct Colour {
    uint8_t r, g, b;
};
constexpr Colour White{255, 255, 255}, Ink{0, 0, 0}, Dark{80, 80, 80};

struct Canvas {
    int width, height;
    std::vector<uint8_t>& rgba;
    /// Colour over what is there, where `distance(x, y)` (pixels, inside negative) says, within
    /// the box; the edge is one pixel soft.
    template <typename Distance>
    void Fill(const Cell& clip, Colour colour, Distance distance) {
        for (int y = std::max(clip.y, 0); y < std::min(clip.y + clip.h, height); ++y) {
            for (int x = std::max(clip.x, 0); x < std::min(clip.x + clip.w, width); ++x) {
                const float cover =
                    std::clamp(0.5f - distance(float(x) + 0.5f, float(y) + 0.5f), 0.0f, 1.0f);
                if (cover <= 0) continue;
                uint8_t* p = rgba.data() + size_t(y * width + x) * 4;
                const float under = p[3] / 255.0f, out = cover + under * (1 - cover);
                const uint8_t c[3] = {colour.r, colour.g, colour.b};
                for (int i = 0; i < 3; ++i) {
                    p[i] = uint8_t((c[i] * cover + p[i] * under * (1 - cover)) / out + 0.5f);
                }
                p[3] = uint8_t(out * 255 + 0.5f);
            }
        }
    }
};

float Segment(float x, float y, float ax, float ay, float bx, float by) {
    const float dx = bx - ax, dy = by - ay, len = dx * dx + dy * dy;
    const float t = len > 0 ? std::clamp(((x - ax) * dx + (y - ay) * dy) / len, 0.0f, 1.0f) : 0.0f;
    return std::hypot(x - ax - t * dx, y - ay - t * dy);
}
float Plate(float x, float y, float cx, float cy, float hw, float hh, float r) {
    const float qx = std::fabs(x - cx) - hw + r, qy = std::fabs(y - cy) - hh + r;
    return std::hypot(std::max(qx, 0.0f), std::max(qy, 0.0f)) + std::min(std::max(qx, qy), 0.0f) - r;
}

/// The strokes of the letters in a box 0..1 wide and high: pairs of points, -1 lifts the pen.
std::span<const float> Strokes(char letter) {
    static constexpr float A[] = {0, 1, .5f, 0, 1, 1, -1, .2f, .66f, .8f, .66f};
    static constexpr float BLetter[] = {0, 0, 0, 1, .68f, 1, .96f, .86f, 1, .7f, .9f, .56f, .66f,
                                        .48f, 0, .48f, -1, 0, 0, .64f, 0, .9f, .12f, .92f, .26f,
                                        .86f, .4f, .66f, .48f};
    static constexpr float L[] = {.08f, 0, .08f, 1, 1, 1};
    static constexpr float R[] = {0, 1, 0, 0, .68f, 0, .94f, .12f, .96f, .3f, .86f, .46f, .66f,
                                  .52f, 0, .52f, -1, .5f, .52f, 1, 1};
    static constexpr float S[] = {.94f, .14f, .7f, 0, .28f, 0, .04f, .16f, .06f, .36f, .28f,
                                  .48f, .72f, .54f, .96f, .68f, .96f, .86f, .72f, 1, .28f, 1,
                                  .02f, .84f};
    static constexpr float T[] = {0, 0, 1, 0, -1, .5f, 0, .5f, 1};
    static constexpr float X[] = {0, 0, 1, 1, -1, 1, 0, 0, 1};
    static constexpr float Y[] = {0, 0, .5f, .5f, 1, 0, -1, .5f, .5f, .5f, 1};
    static constexpr float Z[] = {0, 0, 1, 0, 0, 1, 1, 1};
    switch (letter) {
    case 'A': return A;
    case 'B': return BLetter;
    case 'L': return L;
    case 'R': return R;
    case 'S': return S;
    case 'T': return T;
    case 'X': return X;
    case 'Y': return Y;
    case 'Z': return Z;
    default: return {};
    }
}

/// `text` centred on (cx, cy), capital height `high`, turned by `turn` radians.
void Text(Canvas& canvas, const Cell& cell, std::string_view text, float cx, float cy, float high,
          Colour colour, float turn = 0, float room = 1e9f) {
    if (text.empty() || text.size() > 2) return;
    const float weight = std::max(high * 0.20f, 2.2f);     // as heavy as the game's condensed type
    const float gap = weight + high * 0.13f;
    float wide = high * (text.size() > 1 ? 0.48f : 0.62f);
    if (text.size() > 1) wide = std::min(wide, (room - weight - gap) / 2); // the narrow tab cells
    const float total = wide * text.size() + gap * (text.size() - 1);
    const float c = std::cos(turn), s = std::sin(turn);
    for (size_t n = 0; n < text.size(); ++n) {
        const float left = -total / 2 + n * (wide + gap), top = -(high - weight) / 2;
        const std::span<const float> points = Strokes(text[n]);
        canvas.Fill(cell, colour, [&](float px, float py) {
            const float x = (px - cx) * c + (py - cy) * s, y = -(px - cx) * s + (py - cy) * c;
            float best = 1e9f;
            bool pen = false;
            float ax = 0, ay = 0;
            for (size_t i = 0; i < points.size();) {
                if (points[i] < 0) {
                    pen = false;
                    ++i;
                    continue;
                }
                const float bx = left + points[i] * wide, by = top + points[i + 1] * (high - weight);
                i += 2;
                if (pen) best = std::min(best, Segment(x, y, ax, ay, bx, by));
                ax = bx, ay = by, pen = true;
            }
            return best - weight / 2;
        });
    }
}

void Disc(Canvas& canvas, const Cell& cell, float cx, float cy, float r, Colour colour) {
    canvas.Fill(cell, colour, [=](float x, float y) { return std::hypot(x - cx, y - cy) - r; });
}

/// The signs of the two middle buttons: Xbox menu (three lines) and view (two windows),
/// Nintendo plus and minus.
void Sign(Canvas& canvas, const Cell& cell, Style style, Button button, float cx, float cy,
          float size, Colour colour, Colour behind) {
    const float w = std::max(size * 0.13f, 1.8f);
    const auto line = [&](float ax, float ay, float bx, float by, float wide) {
        canvas.Fill(cell, colour,
                    [=](float x, float y) { return Segment(x, y, ax, ay, bx, by) - wide / 2; });
    };
    if (style == Style::Nintendo) {
        line(cx - size * 0.5f, cy, cx + size * 0.5f, cy, w * 1.5f);
        if (button == Button::Options) line(cx, cy - size * 0.5f, cx, cy + size * 0.5f, w * 1.5f);
        return;
    }
    if (button == Button::Options) {
        for (int i = -1; i <= 1; ++i) {
            line(cx - size * 0.45f, cy + i * size * 0.32f, cx + size * 0.45f, cy + i * size * 0.32f, w);
        }
        return;
    }
    const float half = size * 0.28f, shift = size * 0.14f;
    const auto window = [&](float x0, float y0) {
        canvas.Fill(cell, behind, [=](float x, float y) {
            return Plate(x, y, x0, y0, half + w, half + w, 1.5f);
        });
        canvas.Fill(cell, colour, [=](float x, float y) {
            return std::fabs(Plate(x, y, x0, y0, half, half, 1.0f)) - w / 2;
        });
    };
    window(cx - shift, cy - shift);
    window(cx + shift, cy + shift);
}

/// What stands on the button: a name (drawn as letters), or nothing for the signed ones.
std::string_view Letters(Style style, Button button) {
    if (button == Button::Options || button == Button::Touchpad) return {};
    return Name(style, button);
}

void Stick(Canvas& canvas, const Cell& cell, Style style, Button button, float cx, float cy,
           float scale, bool white) {
    const Colour fill = white ? White : Dark, letters = white ? Dark : White;
    const auto shape = [&](float grow, Colour colour) {
        canvas.Fill(cell, colour, [=](float x, float y) {
            // An oval head and a short neck below.
            const float rx = 15.5f * scale, ry = 12.5f * scale;
            const float head = (std::hypot((x - cx) / rx, (y - cy) / ry) - 1) * ry;
            const float neck = Plate(x, y, cx, cy + 11.5f * scale, 6.5f * scale, 5 * scale, 4 * scale);
            return std::min(head, neck) - grow;
        });
    };
    shape(1.6f * scale, White);
    shape(0, fill);
    const float top = cy - 19 * scale;
    canvas.Fill(cell, White, [=](float x, float y) { // the arrow: pressed down
        const float half = 6 * scale * (1 - (y - top) / (5.5f * scale));
        return std::max({std::fabs(x - cx) - half, top - y, y - top - 5.5f * scale});
    });
    const std::string_view text = Letters(style, button);
    Text(canvas, cell, text, cx, cy, 13 * scale, letters);
}

void DrawCell(Canvas& canvas, const Cell& cell, Style style) {
    const float x = float(cell.x), y = float(cell.y);
    const float cx = x + cell.w / 2.0f, cy = y + cell.h / 2.0f;
    const std::string_view text = Letters(style, cell.button);
    const bool signs = text.empty();
    const auto round = [&](float ox, float oy, float r, Colour rim, float wide, Colour fill,
                           Colour mark, float high) {
        if (wide > 0) Disc(canvas, cell, ox, oy, r, rim);
        Disc(canvas, cell, ox, oy, r - wide, fill);
        if (signs) {
            Sign(canvas, cell, style, cell.button, ox, oy, high * 1.1f, mark, fill);
        } else {
            Text(canvas, cell, text, ox, oy, high, mark);
        }
    };
    const auto plate = [&](float ox, float oy, float hw, float hh, bool white) {
        canvas.Fill(cell, White, [=](float px, float py) { return Plate(px, py, ox, oy, hw, hh, 5); });
        if (!white) {
            canvas.Fill(cell, Dark, [=](float px, float py) {
                return Plate(px, py, ox, oy, hw - 1.6f, hh - 1.6f, 3.5f);
            });
        }
        Text(canvas, cell, text, ox, oy, hh * 1.15f, white ? Dark : White);
    };
    switch (cell.look) {
    case DarkRound:
        round(cx, cy, 15.5f, White, 1.6f, Dark, White, 16);
        break;
    case WhiteRound:
        round(cx, cy, 15.5f, White, 0, White, Dark, 16);
        break;
    case DarkPlate:
    case WhitePlate:
        plate(cx, cy, 15, 13, cell.look == WhitePlate);
        break;
    case DarkStick:
    case WhiteStick:
        Stick(canvas, cell, style, cell.button, cx, y + 26, 1.0f, cell.look == WhiteStick);
        break;
    case BigStick:
        Stick(canvas, cell, style, cell.button, cx, y + 26, 1.15f, true);
        break;
    case BigLetter:
        Text(canvas, cell, text, cx, cy, 26, White);
        break;
    case TiltPlate: {
        const float turn = 0.21f, c = std::cos(turn), s = std::sin(turn);
        const auto turned = [&](float hw, float hh, float r, Colour colour) {
            canvas.Fill(cell, colour, [=](float px, float py) {
                const float u = (px - cx) * c + (py - cy) * s, v = -(px - cx) * s + (py - cy) * c;
                return Plate(u, v, 0, 0, hw, hh, r);
            });
        };
        turned(18, 14.5f, 7, Ink);
        turned(14, 10.5f, 4, White);
        Text(canvas, cell, text, cx, cy, 14, Ink, turn);
        break;
    }
    case BigRound:
        round(cx - 2, cy + 1, 21, Ink, 3.5f, White, Ink, 18);
        break;
    case BlackRound:
        round(cx, cy, 23, Ink, 0, Ink, White, 22);
        break;
    case BlackText:
        Text(canvas, cell, text, x + 24, y + 24, 17, Ink);
        break;
    case WhiteText:
        Text(canvas, cell, text, cx, y + cell.h / 2.0f, 14, White, 0, cell.w - 1.0f);
        break;
    case MsgRound:
        round(x + 24, y + (cell.h < 48 ? 31 : 32), 15, White, 1.6f, Dark, White, 16);
        break;
    case MsgPlate:
        plate(x + 24, y + 33, 15, 13, false);
        break;
    case MsgStick:
        Stick(canvas, cell, style, cell.button, x + 24, y + 31, 0.98f, false);
        break;
    }
}

// ---- with the game's own Xbox set ------------------------------------------------------------

using Pixels = std::vector<uint8_t>;
struct Box {
    int x0 = 1 << 30, y0 = 1 << 30, x1 = 0, y1 = 0;
    void Add(int x, int y) {
        x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x + 1), y1 = std::max(y1, y + 1);
    }
    bool Empty() const { return x1 <= x0; }
    float Cx() const { return (x0 + x1) / 2.0f; }
    float Cy() const { return (y0 + y1) / 2.0f; }
};
/// A cell's place only (for blits and erasing).
Cell At(int x, int y, int w = 50, int h = 50) {
    return {x, y, w, h, DarkRound, Button::Cross};
}

Box Shown(const Pixels& rgba, int width, const Cell& cell) {
    Box box;
    for (int y = cell.y; y < cell.y + cell.h; ++y) {
        for (int x = cell.x; x < cell.x + cell.w; ++x) {
            if (rgba[size_t(y * width + x) * 4 + 3] > 40) box.Add(x, y);
        }
    }
    return box;
}

void Clear(Pixels& rgba, int width, const Cell& cell) {
    for (int y = cell.y; y < cell.y + cell.h; ++y) {
        std::memset(rgba.data() + size_t(y * width + cell.x) * 4, 0, size_t(cell.w) * 4);
    }
}

/// What `from` (of the 512 sheet) shows, put with its middle at (cx, cy), inside `to`.
void Blit(Pixels& to_rgba, int to_width, const Cell& to, float cx, float cy, const Pixels& from_rgba,
          const Cell& from) {
    const Box box = Shown(from_rgba, 512, from);
    if (box.Empty()) return;
    const int dx = int(std::floor(cx - box.Cx() + 0.5f)), dy = int(std::floor(cy - box.Cy() + 0.5f));
    Clear(to_rgba, to_width, to);
    for (int y = from.y; y < from.y + from.h; ++y) {
        for (int x = from.x; x < from.x + from.w; ++x) {
            const int tx = x + dx, ty = y + dy;
            if (tx < to.x || ty < to.y || tx >= to.x + to.w || ty >= to.y + to.h) continue;
            std::memcpy(to_rgba.data() + size_t(ty * to_width + tx) * 4,
                        from_rgba.data() + size_t(y * 512 + x) * 4, 4);
        }
    }
}

/// Takes the letters or the sign off a button of the set and leaves its shape: the fill colour is
/// what the middle mostly is; whatever is not reached from outside (transparent, or farther than
/// `reach` of the half size) through other colours becomes that. Returns where the old mark was
/// and its colour.
struct Mark {
    Box box;
    Colour ink{255, 255, 255}, fill{0, 0, 0};
};
Mark Erase(Pixels& rgba, const Cell& cell, float reach) {
    Mark mark;
    const Box whole = Shown(rgba, 512, cell);
    if (whole.Empty()) return mark;
    const float cx = whole.Cx(), cy = whole.Cy();
    const float rx = (whole.x1 - whole.x0) / 2.0f, ry = (whole.y1 - whole.y0) / 2.0f;
    const auto px = [&](int x, int y) { return rgba.data() + size_t(y * 512 + x) * 4; };
    const auto from_middle = [&](int x, int y) {
        return std::hypot((x + 0.5f - cx) / rx, (y + 0.5f - cy) / ry);
    };
    int count[512]{}, sum[512][3]{};
    for (int y = cell.y; y < cell.y + cell.h; ++y) {
        for (int x = cell.x; x < cell.x + cell.w; ++x) {
            const uint8_t* p = px(x, y);
            if (p[3] < 250 || from_middle(x, y) > reach) continue;
            const int bin = (p[0] >> 5) << 6 | (p[1] >> 5) << 3 | p[2] >> 5;
            ++count[bin];
            for (int c = 0; c < 3; ++c) sum[bin][c] += p[c];
        }
    }
    const int best = int(std::max_element(count, count + 512) - count);
    if (!count[best]) return mark;
    const int fill[3] = {sum[best][0] / count[best], sum[best][1] / count[best], sum[best][2] / count[best]};
    mark.fill = {uint8_t(fill[0]), uint8_t(fill[1]), uint8_t(fill[2])};
    const auto away = [&](const uint8_t* p) {
        return std::max({std::abs(p[0] - fill[0]), std::abs(p[1] - fill[1]), std::abs(p[2] - fill[2])});
    };
    const auto like_fill = [&](int x, int y) { return px(x, y)[3] >= 250 && away(px(x, y)) < 24; };
    std::vector<uint8_t> reached(size_t(cell.w) * cell.h, 0);
    std::vector<std::pair<int, int>> todo;
    const auto visit = [&](int x, int y) {
        if (x < cell.x || y < cell.y || x >= cell.x + cell.w || y >= cell.y + cell.h) return;
        uint8_t& r = reached[size_t(y - cell.y) * cell.w + x - cell.x];
        if (!r && !like_fill(x, y)) r = 1, todo.push_back({x, y});
    };
    for (int y = cell.y; y < cell.y + cell.h; ++y) {
        for (int x = cell.x; x < cell.x + cell.w; ++x) {
            if (px(x, y)[3] < 128 || from_middle(x, y) > reach) visit(x, y);
        }
    }
    while (!todo.empty()) {
        const auto [x, y] = todo.back();
        todo.pop_back();
        visit(x + 1, y), visit(x - 1, y), visit(x, y + 1), visit(x, y - 1);
    }
    int farthest = 0;
    for (int y = cell.y; y < cell.y + cell.h; ++y) {
        for (int x = cell.x; x < cell.x + cell.w; ++x) {
            uint8_t* p = px(x, y);
            if (reached[size_t(y - cell.y) * cell.w + x - cell.x] || from_middle(x, y) > reach) continue;
            const int d = away(p);
            if (d > 60) mark.box.Add(x, y);
            if (d > farthest) farthest = d, mark.ink = {p[0], p[1], p[2]};
            p[0] = uint8_t(fill[0]), p[1] = uint8_t(fill[1]), p[2] = uint8_t(fill[2]), p[3] = 255;
        }
    }
    return mark;
}

/// The Nintendo sheet out of the game's Xbox one. By position: B A Y X for the Xbox A B X Y, so
/// each pair of face buttons changes places; the other names are ours on the set's own shapes.
void MakeNintendo(Pixels& rgba, const Pixels& game) {
    static constexpr int Faces[][4] = {
        // to x, y <- from x, y
        {164, 162, 172, 0},   {172, 0, 164, 162},   {380, 108, 326, 162}, {326, 162, 380, 108}, // dark
        {162, 270, 164, 108}, {164, 108, 162, 270}, {434, 108, 380, 162}, {380, 162, 434, 108}, // white
        {0, 394, 0, 340},     {0, 340, 0, 394},     {0, 448, 54, 232},    {54, 232, 0, 448},    // letters
        {56, 64, 0, 448},
    };
    for (const auto& f : Faces) {
        const Cell to = At(f[0], f[1]);
        const Box box = Shown(game, 512, to);
        if (!box.Empty()) Blit(rgba, 512, to, box.Cx(), box.Cy(), game, At(f[2], f[3]));
    }
    Canvas canvas{512, 512, rgba};
    // share shows a dot in the set: the view button's disk under the minus
    for (const auto& [to_x, from_x] : {std::pair(272, 218), std::pair(326, 272)}) {
        if (!Shown(game, 512, At(from_x, 162)).Empty()) {
            Blit(rgba, 512, At(to_x, 108), to_x + 25.0f, 133.0f, game, At(from_x, 162));
        }
    }
    struct Signed {
        Cell cell;
        Button button;
        float reach;
    };
    const Signed signs[] = {
        {At(434, 54), Button::Options, 0.74f},    {At(218, 108), Button::Options, 0.74f},
        {At(272, 108), Button::Touchpad, 0.74f},  {At(326, 108), Button::Touchpad, 0.74f},
        {At(218, 162), Button::Touchpad, 0.74f},  {At(272, 162), Button::Touchpad, 0.74f},
        {At(0, 176, 52, 52), Button::Options, 0.58f}, {At(0, 0, 60, 60), Button::Options, 0.66f},
    };
    for (const Signed& s : signs) {
        const Mark mark = Erase(rgba, s.cell, s.reach);
        if (mark.box.Empty()) continue;
        const float size = std::max(mark.box.x1 - mark.box.x0, mark.box.y1 - mark.box.y0) * 1.05f;
        Sign(canvas, s.cell, Style::Nintendo, s.button, mark.box.Cx(), mark.box.Cy(), size, mark.ink,
             mark.fill);
    }
    for (const Cell& cell : MainCells) {
        const bool plate = cell.look == DarkPlate || cell.look == WhitePlate;
        if (!plate && cell.look != TiltPlate && cell.look != BlackText) continue;
        const std::string_view text = Name(Style::Nintendo, cell.button);
        if (cell.look == BlackText) {
            const Box box = Shown(game, 512, cell);
            if (box.Empty()) continue;
            Clear(rgba, 512, cell);
            Text(canvas, cell, text, box.Cx(), box.Cy(), float(box.y1 - box.y0), Ink);
            continue;
        }
        if (cell.look == TiltPlate && cell.button == Button::R2) {
            // The set's RT letters run into their plate's edge: ZR goes on the RB plate.
            const Box box = Shown(game, 512, At(0, 120, 52, 52));
            if (!box.Empty()) Blit(rgba, 512, cell, box.Cx(), box.Cy(), game, At(0, 64, 52, 52));
        }
        const Mark mark = Erase(rgba, cell, plate ? 0.95f : 0.55f);
        if (mark.box.Empty()) continue;
        // The tilted pictures' letters lean with their plate.
        const float turn = cell.look == TiltPlate ? 0.21f : 0.0f;
        const float high = (mark.box.y1 - mark.box.y0) * (turn != 0 ? 0.75f : 1.0f);
        Text(canvas, cell, text, mark.box.Cx(), mark.box.Cy(), high, mark.ink, turn,
             (mark.box.x1 - mark.box.x0) * 1.15f);
    }
}

/// The message icons that the button sheet has a picture for: message cell, its middle, the
/// button cell. (The d-pad's are changed too, so that both sheets show one d-pad.)
struct Borrow {
    Cell to;
    float cx, cy;
    int from_x, from_y;
};
std::vector<Borrow> Borrows() {
    std::vector<Borrow> list;
    for (const Cell& cell : MessageCells) {
        const bool stick = cell.look == MsgStick;
        const float cx = cell.x + 24.0f, cy = cell.y + (stick || cell.h < 48 ? 31.0f : 32.0f);
        const Look want = stick ? DarkStick : cell.look == MsgPlate ? DarkPlate : DarkRound;
        for (const Cell& from : MainCells) {
            const bool dot = from.x == 272 && from.y == 108; // the set's "share": only a dot
            if (from.look == want && from.button == cell.button && !dot) {
                list.push_back({cell, cx, cy, from.x, from.y});
                break;
            }
        }
    }
    static constexpr int Pads[][4] = {
        {149, 0, 218, 54},  {0, 199, 162, 432},  {50, 0, 280, 0},   {99, 0, 388, 0},
        {0, 149, 162, 324}, {199, 0, 326, 54},   {50, 50, 110, 54}, {99, 199, 162, 216},
    };
    for (const auto& p : Pads) {
        const Cell to = At(p[0], p[1], 48, 48);
        list.push_back({to, p[0] + 24.0f, p[1] + (p[1] >= 199 ? 31.0f : 32.0f), p[2], p[3]});
    }
    return list;
}

} // namespace

const char* Name(Style style, Button button) {
    static constexpr const char* names[3][12] = {
        {"cross", "circle", "square", "triangle", "L1", "R1", "L2", "R2", "L3", "R3", "options",
         "touchpad"},
        {"A", "B", "X", "Y", "LB", "RB", "LT", "RT", "LS", "RS", "menu", "view"},
        {"B", "A", "Y", "X", "L", "R", "ZL", "ZR", "L", "R", "plus", "minus"},
    };
    return names[size_t(style)][size_t(button)];
}

Style Parse(const char* value) {
    const std::string_view text = value ? value : "";
    return text == "xbox" ? Style::Xbox : text == "nintendo" ? Style::Nintendo : Style::PlayStation;
}

namespace {

const char* StateFile() {
    static const char* path = std::getenv("BB_BUTTON_LEGEND_STATE_FILE");
    return path && *path ? path : nullptr;
}

std::atomic<PromptRule>& Rule() {
    static std::atomic<PromptRule> rule = [] {
        const char* env = std::getenv("BB_LEGEND_PAGES");
        return env && env[0] == '1' ? PromptRule::Pages : PromptRule::Prints;
    }();
    return rule;
}

bool ReadState(Style& style) {
    std::FILE* f = StateFile() ? std::fopen(StateFile(), "rb") : nullptr;
    if (!f) return false;
    char text[32]{};
    const size_t n = std::fread(text, 1, sizeof(text) - 1, f);
    std::fclose(f);
    const std::string_view all(text, n), word = all.substr(0, all.find_first_of("\r\n"));
    for (const Style s : {Style::PlayStation, Style::Xbox, Style::Nintendo}) {
        static constexpr std::string_view words[] = {"playstation", "xbox", "nintendo"};
        if (word == words[size_t(s)]) {
            style = s;
            static const PromptRule start = Rule().load(std::memory_order_relaxed);
            const size_t line = all.find('\n');
            const std::string_view second = line != std::string_view::npos ? all.substr(line + 1) : "";
            Rule().store(second.starts_with("pages")   ? PromptRule::Pages
                         : second.starts_with("bytes") ? PromptRule::Bytes
                                                       : start,
                         std::memory_order_relaxed);
            return true;
        }
    }
    return false;
}

std::atomic<Style>& Chosen() {
    static std::atomic<Style> chosen = [] {
        Style style = Parse(std::getenv("BB_BUTTON_LEGEND"));
        ReadState(style);
        return style;
    }();
    return chosen;
}

} // namespace

bool Live() {
    return StateFile() != nullptr;
}

Style Current() {
    return Chosen().load(std::memory_order_relaxed);
}

PromptRule CurrentPromptRule() {
    return Rule().load(std::memory_order_relaxed);
}

bool Refresh() {
    Style style = Current();
    return ReadState(style) && Chosen().exchange(style, std::memory_order_relaxed) != style;
}

uint64_t Fingerprint(const uint8_t* blocks, size_t bytes) {
    uint64_t sum = 0;
    for (size_t at = 0; at + 16 <= bytes; at += 16) {
        uint64_t a, b;
        std::memcpy(&a, blocks + at, 8);
        std::memcpy(&b, blocks + at + 8, 8);
        if (!(a | b)) continue;
        uint64_t h = (a ^ 0x9E3779B97F4A7C15ull) * 0xBF58476D1CE4E5B9ull;
        h = (h ^ (h >> 29) ^ b) * 0x94D049BB133111EBull;
        sum += h ^ (h >> 32);
    }
    return sum;
}

std::span<const Sheet> Sheets() {
    return AllSheets;
}

const Sheet* Find(int width, int height, const uint8_t* blocks, size_t bytes) {
    for (const Sheet& sheet : AllSheets) {
        if (sheet.width != width || sheet.height != height) continue;
        const uint64_t print = Fingerprint(blocks, bytes);
        for (const uint64_t known : sheet.fingerprints) {
            if (print == known) return &sheet;
        }
    }
    return nullptr;
}

bool LoadGameSet(const char* path, GameSet& set) {
    constexpr size_t Blocks = 128 * 128 * 16, Rgba = 512 * 512 * 4;
    set = {};
    std::FILE* f = path && *path ? std::fopen(path, "rb") : nullptr;
    if (!f) return false;
    char head[8];
    GameSet read{std::vector<uint8_t>(Blocks), std::vector<uint8_t>(Rgba)};
    std::vector<uint8_t> rest(32768); // the prompt's meshes are smaller
    const bool whole = std::fread(head, 1, 8, f) == 8 && !std::memcmp(head, "BBBTN1\0\0", 8) &&
                       std::fread(read.blocks.data(), 1, Blocks, f) == Blocks &&
                       std::fread(read.rgba.data(), 1, Rgba, f) == Rgba;
    rest.resize(whole ? std::fread(rest.data(), 1, rest.size(), f) : 0);
    std::fclose(f);
    if (!whole || (!rest.empty() && !ReadPrompt(rest, read.prompt))) return false;
    set = std::move(read);
    return true;
}

const GameSet* CurrentGameSet() {
    static const auto set = [] {
        GameSet made;
        const char* path = std::getenv("BB_BUTTON_SHEET");
        if (path && !LoadGameSet(path, made)) {
            std::printf("Button legend: the game's button sheet cannot be read, our drawings instead\n");
        }
        return made;
    }();
    return set.rgba.empty() ? nullptr : &set;
}

std::vector<uint8_t> Draw(const Sheet& sheet, Style style, const GameSet* game) {
    std::vector<uint8_t> rgba(size_t(sheet.width) * sheet.height * 4, 0);
    if (style == Style::PlayStation) return rgba;
    const bool buttons = sheet.cells.data() == MainCells, messages = sheet.cells.data() == MessageCells;
    if (game && buttons) {
        rgba = game->rgba;
        if (style == Style::Nintendo) MakeNintendo(rgba, game->rgba);
        return rgba;
    }
    Canvas canvas{sheet.width, sheet.height, rgba};
    for (const Cell& cell : sheet.cells) DrawCell(canvas, cell, style);
    if (game && messages) {
        const std::vector<uint8_t> set = Draw(AllSheets[0], style, game);
        for (const Borrow& b : Borrows()) {
            Blit(rgba, sheet.width, b.to, b.cx, b.cy, set, At(b.from_x, b.from_y));
        }
    }
    return rgba;
}

namespace {

/// What a block loses: alpha as it is, colour by how much of the pixel shows.
int Loss(const uint8_t* want, const int got[4]) {
    const int a = got[3] - want[3];
    int colour = 0;
    for (int c = 0; c < 3; ++c) colour += (got[c] - want[c]) * (got[c] - want[c]);
    return a * a * 3 + colour * want[3] / 255;
}

struct Bits {
    uint8_t* out;
    int bit = 0;
    void Put(int value, int count) {
        for (int i = 0; i < count; ++i, ++bit) out[bit / 8] |= uint8_t((value >> i & 1) << (bit % 8));
    }
};

/// Mode 6: one line through colour and alpha, 16 steps.
int Mode6(const uint8_t rgba[64], uint8_t out[16]) {
    static constexpr int Weight[16] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};
    int first = 0, second = 0, far = -1;
    for (int i = 0; i < 16; ++i) {
        for (int j = i; j < 16; ++j) {
            int d = 0;
            for (int c = 0; c < 4; ++c) {
                const int diff = rgba[4 * i + c] - rgba[4 * j + c];
                d += diff * diff;
            }
            if (d > far) far = d, first = i, second = j;
        }
    }
    int ends[2][4], low[2];
    for (int e = 0; e < 2; ++e) {
        const uint8_t* colour = rgba + 4 * (e ? second : first);
        int best = 1 << 30;
        for (int p = 0; p < 2; ++p) {
            int error = 0, q[4];
            for (int c = 0; c < 4; ++c) {
                q[c] = std::clamp((colour[c] - p + 1) / 2, 0, 127);
                error += std::abs(q[c] * 2 + p - colour[c]);
            }
            if (error < best) {
                best = error;
                low[e] = p;
                std::copy(q, q + 4, ends[e]);
            }
        }
    }
    int index[16], total = 0;
    for (int i = 0; i < 16; ++i) {
        int best = 1 << 30;
        for (int k = 0; k < 16; ++k) {
            int got[4];
            for (int c = 0; c < 4; ++c) {
                const int a = ends[0][c] * 2 + low[0], b = ends[1][c] * 2 + low[1];
                got[c] = ((64 - Weight[k]) * a + Weight[k] * b + 32) >> 6;
            }
            const int error = Loss(rgba + 4 * i, got);
            if (error < best) best = error, index[i] = k;
        }
        total += best;
    }
    if (index[0] >= 8) { // the first index is stored without its top bit
        std::swap(ends[0], ends[1]);
        std::swap(low[0], low[1]);
        for (int& k : index) k = 15 - k;
    }
    std::memset(out, 0, 16);
    Bits bits{out};
    bits.Put(1 << 6, 7);
    for (int c = 0; c < 4; ++c) {
        bits.Put(ends[0][c], 7);
        bits.Put(ends[1][c], 7);
    }
    bits.Put(low[0], 1);
    bits.Put(low[1], 1);
    for (int i = 0; i < 16; ++i) bits.Put(index[i], i ? 4 : 3);
    return total;
}

/// Mode 5: colour and alpha apart, 4 steps each; the colour of unseen pixels does not count.
int Mode5(const uint8_t rgba[64], uint8_t out[16]) {
    static constexpr int Weight[4] = {0, 21, 43, 64};
    int dark = -1, light = -1, far = -1, alpha[2] = {255, 0};
    for (int i = 0; i < 16; ++i) {
        const uint8_t* p = rgba + 4 * i;
        alpha[0] = std::min<int>(alpha[0], p[3]);
        alpha[1] = std::max<int>(alpha[1], p[3]);
        if (p[3] < 8) continue;
        for (int j = i; j < 16; ++j) {
            const uint8_t* q = rgba + 4 * j;
            if (q[3] < 8) continue;
            int d = 0;
            for (int c = 0; c < 3; ++c) d += (p[c] - q[c]) * (p[c] - q[c]);
            if (d > far) far = d, dark = i, light = j;
        }
    }
    int ends[2][3];
    for (int c = 0; c < 3; ++c) {
        ends[0][c] = dark < 0 ? 0 : rgba[4 * dark + c] >> 1;
        ends[1][c] = light < 0 ? 0 : rgba[4 * light + c] >> 1;
    }
    const auto expand = [](int v) { return v << 1 | v >> 6; };
    int colour[16], alphas[16], total = 0;
    for (int i = 0; i < 16; ++i) {
        const uint8_t* want = rgba + 4 * i;
        int best_colour = 1 << 30, best_alpha = 1 << 30;
        for (int k = 0; k < 4; ++k) {
            int error = 0;
            for (int c = 0; c < 3; ++c) {
                const int got = ((64 - Weight[k]) * expand(ends[0][c]) + Weight[k] * expand(ends[1][c]) + 32) >> 6;
                error += (got - want[c]) * (got - want[c]);
            }
            if (error < best_colour) best_colour = error, colour[i] = k;
            const int a = ((64 - Weight[k]) * alpha[0] + Weight[k] * alpha[1] + 32) >> 6;
            const int off = (a - want[3]) * (a - want[3]);
            if (off < best_alpha) best_alpha = off, alphas[i] = k;
        }
        total += best_alpha * 3 + best_colour * want[3] / 255;
    }
    if (colour[0] >= 2) {
        std::swap(ends[0], ends[1]);
        for (int& k : colour) k = 3 - k;
    }
    if (alphas[0] >= 2) {
        std::swap(alpha[0], alpha[1]);
        for (int& k : alphas) k = 3 - k;
    }
    std::memset(out, 0, 16);
    Bits bits{out};
    bits.Put(1 << 5, 6);
    bits.Put(0, 2); // no channel swapped with alpha
    for (int c = 0; c < 3; ++c) {
        bits.Put(ends[0][c], 7);
        bits.Put(ends[1][c], 7);
    }
    bits.Put(alpha[0], 8);
    bits.Put(alpha[1], 8);
    for (int i = 0; i < 16; ++i) bits.Put(colour[i], i ? 2 : 1);
    for (int i = 0; i < 16; ++i) bits.Put(alphas[i], i ? 2 : 1);
    return total;
}

} // namespace

void EncodeBlock(const uint8_t rgba[64], uint8_t out[16]) {
    uint8_t other[16];
    const int six = Mode6(rgba, out);
    if (six != 0 && Mode5(rgba, other) < six) std::memcpy(out, other, 16);
}

std::vector<Region> Build(const Sheet& sheet, Style style, const GameSet* game) {
    std::vector<Region> regions;
    if (style == Style::PlayStation) return regions;
    const std::vector<uint8_t> rgba = Draw(sheet, style, game);
    std::vector<Cell> cells(sheet.cells.begin(), sheet.cells.end());
    if (game && sheet.cells.data() == MainCells) {
        // The whole sheet: the game's own blocks, and ours only where a picture was changed.
        Region whole{0, 0, sheet.width, sheet.height, game->blocks};
        for (int by = 0; by < sheet.height / 4; ++by) {
            for (int bx = 0; bx < sheet.width / 4; ++bx) {
                uint8_t block[64];
                bool changed = false;
                for (int row = 0; row < 4; ++row) {
                    const size_t at = size_t((4 * by + row) * sheet.width + 4 * bx) * 4;
                    std::memcpy(block + 16 * row, rgba.data() + at, 16);
                    changed |= std::memcmp(block + 16 * row, game->rgba.data() + at, 16) != 0;
                }
                if (changed) {
                    EncodeBlock(block, whole.data.data() + size_t(by * (sheet.width / 4) + bx) * 16);
                }
            }
        }
        regions.push_back(std::move(whole));
        return regions;
    }
    if (game && sheet.cells.data() == MessageCells) {
        for (const Borrow& b : Borrows()) {
            const auto same = [&](const Cell& c) { return c.x == b.to.x && c.y == b.to.y; };
            if (std::none_of(cells.begin(), cells.end(), same)) cells.push_back(b.to);
        }
    }
    for (const Cell& cell : cells) {
        int x0 = cell.x & ~3, y0 = cell.y & ~3;
        int x1 = std::min((cell.x + cell.w + 3) & ~3, sheet.width);
        int y1 = std::min((cell.y + cell.h + 3) & ~3, sheet.height);
        // A block that reaches out of the cell may hold the edge of the game's next picture:
        // where we have nothing in such a row or column of blocks, it is left as it is.
        const auto empty = [&](int ax, int ay, int bx, int by) {
            for (int y = ay; y < by; ++y) {
                for (int x = ax; x < bx; ++x) {
                    if (rgba[size_t(y * sheet.width + x) * 4 + 3]) return false;
                }
            }
            return true;
        };
        // (The tab letters fill their cells and have no picture above or below: all of it.)
        const bool trim = cell.look != WhiteText;
        if (trim && y0 < cell.y && empty(x0, y0, x1, y0 + 4)) y0 += 4;
        if (trim && y1 > cell.y + cell.h && empty(x0, y1 - 4, x1, y1)) y1 -= 4;
        if (trim && x0 < cell.x && empty(x0, y0, x0 + 4, y1)) x0 += 4;
        if (trim && x1 > cell.x + cell.w && empty(x1 - 4, y0, x1, y1)) x1 -= 4;
        Region region{x0, y0, x1 - x0, y1 - y0, {}};
        region.data.resize(size_t(region.w / 4) * (region.h / 4) * 16);
        for (int by = 0; by < region.h / 4; ++by) {
            for (int bx = 0; bx < region.w / 4; ++bx) {
                uint8_t block[64];
                for (int row = 0; row < 4; ++row) {
                    std::memcpy(block + 16 * row,
                                rgba.data() + size_t((region.y + 4 * by + row) * sheet.width +
                                                     region.x + 4 * bx) * 4,
                                16);
                }
                EncodeBlock(block, region.data.data() + size_t(by * (region.w / 4) + bx) * 16);
            }
        }
        regions.push_back(std::move(region));
    }
    return regions;
}

} // namespace BbLegend

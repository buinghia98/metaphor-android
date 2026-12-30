// SPDX-License-Identifier: GPL-3.0-or-later
// The game's 2D on a screen that is not 16:9 (docs/mt/screen-shape.md): which draws are overlays over the whole screen
// and go on covering it, which keep their proportions. Pure rules (tests/test_screen_shape.cpp). Places are pixels of
// the game's 1920x1080 screen.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>

namespace BbUi2D {

struct Box {
    float left = 1e9f, top = 1e9f, right = -1e9f, bottom = -1e9f;
    void Add(float x, float y) {
        left = std::min(left, x), right = std::max(right, x);
        top = std::min(top, y), bottom = std::max(bottom, y);
    }
    bool Known() const { return right >= left && bottom >= top; }
};

/// Reaches both sides of the screen on an axis (within two pixels): a tint, a fade, paper or ink over it.
inline bool SpansWidth(const Box& b) { return b.Known() && b.left <= 2.0f && b.right >= 1918.0f; }
inline bool SpansHeight(const Box& b) { return b.Known() && b.top <= 2.0f && b.bottom >= 1078.0f; }

/// The factors a 2D draw is squeezed by (x, y: screen_shape.h). `plain`: colour alone, no picture on it. Only a plain
/// draw over the whole screen (a tint, a fade, dimming, the black behind a video) goes on covering it. Menus draw art
/// far larger than the screen and videos are as large as it: whatever has a picture keeps its proportions, and so do
/// the masks that go with it (seen on the Pocket DMG, 0.9.28: menus and videos stretched when size alone decided).
inline std::array<float, 2> Squeeze(const Box& box, bool plain, float x, float y) {
    constexpr float Past = 64.0f; // a fade may go a little past the screen; a shape of a menu goes far past it
    const bool screen = SpansWidth(box) && SpansHeight(box) && box.left >= -Past && box.top >= -Past &&
                        box.right <= 1920.0f + Past && box.bottom <= 1080.0f + Past;
    return plain && screen ? std::array<float, 2>{1.0f, 1.0f} : std::array<float, 2>{x, y};
}

/// A gradient over the whole screen (the tints of field and battle) is a grid of 60x60 plain squares, 21600 indices. In a
/// battle its vertices cannot be read here: told by their number, else only its corners would reach the edges.
inline bool Gradient(bool plain, unsigned indices) { return plain && indices == 60 * 60 * 6; }

/// A video's frame is drawn from its planes alone (one and two 8-bit channels: `planes` of `textures`). The scene's
/// lights read an 8-bit picture of the screen's size too, among others: they are no 2D.
inline bool Video(unsigned textures, unsigned planes, bool large) { return large && textures >= 2 && textures <= 4 && planes == textures; }

// ---- HUD panels at the screen's real edges --------------------------------------------------------------------------
// Where the panels lie on the game's 16:9 screen is taken from single frames' draws on the device (numbers only:
// docs/mt/screen-shape.md). Nothing moves unless one of three arrangements is up.

/// What the 2D of a frame shows: a menu, a video or anything else moves nothing.
enum class Hud { None, Field, Battle, Talk, Choice };

/// What tells the three apart, over one frame's textured 2D draws.
struct HudSigns {
    bool ring = false;    ///< field: the round map's frame, lower left
    unsigned glyphs = 0;  ///< field: the small letters of the button prompts, along the bottom on the right
    bool panel = false;   ///< field: a party row, the mission or the date's backdrop (the prompts go while saving)
    unsigned party = 0;   ///< battle: the pictures of the party's rows, lower right
    unsigned buttons = 0; ///< conversation: the icons of its button list, one above the other at the right
    unsigned heights = 0; ///< (which heights those were)
    bool speech = false;  ///< conversation: the text box, at one place with and without a choice
    unsigned row = 0;     ///< a choice is open: the same icons side by side at the bottom (as in the field and in battles)
    void Note(const Box& b, bool textured) {
        if (!textured || !b.Known()) return;
        const float w = b.right - b.left, h = b.bottom - b.top;
        ring |= b.left >= -80 && b.left <= 120 && b.right >= 280 && b.right <= 480 && b.top >= 560 && b.top <= 730 &&
                b.bottom >= 960 && b.bottom <= 1120;
        glyphs += w <= 24 && h <= 24 && b.top >= 980 && b.left >= 800;
        panel |= (b.left >= 1000 && b.left <= 1070 && b.right >= 2100 && b.right <= 2180 && h >= 150 && h <= 200) ||
                 (b.left >= 1440 && b.left <= 1490 && b.top <= -30 && b.right >= 2170 && b.right <= 2240) ||
                 (b.left <= -420 && b.right >= 4000 && b.top >= 250 && b.top <= 320);
        party += b.left >= 900 && b.left <= 1000 && b.right >= 1850 && b.right <= 2100 && b.top >= 760 &&
                 b.top <= 980 && h <= 220;
        const auto at = [&](float l, float t, float r, float d) {
            return std::fabs(b.left - l) <= 8 && std::fabs(b.top - t) <= 8 && std::fabs(b.right - r) <= 8 && std::fabs(b.bottom - d) <= 8;
        };
        // With a speaker: the shade behind the box, the box. Without one (a question at a resting place): its two.
        speech |= at(-93, 640, 2004, 1278) || at(395, 878, 1956, 1080) || at(45, 328, 1703, 1630) || at(502, 905, 1604, 1087);
        row += w >= 40 && w <= 60 && h >= 40 && h <= 60 && b.left >= 1100 && b.top >= 980 && b.top <= 1000 && b.left < 1860;
        if (w >= 40 && w <= 60 && h >= 40 && h <= 60 && b.left >= 1700 && b.left <= 1740 && b.top >= 800) {
            const unsigned bit = 1u << (unsigned(b.top - 800) / 32 & 31);
            buttons += !(heights & bit);
            heights |= bit;
        }
    }
    Hud Kind() const {
        if (buttons >= 3) return Hud::Talk;
        if (speech) return row >= 2 ? Hud::Choice : Hud::Talk;
        if (party >= 3) return Hud::Battle;
        return ring && (glyphs >= 8 || panel) ? Hud::Field : Hud::None;
    }
};

/// The edge a draw belongs to: x -1 left, 0 where it is, 1 right; y -1 top, 0, 1 bottom. A panel's draws all answer
/// alike, so it moves as one piece; what lies in the middle of the screen or belongs to a figure stays.
inline std::array<int, 2> Edge(Hud hud, const Box& b) {
    if (hud == Hud::None || !b.Known() || (SpansWidth(b) && SpansHeight(b))) return {0, 0};
    const float cx = (b.left + b.right) / 2, cy = (b.top + b.bottom) / 2;
    const float w = b.right - b.left, h = b.bottom - b.top;
    if (hud == Hud::Talk || hud == Hud::Choice) {
        // The portrait, the text box and the button list go down together, and with them the answers above the box.
        return {0, b.bottom >= 840 || (hud == Hud::Choice && cx >= 1200 && b.bottom >= 400) ? 1 : 0};
    }
    if (hud == Hud::Battle) {
        const int side = cx < 960 ? -1 : 1;
        // The turn icons and their glow, top left.
        if (cy <= 140 && b.top <= 60 && b.right <= 1350 && b.bottom <= 450 && w <= 800 && h <= 720) return {-1, -1};
        // The party's rows, "Retry" with its ring, and the button row. The command wheel ends above these.
        if ((b.top >= 850 && (b.right <= 500 || b.left >= 900)) || b.top >= 980 ||
            (b.left >= 900 && b.top >= 760 && cy >= 830) || (b.left < 0 && b.right <= 420 && b.bottom >= 1100)) {
            return {side, 1};
        }
        return {0, 0};
    }
    // The mission, top right.
    if (b.bottom <= 340 && cx >= 1300) return {1, -1};
    // The round map, the place's name and the dark sweep behind them; and the thin line at the far left.
    if (b.left <= 420 && b.right <= 1100 && b.top >= 560 && cy >= 750) return {-1, 1};
    if (b.right <= 300 && b.bottom >= 1000) return {-1, 1};
    // The party's rows, one to four above one another (46 apart) from the leader's at the bottom. Up to 1580 across
    // nothing else is there; past it the weather lies above them, which ends at 745: a row's portrait and MP start below.
    if (b.top >= 640 && b.left >= 940 && b.left < 1580 && (b.left >= 1200 || b.right >= 1850)) return {1, 1};
    if (b.top >= 745 && b.left >= 1580) return {1, 1};
    // The button prompts.
    if (b.top >= 970 && b.left >= 800) return {1, 1};
    // The date and the weather: they stay at their height and go to the right edge of a wider screen.
    if (cx >= 1450 && b.left >= 950 && cy > 330 && cy < 800) return {1, 0};
    return {0, 0};
}

/// How far a draw is moved, in the game's screen's pixels, so that a panel keeps its margin to the real edge after the
/// squeeze (factors x, y about the middle).
inline std::array<float, 2> Shift(std::array<int, 2> edge, float x, float y) {
    return {float(edge[0]) * 960.0f * (1.0f - x), float(edge[1]) * 540.0f * (1.0f - y)};
}

} // namespace BbUi2D

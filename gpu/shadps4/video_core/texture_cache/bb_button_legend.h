// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "video_core/texture_cache/bb_legend_prompt.h"

/// bbport BB_BUTTON_LEGEND=xbox|nintendo (Metaphor, docs/mt/legend.md): the pictures of buttons the
/// game draws, replaced by our own drawings of an Xbox or a Nintendo pad's names, by position. The
/// pad's mapping does not change. The game keeps them in three small BC7 sheets; a sheet is known
/// by a fingerprint of its bytes that does not depend on how the chip's tiling orders its blocks,
/// and only the cells of buttons whose names differ are written over (d-pad and stick pictures
/// stay the game's).
namespace BbLegend {

enum class Style { PlayStation, Xbox, Nintendo };

/// The names, in one place (the app's own screens use ButtonNames.java with the same list).
enum class Button { Cross, Circle, Square, Triangle, L1, R1, L2, R2, L3, R3, Options, Touchpad };
const char* Name(Style style, Button button);

Style Parse(const char* value);
/// Live switching: BB_BUTTON_LEGEND_STATE_FILE names a file holding "playstation", "xbox" or
/// "nintendo", which the app rewrites while the game runs.
bool Live();
/// The style in force: the state file's at the last Refresh, else BB_BUTTON_LEGEND.
Style Current();
/// Reads the state file again (a missing or unfinished one changes nothing). True: Current changed.
bool Refresh();

/// Diagnostics (docs/mt/legend.md): how the button at the speech bubble is known. Prints: by what the memory
/// holds. A second line "pages" or "bytes" in the state file (the app writes one line), or BB_LEGEND_PAGES=1:
/// refused when the GPU is noted to have written on its memory pages (as before), or its bytes.
enum class PromptRule { Prints, Bytes, Pages };
PromptRule CurrentPromptRule();

/// Sum of a hash of every 16-byte block that is not all zeros (padding): the same for the same
/// blocks in any order.
uint64_t Fingerprint(const uint8_t* blocks, size_t bytes);

/// How a cell is drawn (sizes in the sheet's pixels, inside the cell).
enum class Look {
    DarkRound,  ///< dark disk with a white rim, white letter or sign
    WhiteRound, ///< white disk, dark letter or sign
    DarkPlate,  ///< shoulder button: dark plate, white rim
    WhitePlate, ///< the same, white
    DarkStick,  ///< a stick pressed: head, neck, a small arrow above
    WhiteStick,
    BigStick,   ///< the battle menu's larger pictures
    BigLetter,  ///< a white letter alone (the game draws its own plate behind)
    TiltPlate,  ///< white plate with an ink rim, tilted
    BigRound,   ///< white disk with an ink rim
    BlackRound, ///< black disk, white sign
    BlackText,  ///< black letters alone
    WhiteText,  ///< white letters alone
    MsgRound,   ///< in message text: as DarkRound, placed for the line
    MsgPlate,
    MsgStick,
};
struct Cell {
    int x, y, w, h;
    Look look;
    Button button;
};
struct Sheet {
    const char* name;
    int width, height;
    std::span<const Cell> cells;
    std::span<const uint64_t> fingerprints; ///< of the game's sheets with this layout
};
std::span<const Sheet> Sheets();
/// The sheet of these bytes of a width x height BC7 picture; null: not one of them.
const Sheet* Find(int width, int height, const uint8_t* blocks, size_t bytes);

/// The game's own Xbox set of the 512x512 sheet (the common/ one of the PS4 files), written by
/// bb-guide --buttons from the player's archives: BC7 blocks and the same as RGBA, and its meshes
/// of the button at the speech bubble if they were found. Never shipped.
struct GameSet {
    std::vector<uint8_t> blocks, rgba;
    PromptSet prompt{};
};
/// False (and `set` empty): no such file, or not one; our drawings are used then.
bool LoadGameSet(const char* path, GameSet& set);
/// BB_BUTTON_SHEET, read once; null when there is none.
const GameSet* CurrentGameSet();

/// The sheet's pixels (RGBA8) in this style: where nothing is replaced, transparent. With `game`
/// the button sheet is that set whole (Nintendo: its shapes, with the letters moved to their
/// places and ours for the rest), and the message icons are cut from it.
std::vector<uint8_t> Draw(const Sheet& sheet, Style style, const GameSet* game = nullptr);

/// A rectangle of whole 4x4 blocks to write over the game's sheet.
struct Region {
    int x, y, w, h;            ///< pixels, multiples of 4
    std::vector<uint8_t> data; ///< BC7, w / 4 blocks a row
};
std::vector<Region> Build(const Sheet& sheet, Style style, const GameSet* game = nullptr);

void EncodeBlock(const uint8_t rgba[64], uint8_t out[16]); ///< BC7, mode 5 or 6

} // namespace BbLegend

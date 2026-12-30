// SPDX-License-Identifier: GPL-2.0-or-later
// scripts/game_check.py: the game files bbport runs (Bloodborne with the 1.09 update merged in).
#pragma once
#include <optional>
#include <string>
#include <vector>

struct Problem {
    std::string kind, title, version;
};
// What differs between the games this builds: chosen by the TITLE_ID of the game folder's sce_sys/param.sfo (anything that
// is not Metaphor is handled as Bloodborne, as before).
struct TitleProfile {
    const char* name;                  // for messages
    std::vector<const char*> modules;  // sce_module files linked behind the eboot, in this order
    bool strict_files;                 // every file is looked for first, with a message naming what is missing
};
const TitleProfile& title_profile(const std::string& game);
// An update kept in its own folder over the game folder (Metaphor: eboot.bin and param.sfo come from it). "" : none.
void set_update_dir(const std::string& dir);
const std::string& update_dir();
// The file `rel` of the game: the update folder's when it has one, else the game folder's.
std::string game_file(const std::string& game, const std::string& rel);
// Strict titles: raises prepare.GameCheckError naming a missing file, or an update folder that belongs to another game.
void check_game_files(const std::string& game);

// None for the supported game (or with BB_SKIP_GAME_CHECK=1); image_hash is the SHA-256 of eboot.bin's
// loaded image.
std::optional<Problem> game_problem(const std::string& game, const std::string& image_hash);
std::string game_explain(const Problem& p);
bool game_check_skipped();
// True for the TITLE_IDs of the Bloodborne releases bbport supports (any region; the PKG step of bb-recomp checks them before unpacking).
bool is_supported_title(const std::string& title_id);

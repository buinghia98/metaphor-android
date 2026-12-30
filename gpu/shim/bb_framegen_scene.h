// SPDX-License-Identifier: GPL-2.0-or-later
// bbport: what frame generation is told about the game: the flip rate it asked for, and whether a
// movie is streaming (seen in the files it reads, bb_framegen_pace.h HasMovieVideo).
#pragma once
#ifdef __ANDROID__
namespace BbFramegen {

/// sceVideoOutSetFlipRate.
void NoteFlipRate(int rate);
int FlipRate();
/// Looks at the game's file reads (runtime_file.c) while `on`; off costs nothing.
void WatchMovies(bool on);
bool MoviePlaying();

} // namespace BbFramegen
#endif

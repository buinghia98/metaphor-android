// SPDX-License-Identifier: GPL-2.0-or-later
// PORT-PAD3: bb_input_timing.h in the game (graphics.state input_timing, BB_INPUT_TIMING).
#pragma once
#include <cstdint>

namespace BbInput {
/// Low latency is on (the default for Metaphor): 0 is everything as before, Native FG's Drain too.
bool On();
/// The game's thread waited to hand a frame over (any thread).
void NoteWait(std::int64_t ns);
void NoteSubmit();
/// The command thread waited for a free frame; TakeBlocked: all of it since the last call (same thread). Its wait for the
/// chip (BB_FRAMES_AHEAD in PrepareFrame) is not counted: with it real frames were lost near the chip's limit.
void NoteBlocked(std::int64_t ns);
std::int64_t TakeBlocked();
/// The present thread took a frame: what was blocked while it was made, what it waited for its slot, and whether its first
/// picture is drawn; `film`: a film plays (Frame::film, known without frame generation too).
void NoteTaken(std::int64_t blocked_ns, std::int64_t slot_wait_ns, bool drawn, bool film);
/// Before the game reads the pad: sleeps as long as the read may wait.
void WaitForRead();
} // namespace BbInput

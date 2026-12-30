# Sound

`src/runtime_audio.c`. Nobody has listened to it yet; the dump below is the way to check it without listening.

## Dump: `BB_AUDIO_DUMP=<file.wav>` (off by default)

- `<file>.wav`: what the mixer sends out (s16 stereo 48 kHz), in builds without SDL (Android).
- `<file>.port<id>-<n>.wav`: each port's buffers as the game gave them, after its volume, in SDL channel order
  (FL FR C LFE BL BR SL SR).
- `<file>.csv`: `t_ns,what,port,a,b`; O/C port opened/closed, G buffer (frames, float samples over full scale), L late
  buffer (us), P silence put before a late buffer (frames), U frames the mixer missed inside a port's sound, D buffer
  dropped, M mixed period (clipped samples, silent).
- The counts are also printed every 5 s (`Audio dump: ...`).
- About 0.2 MB a second for the mix, and up to 1.5 MB a second for an 8-channel float port.
- The files hold the game's sound: they stay on the device or in a scratch folder, never in a repository.

Any other value of `BB_AUDIO_DUMP` writes raw PCM per port, as before.

## Report

    python3 tools/mt/audio_report.py <file.wav>

Gaps, clicks, clipping, one-sided sound, high tones in the low-frequency channel, speed against the clock, late
buffers. It cannot tell left from right: that needs one listen to a sound whose side is known.

## Known from the code, not measured

- An 8-channel port is mixed down and divided by 2.7071 so that it cannot clip: its front pair is 8.6 dB and its centre
  11.7 dB below the same samples on a stereo port. If speech is too quiet against effects, this is the place.
- Stereo and mono ports are summed at full level: two loud ones can clip (counted by the dump).

Tests: `tests/mt/run_all.sh io_audio py_audio_report` (no sound is played).

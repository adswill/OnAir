// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// iPhone / iPad audio output: the core has no sound device of its own there. The app's AVAudioEngine source node calls
// dect2_ios_audio_pull() from its real-time callback; it takes the audio of the running output (AudioOut) and returns silence when none runs.
#pragma once
#include <cstdint>

#ifdef __cplusplus
extern "C" {
#endif
// Fills `out` with `frames` frames of interleaved float audio, `channels` per frame (the engine's format; 2 for stereo). Returns the
// number of channels the output renders (0: nothing is playing, `out` is silence).
int dect2_ios_audio_pull(float* out, uint32_t frames, int channels);
#ifdef __cplusplus
}
#endif

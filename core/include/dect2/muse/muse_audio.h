// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
// Parts adapted from museld, GPL-3.0-or-later, Copyright 2023-2026 Staffan Ulfberg (sound row layout, symbol constellation, deinterleaver, BCH decoders, DPCM of the NHK book).

// MUSE sound (DANCE): digital audio in the sound rows of the frame (rows 2-45 and 564-607), 3 bits per symbol (two ternary samples at 12.15 MHz),
// a 25-stage convolutional interleaver, blocks of 1350 bits (16 sync, 22 control, 16 rows x 82 BCH columns) and near-instantaneous companded DPCM.
// Mode A (museld naming): 4 channels at 32 kHz, 8-bit words; mode B: 2 channels at 48 kHz, 11-bit words. Each block carries a 3-bit range per channel.
// The encoder is for tests and the test signal; it writes the same layout the decoder reads.
#pragma once
#include "dect2/muse/muse_proto.h"
#include <cstdint>
#include <deque>
#include <vector>

namespace dect2::muse {

enum class AudioMode { Unknown = 0, A = 1, B = 2 };
inline int audioChannels(AudioMode m) { return m == AudioMode::A ? 4 : m == AudioMode::B ? 2 : 0; }
inline int audioRate(AudioMode m) { return m == AudioMode::A ? 32000 : m == AudioMode::B ? 48000 : 0; }
constexpr int kSoundRows = 88;   // 44 per field

struct MuseAudioStats {
    AudioMode mode = AudioMode::Unknown;
    bool synced = false;
    uint64_t blocks = 0, blocksNoSync = 0, rowsCorrected = 0, rowsBad = 0, rangeBad = 0, samples = 0, erased = 0;
};

class MuseAudioDecoder {
public:
    MuseAudioDecoder();
    ~MuseAudioDecoder();
    void feedFrame(const float* levels);      // kH * kW levelled samples of a frame (as MuseSyncFrame::levels)
    std::vector<int16_t> take();              // decoded PCM since the last call, interleaved audioChannels(mode) per frame at audioRate(mode)
    MuseAudioStats stats() const;
    void reset();
private:
    struct Impl;
    Impl* d_;
};

// Test / generator side. pcm[ch] = int16 samples of each channel (2 for B, 4 for A, at the rate of the mode); frames = number of MUSE frames to fill.
// Returns frames * kSoundRows * kW levels (the sound rows of each frame, in row order field 0 then field 1). PCM sample n of a channel is carried by block
// n / samplesPerBlock; the decoder's first output block is block 25 (the deinterleaver delay).
constexpr int audioSamplesPerBlock(AudioMode m) { return m == AudioMode::A ? 32 : 48; }
std::vector<float> museAudioEncode(AudioMode mode, const std::vector<std::vector<int16_t>>& pcm, int frames);
// Copies one frame's sound rows (kSoundRows * kW) into a frame of kH * kW levels.
void museAudioInsert(float* frame, const float* sound);

} // namespace dect2::muse

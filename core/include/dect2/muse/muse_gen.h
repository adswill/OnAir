// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
// Parts adapted from museld, GPL-3.0-or-later, Copyright 2024-2026 Staffan Ulfberg (non-linearity and gamma constants, de-emphasis taps, luma placement).

// MUSE signal generator: picture -> baseband frame (1125 rows x 480 samples, levels 0..255) -> FM at real RF or complex IQ.
// Own conventions (provisional, not measured on a real signal): luma = 16+223*Y', chroma = 128+222*Pb/Pr (SMPTE 240M), chroma line-sequential,
// luma plane subsampled with the museld copy_y placement, no band-limiting prefilter (feed smooth pictures).
#pragma once
#include "dect2/muse/muse_proto.h"
#include <complex>
#include <vector>
#include "dect2/engine/mode_synth.h"
#include <memory>

namespace dect2::muse {

struct MusePicture { int w = 0, h = 0; std::vector<uint8_t> rgba; };   // RGBA8, treated as gamma-coded R'G'B'
MusePicture museTestPicture(int w = 1122, int h = 1032);               // smooth, band-limited colour pattern

struct MuseFrameOut {
    std::vector<float> baseband;   // kH * kW transmitted levels (emphasised, non-linearity inverted, clipped to 0..255)
    std::vector<float> target;     // what a decoder should compute for the picture and colour areas (after non-linearity, de-emphasis and gamma); equals baseband elsewhere
};
// ctrl: only the optional motion fields and framePhase are taken; fieldPhaseY of field f is (ctrl.fieldPhaseY + f) & 1.
MuseFrameOut museGenerateFrame(const MusePicture& pic, const Control& ctrl = {});
// Receiver stages 3 and 4 of the museld shaders (non-linearity, 7-tap de-emphasis, inverse gamma) on a frame of already levelled samples.
void museEmulateRx(const float* frame, float* out);

// Symbols (16.2 MHz) to a waveform at fs through a root-raised-cosine (0.1) interpolator; symbol k sits at t = k / 16.2e6.
std::vector<float> museInterpolate(const std::vector<float>& bb, double fs);
// FM: f = (v - 128) / 112 * devHz around the carrier. Real RF = cos(phase) of unit amplitude; IQ = exp(j phase) with carrier offHz.
std::vector<float> museFmRf(const std::vector<float>& bb, double fs = 62.5e6, double devHz = 1.9e6, double carrierHz = 12.5e6);
std::vector<std::complex<float>> museFmIq(const std::vector<float>& bb, double fs, double devHz = 1.9e6, double offHz = 0);
// Root-raised-cosine impulse response, t in symbols (unit energy per symbol).
double museRrc(double t, double beta = 0.1);

} // namespace dect2::muse

namespace dect2 {
// Engine test signal: a smooth colour test picture in MUSE, repeated for ever (SynthConfig: snrDb = carrier to noise in 20 MHz, cfoHz). Needs 20 Msps or more.
std::unique_ptr<ModeSynth> makeMuseSynth(const SynthConfig& cfg, double sampleRate);
} // namespace dect2

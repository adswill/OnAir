// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Analogue TV NTSC line comb (pure logic). NTSC reverses the colour subcarrier phase from one line to the next, so for a picture that is still
// vertically, (L(n) - L(n-1)) / 2 is the chrominance and (L(n) + L(n-1)) / 2 the luminance. Where the comb and the notch band-pass disagree
// (a diagonal edge, a vertical change in the picture) the band-pass is used instead.
#pragma once
#include <cstddef>
#include <cstdint>

namespace dect2 {

constexpr int kCombTaps = 16;     // windowed-sinc taps of the fractional delay: the samples i0 - 7 .. i0 + 8

// Reads the signal one line period back on the sample grid of the current line: out[k] is the value at sample position pos0 + k, interpolated
// from the ring (ring holds the samples at index n & mask). pos0 must be at least 8 samples after the ring start.
void combPrevLine(const float* ring, uint64_t mask, double pos0, size_t n, float* out);

// The chrominance to take out of the composite line cur[0..n) to leave the luminance: cur - out is the luminance. prev is the line above on
// the same grid, bp the notch band-pass chrominance of this line. Output is comb chrominance where the two agree, band-pass where they do not.
void ntscCombChroma(const float* cur, const float* prev, const float* bp, float* out, size_t n, int half = 4);

} // namespace dect2

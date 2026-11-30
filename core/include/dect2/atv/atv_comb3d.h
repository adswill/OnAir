// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Analogue TV 3-D comb (pure logic). The colour subcarrier is inverted from one colour frame to the next (NTSC: 1 frame = 2 fields; PAL: 4 fields),
// so for a still picture (cur - back) / 2 is the chrominance and (cur + back) / 2 the luminance, without any line-to-line vertical detail being
// mistaken for colour. Where the frame back and the 2-D line comb disagree (motion, a cut) the 2-D result is kept instead: no ghosting.
#pragma once
#include <cstddef>

namespace dect2 {

// The share of the 3-D estimate: 1 where the 3-D and 2-D chroma agree (still picture), 0 where they disagree by more than noise explains.
// e: mean square disagreement over the window; noiseVar: the noise power per sample; floorVar: what a clean picture may keep (small).
inline float atvComb3DWeight(float e, float noiseVar, float floorVar) {
    const float lo = 3.f * noiseVar + floorVar, hi = 9.f * noiseVar + 2.f * floorVar + 1e-30f;
    const float w = (hi - e) / (hi - lo);
    return w < 0.f ? 0.f : (w > 1.f ? 1.f : w);
}

// cur: the line; back: the same samples one colour frame back on the same grid; comb2d: the 2-D chroma of the line (NTSC or PAL comb). out[k]
// is the chroma: 0.5 * (cur - back) where the picture is still, comb2d where it moves. The luminance of the line is cur - out. out must not alias
// comb2d or back. half: the window (2 * half + 1 samples) the disagreement is averaged over.
void atvComb3DChroma(const float* cur, const float* back, const float* comb2d, size_t n, float noiseVar, float floorVar, float* out, int half = 3);

// The same, also blended by a luminance motion test: lumNow / lumBack are the luminance of this line and of the line one colour frame back.
// Their squared difference, averaged over 3 samples (the 3 taps along the line), must be as small as noise explains (noise on two samples, so
// twice noiseVar) or the 3-D share is cut to 0 and the 2-D comb is kept: a luminance change the chroma test cannot see is not ghosted either.
// lumNow or lumBack may be null, which leaves only the chroma test (atvComb3DChroma above).
void atvComb3DChromaMotion(const float* cur, const float* back, const float* comb2d, const float* lumNow, const float* lumBack, size_t n,
                           float noiseVar, float floorVar, float* out, int half = 3);

} // namespace dect2

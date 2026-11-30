// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Motion-compensated temporal denoise of one luma plane (used by AtvEnhancer, atv_enhance.h). Pure: no state, no UI.
// The picture is searched in 16x16 blocks against the previous filtered picture: a motion search on the 2x downscaled plane
// (8x8 half-size blocks, +-8 px there), then a refinement at full size (+-1 px around twice that vector). A vector is taken only when it
// clearly beats "no motion" (SAD 25 % lower), so a noisy flat area keeps the zero vector instead of fitting the noise.
// The previous picture is then blended in along each block's vector, with a weight from the noise level sigma; a pixel whose
// difference to the compensated previous pixel is large (edge, occlusion) gets less weight, and a block whose match is poor
// (scene cut) gets none.
#pragma once
#include <cstdint>

namespace dect2 {

// cur: this picture's luma, blended in place. prev: the previous filtered luma, same size. sigma: the noise in 8 bit levels.
// amax: the largest blend weight (0..1). Returns the number of blocks that were blended (0 for a bad input or amax <= 0).
int atvMcDenoise(uint8_t* cur, const uint8_t* prev, int w, int h, float sigma, float amax);

} // namespace dect2

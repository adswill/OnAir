// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
// Parts adapted from museld, GPL-3.0-or-later, Copyright 2024-2026 Staffan Ulfberg (diamond interpolation filter, luma placement).

// MUSE picture decoder: levelled frame -> RGBA 1122 x 1032 (16:9).
// Non-linearity, 7-tap de-emphasis and inverse gamma come from museEmulateRx (one copy of the constants, shared with the generator).
// Luma: per field, samples placed with the field phase, missing points filled by the 46-tap diamond filter, 3/2 resample to 1122 columns.
// Chroma: line-sequential R-Y / B-Y, missing type averaged from the rows above and below, 94 -> 1122 linear. SMPTE 240M matrix.
#pragma once
#include "dect2/muse/muse_proto.h"
#include <array>
#include <vector>

namespace dect2::muse {

struct MuseRgba { int w = 1122, h = 1032; std::vector<uint8_t> rgba; };
MuseRgba musePicture(const std::vector<float>& levels, const std::array<Control, 2>& ctrl);

} // namespace dect2::muse

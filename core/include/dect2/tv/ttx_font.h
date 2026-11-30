// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The teletext character cell as pixels: a built-in 5 x 7 dot-matrix font (drawn here, no third-party data) laid out in the 6 x 10 cell of a
// teletext decoder, so a glyph fills its cell as on a real set. The app draws the rectangles this returns; nothing here needs a GUI.
#pragma once
#include <cstdint>

namespace dect2 {

// A rectangle inside one character cell, in cell units (0..1 across, 0..1 down).
struct TtxRect { float x0, y0, x1, y1; };

constexpr int kTtxMaxRects = 24;

// The pixels of character `cp` (Unicode, as ttxG0 returns it) for a cell. dh: 0 normal, 1 top half and 2 bottom half of a double-height
// character: the glyph is stretched to twice the height and the half belonging to this row is returned, so the two halves meet exactly with no
// row between them. Returns how many rectangles were written to `out` (room for kTtxMaxRects), 0 for a blank glyph, or -1 when the built-in
// font has no such character (the caller then falls back to a system font).
int ttxGlyphRects(uint32_t cp, int dh, TtxRect* out);

} // namespace dect2

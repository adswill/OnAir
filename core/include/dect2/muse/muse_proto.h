// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
// Parts adapted from museld, GPL-3.0-or-later, Copyright 2024-2026 Staffan Ulfberg (frame geometry, control signal layout and Hamming code).

// MUSE (Hi-Vision, 1125 lines, 30 frames a second): frame geometry and the control signal that rides on rows 558-562 and 1120-1124.
// A frame is 1125 lines of 480 samples at 16.2 MHz (row r is MUSE line r + 1, column j is pixel j + 1; the HD sync edge crosses at pixel 6).
#pragma once
#include <array>
#include <cstdint>
#include <optional>

namespace dect2::muse {

constexpr int kW = 480, kH = 1125;           // samples per line, lines per frame
constexpr double kPixelHz = 16.2e6;
constexpr int kLumaCol0 = 106, kLumaW = 374; // luma columns of a line
constexpr int kChromaCol0 = 11, kChromaW = 94;
constexpr int kFieldRows = 516;              // picture rows of a field
constexpr int kLumaRow0[2] = {46, 608};      // first luma row of field 0 / 1
constexpr int kChromaRow0[2] = {42, 604};    // first chroma row of field 0 / 1
constexpr int kCtrlRow0[2] = {558, 1120};    // first of the five control rows of field 0 / 1
constexpr int kCtrlCol0 = 19;                // first control sample in those rows
constexpr float kSyncAmp = 121.f;            // the two HD sync plateaus are about this far apart (0..255 scale)

// What the control signal of one field says (a value is empty when its Hamming-protected copies could not be recovered).
struct Control {
    std::optional<int> fieldPhaseY, framePhaseY, framePhaseC;
    std::optional<int> hMotion, vMotion;            // 0..15, 0..7
    std::optional<int> motionInfo;                  // 0 normal, 1 complete still, 2 slightly in motion, 3 scene change, 4..7 motion (extent = value - 4)
    std::optional<int> still;
    std::optional<int> motionSensitivity, edgeOff;
};

// The 32 control bits (index = bit number - 1) to the 25 Hamming(8,4) groups (3 copies of 8 groups, one spare), 5 rows x 5 groups of 16 samples.
// Each sample is 16 or 239; bit = 1 when the two samples of a bit add up to more than 256.
std::array<uint8_t, 8> hammingEncode(const std::array<uint8_t, 4>& d);
// bits[row * 5 + g] groups, rows[5] point to the first control sample of each row (kCtrlCol0 of a frame row). Returns the 32 values, -1 = not recovered.
std::array<int, 32> controlDecodeBits(const float* const rows[5]);
void controlEncodeRows(const std::array<uint8_t, 32>& bits, float rows[5][80]);   // 80 samples per row, starting at kCtrlCol0
Control controlFromBits(const std::array<int, 32>& bits);
std::array<uint8_t, 32> controlToBits(const Control& c);   // empty fields send 0

} // namespace dect2::muse

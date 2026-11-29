// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// MUSE synchroniser: demodulated baseband (any rate near 31 Msps) -> 1125 x 480 levelled frames at the 16.2 MHz pixel grid.
// Finds the HD sync edge of each line (crossing at pixel 6), chains lines one period apart with alternating polarity, anchors the frame on the
// one pair of equal-polarity lines (rows 1 and 2), tracks the line phase with an alpha-beta loop, resamples every line cubically to 480 pixels,
// fits the 16 / 128 / 239 reference levels and decodes the control rows of both fields.
#pragma once
#include "dect2/muse/muse_proto.h"
#include <array>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

namespace dect2::muse {

struct MuseSyncFrame {
    std::vector<float> levels;          // kH * kW, levelled to the transmit scale (16 .. 239 for picture data)
    std::array<Control, 2> ctrl;        // control signal of field 0 / 1
    float gain = 1.f, offset = 0.f;     // levels = gain * measured + offset
    bool levelsOk = false;              // the three reference levels were far enough apart to fit
    bool pulseOk = false;               // frame pulses (rows 0 and 1, columns 312-477) found after levelling
    uint64_t startSample = 0, endSample = 0;   // absolute input sample index of row 0 and of the last row
};

struct MuseSyncStats {
    bool locked = false;
    int64_t lockSample = -1;            // input sample index of the first locked line (-1 = never locked)
    uint64_t lines = 0, missed = 0, reanchors = 0, frames = 0, locks = 0;
    std::vector<std::pair<uint64_t, int>> anchorLog;   // (line number, expected row) of the first anchors that disagreed with the row count
    double periodRatio = 1.0;           // tracked line period divided by the nominal 480 pixel periods
};

class MuseSync {
public:
    explicit MuseSync(double fs);       // fs = sample rate of the demodulated baseband
    ~MuseSync();
    void process(const float* x, size_t n);              // streaming; completed frames queue up
    std::vector<MuseSyncFrame> take();                   // returns and clears the queue
    MuseSyncStats stats() const;
    void reset();
private:
    struct Impl;
    std::unique_ptr<Impl> d_;
};

} // namespace dect2::muse

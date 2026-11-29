// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Settings of the FSK modem mode (x40 variant FskModem): which standards are tried. One object for the process, read by the decoder at every burst
// (the interface thread writes, the analysis thread reads). choice 0: the four standard pairs, automatically; 1: Custom only, at baudHz and shiftHz
// (clamped to 10 - 9600 Bd and 10 - 2000 Hz by the decoder; the tones sit at 1700 Hz -/+ half the shift).
#pragma once
#include <atomic>

namespace dect2 {

struct FskModemConfig {
    std::atomic<int> choice{0};
    std::atomic<double> baudHz{600};
    std::atomic<double> shiftHz{400};
};
FskModemConfig& fskModemConfig();

} // namespace dect2

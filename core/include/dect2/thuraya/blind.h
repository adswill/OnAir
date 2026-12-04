// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#pragma once
// Blind measurement of an unknown single carrier: its symbol rate (the spectral line of |x|^2) and its modulation order (the lowest
// power k of x whose spectrum holds a line: BPSK k = 2, QPSK k = 4, 8PSK k = 8; pi/4-QPSK shows twin lines in x^4, MSK and pi/2-BPSK twin lines in x^2, told apart by the |x|^2 line).
// For the Thuraya receiver's "unknown" signals; it reads nothing of their content.
#include <complex>
#include <string>
#include <vector>

namespace dect2::blind {

using cf32 = std::complex<float>;

struct Result {
    bool rateFound = false;
    double symRate = 0;      // symbols per second
    float rateDb = 0;        // the |x|^2 line over the median of its search range
    int order = 0;           // 2, 4 or 8; 0: no line found
    bool pi4 = false;        // pi/4-QPSK (x^8 line and twin x^4 lines)
    bool msk = false;        // MSK / GMSK (twin x^2 lines, rate = their spacing, constant envelope: no |x|^2 line)
    bool pi2 = false;        // pi/2-BPSK (twin x^2 lines and a |x|^2 line at the same rate)
    double offHz = 0;        // carrier offset from the line (when one was found)
    float orderDb = 0;
    double frameHz = 0;      // a comb of lines this far apart: the frame rate of a TDMA carrier (known symbols, or bursts on and off)
};

// x: the carrier at baseband (roughly centred), at `rate` samples per second; widthHz: its width at half power (a guess for the rate).
Result measure(const std::vector<cf32>& x, double rate, double widthHz);
std::string text(const Result& r);

} // namespace dect2::blind

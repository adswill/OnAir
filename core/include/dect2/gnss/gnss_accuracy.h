// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The horizontal accuracy figures shown on the GNSS fix card, from the fix's horizontal error hErrM.
// hErrM is the square root of the sum of the two horizontal variances (sigma east squared plus sigma north squared),
// so it is already the DRMS: the 2-D root mean square radius. The 2DRMS figure is twice that. For a circular error
// each axis has sigma = DRMS / sqrt(2), and CEP50 is 1.1774 sigma, so CEP50 = 0.8326 DRMS.
#pragma once
#include <cstdio>
#include <string>

namespace dect2 {

// Radius that holds half the fixes (circular error probable), metres
inline double cep50M(double hErrM) { return hErrM * 0.8326; }

// Radius that holds about 95 % of the fixes (twice the DRMS), metres
inline double twoDrmsM(double hErrM) { return hErrM * 2.0; }

// The fix card's row text, for example "CEP50 0.8 m  2DRMS 2.0 m"
inline std::string accuracyText(double hErrM) {
    char b[64];
    snprintf(b, sizeof b, "CEP50 %.1f m  2DRMS %.1f m", cep50M(hErrM), twoDrmsM(hErrM));
    return b;
}

}  // namespace dect2

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Occupied bandwidth meter: PASS or FAIL of the measured 99 % bandwidth against a user limit. Pure logic, no UI.
#pragma once

namespace dect2::x40 {

enum class ObwVerdict { None, Pass, Fail };

// No verdict without a measurement (obwHz <= 0) or without a limit (limitHz <= 0). A measurement within the limit plus the tolerance
// (a fraction of the limit: 0.5 % by default, about the meter's resolution on a signal of a few tens of kHz) passes.
inline ObwVerdict obwLimitVerdict(double obwHz, double limitHz, double tolFrac = 0.005) {
    if (!(obwHz > 0) || !(limitHz > 0)) return ObwVerdict::None;
    return obwHz <= limitHz * (1.0 + tolFrac) ? ObwVerdict::Pass : ObwVerdict::Fail;
}

} // namespace dect2::x40

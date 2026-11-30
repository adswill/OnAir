// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Airspy HF+ sample rate choice (pure, so it can be tested without the radio): the rates come from airspyhf_get_samplerates(), firmware 6.0
// lists 1475, 1024, 768, 650, 512, 256 and 192 ksps.
#pragma once
#include <algorithm>
#include <cstdint>
#include <vector>

// The smallest rate of the radio's list that is at least wantHz (within 0.1 %), else the fastest rate. 0 when the radio lists none.
inline uint32_t airspyHfPickRate(std::vector<uint32_t> rates, double wantHz) {
    if (rates.empty()) return 0;
    std::sort(rates.begin(), rates.end());
    for (uint32_t r : rates) if (r >= wantHz * 0.999) return r;
    return rates.back();
}

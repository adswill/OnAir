// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The passive radar track list as CSV (the Tracks table of the passive radar window): confirmed tracks only, one row each, header first.
#pragma once
#include "dect2/export/exporters.h"
#include "dect2/radar/passive.h"
#include <cstdio>
#include <string>
#include <vector>

namespace dect2::radar {

// lambda: wavelength (m) of the illuminator, used for the Doppler column (Doppler = -range rate / lambda).
inline std::string tracksCsv(const std::vector<Track>& tracks, double lambda) {
    xport::Table t;
    t.cols = {"track", "range_km", "rate_mps", "doppler_hz", "snr_db"};
    for (const Track& k : tracks) {
        if (!k.confirmed) continue;
        char id[16], range[24], rate[24], dop[24], snr[24];
        std::snprintf(id, sizeof id, "%d", k.id);
        std::snprintf(range, sizeof range, "%.1f", k.r / 1e3);
        std::snprintf(rate, sizeof rate, "%+.0f", k.rdot);
        std::snprintf(dop, sizeof dop, "%+.1f", -k.rdot / lambda);
        std::snprintf(snr, sizeof snr, "%.0f", k.snrDb);
        t.add({id, range, rate, dop, snr});
    }
    return xport::toCsv(t);
}

}  // namespace dect2::radar

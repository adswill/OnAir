// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Comb detector for the scanner (4.9). A switching supply or an LED driver puts a row of lines at equal spacing and about equal level into one
// sweep. Four or more peaks that fit such a row are one comb: all of its frequencies are flagged so none of them opens the scanner.
#pragma once
#include <algorithm>
#include <cmath>
#include <vector>
#include "dect2/scan/spur_db.h"

namespace dect2 {
namespace scan {

struct CombParams {
    int minPeaks = 4;            // lines needed for a comb
    double spacingTolFrac = 0.03;  // a line may sit this fraction of the spacing off its place
    double minSpacingHz = 0;     // ignore rows tighter than this (set to a few bins)
    float levelTolDb = 6.0f;     // lines of one comb are this close in level
    double binHz = 1000;         // frequency tolerance is never below one bin
};

// Frequencies (sorted) of every peak that is part of a comb in this sweep.
inline std::vector<double> findComb(std::vector<SweepPeak> pk, const CombParams& cp = CombParams()) {
    std::sort(pk.begin(), pk.end(), [](const SweepPeak& a, const SweepPeak& b) { return a.freqHz < b.freqHz; });
    const size_t n = pk.size();
    std::vector<char> flag(n, 0);
    for (size_t i = 0; i + 1 < n; i++) {
        for (size_t j = i + 1; j < n; j++) {
            const double d = pk[j].freqHz - pk[i].freqHz;
            if (d < cp.minSpacingHz || d < cp.binHz) continue;
            const double tol = std::max(cp.binHz, cp.spacingTolFrac * d);
            if (std::fabs(pk[j].levelDb - pk[i].levelDb) > cp.levelTolDb) continue;
            std::vector<size_t> chain{i, j};
            double expect = pk[j].freqHz + d;
            for (size_t k = j + 1; k < n;) {
                if (pk[k].freqHz < expect - tol) { k++; continue; }
                if (pk[k].freqHz > expect + tol) break;
                if (std::fabs(pk[k].levelDb - pk[i].levelDb) <= cp.levelTolDb) { chain.push_back(k); expect = pk[k].freqHz + d; }
                k++;
            }
            if ((int)chain.size() >= cp.minPeaks) for (size_t c : chain) flag[c] = 1;
        }
    }
    std::vector<double> out;
    for (size_t i = 0; i < n; i++) if (flag[i]) out.push_back(pk[i].freqHz);
    return out;
}

// The peaks that are not in `comb` (within one bin).
inline std::vector<SweepPeak> withoutFreqs(const std::vector<SweepPeak>& pk, const std::vector<double>& freqs, double binHz) {
    std::vector<SweepPeak> out;
    for (const auto& p : pk) {
        bool hit = false;
        for (double f : freqs) if (std::fabs(p.freqHz - f) <= binHz) { hit = true; break; }
        if (!hit) out.push_back(p);
    }
    return out;
}

}  // namespace scan
}  // namespace dect2

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The quick-tune table of a fast scan: one prepared retune per hop centre, looked up by frequency. The driver fills the entries (for a
// bladeRF, the library's quick-tune parameters); this file is the pure part. A hop the driver cannot prepare gets no entry, and the
// driver then falls back to a plain tune for it.
#pragma once
#include <cmath>
#include <cstddef>
#include <vector>

namespace dect2 {
namespace fastscan {

// The hop centres of a scan, lowHz up to highHz at stepHz (the same ends as ScanHints). One centre when the step is 0 or the range is one hop.
inline std::vector<double> quickTuneCentres(double lowHz, double highHz, double stepHz) {
    std::vector<double> c;
    const size_t n = (stepHz > 0 && highHz > lowHz) ? (size_t)std::llround((highHz - lowHz) / stepHz) + 1 : 1;
    for (size_t i = 0; i < n; i++) c.push_back(lowHz + (double)i * stepHz);
    return c;
}

template <typename Entry>
class QuickTuneTable {
public:
    // make(centreHz, entry&) returns false when the driver cannot prepare that hop; the hop then has no entry
    template <typename Make>
    void build(const std::vector<double>& centres, Make make) {
        clear();
        for (double c : centres) {
            Entry e{};
            if (make(c, e)) { hz_.push_back(c); entries_.push_back(e); }
        }
    }
    // The entry of the hop centre nearest to freqHz, when it is within tolHz; nullptr otherwise
    const Entry* find(double freqHz, double tolHz) const {
        const Entry* best = nullptr;
        double bestD = tolHz;
        for (size_t i = 0; i < hz_.size(); i++) {
            const double d = std::fabs(hz_[i] - freqHz);
            if (d <= bestD) { bestD = d; best = &entries_[i]; }
        }
        return best;
    }
    size_t size() const { return entries_.size(); }
    void clear() { hz_.clear(); entries_.clear(); }

private:
    std::vector<double> hz_;
    std::vector<Entry> entries_;
};

}  // namespace fastscan
}  // namespace dect2

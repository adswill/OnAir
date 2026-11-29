// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// TBS Crossfire identification; see rc_crossfire.h.
#include "dect2/rclink/rc_crossfire.h"
#include <algorithm>
#include <cmath>

namespace dect2 {
namespace rclink {

bool CrossfireTracker::plausible(const XfBurst& b) {
    return b.bwHz >= 60e3 && b.bwHz <= 400e3 && b.durSec >= 0.6e-3 && b.durSec <= 6e-3 && b.devHz >= 32e3 && b.devHz <= 54e3;
}

bool CrossfireTracker::add(const XfBurst& b) {
    if (!plausible(b)) return false;
    q_.push_back(b);
    if (q_.size() > 150) q_.pop_front();
    while (!q_.empty() && b.t - q_.front().t > 0.8) q_.pop_front();
    return true;
}

namespace {
struct Cluster { int count = 0; double centre = 0; };
// Phases (seconds, modulo T) -> the best window of width w; indices of the members in `in`
Cluster bestWindow(const std::vector<double>& ph, double T, double w, const std::vector<char>& skip, std::vector<int>* in) {
    Cluster best;
    const int n = (int)ph.size();
    for (int i = 0; i < n; i++) {
        if (skip[i]) continue;
        int c = 0;
        for (int j = 0; j < n; j++) {
            if (skip[j]) continue;
            double d = ph[j] - ph[i];
            d -= T * std::floor(d / T);
            if (d < w) c++;
        }
        if (c > best.count) { best.count = c; best.centre = ph[i] + 0.5 * w; }
    }
    if (in && best.count) {
        in->clear();
        for (int j = 0; j < n; j++) {
            if (skip[j]) continue;
            double d = ph[j] - (best.centre - 0.5 * w);
            d -= T * std::floor(d / T);
            if (d < w) in->push_back(j);
        }
    }
    return best;
}
} // namespace

XfLink CrossfireTracker::evaluate() const {
    XfLink out;
    const int n = (int)q_.size();
    if (n < 12) return out;
    const double w = 160e-6;
    int bestScore = 0;
    double bestT = 0;
    std::vector<double> ph(n);
    std::vector<char> none(n, 0);
    for (double T = 6.45e-3; T <= 6.90e-3; T += 0.5e-6) {
        for (int i = 0; i < n; i++) { const double t = q_[(size_t)i].t; ph[i] = t - T * std::floor(t / T); }
        // one train is enough to score; the second is added below
        const Cluster c = bestWindow(ph, T, w, none, nullptr);
        if (c.count > bestScore) { bestScore = c.count; bestT = T; }
    }
    if (bestT == 0) return out;
    // refine around the best period, then take the two best trains (uplink and downlink)
    for (double T = bestT - 1e-6; T <= bestT + 1e-6; T += 0.1e-6) {
        for (int i = 0; i < n; i++) { const double t = q_[(size_t)i].t; ph[i] = t - T * std::floor(t / T); }
        const Cluster c = bestWindow(ph, T, w, none, nullptr);
        if (c.count > bestScore) { bestScore = c.count; bestT = T; }
    }
    const double T = bestT;
    for (int i = 0; i < n; i++) { const double t = q_[(size_t)i].t; ph[i] = t - T * std::floor(t / T); }
    std::vector<int> in1, in2;
    const Cluster c1 = bestWindow(ph, T, w, none, &in1);
    std::vector<char> skip(n, 0);
    for (int i : in1) skip[(size_t)i] = 1;
    // the second train: not within 2 windows of the first
    for (int j = 0; j < n; j++) { double d = ph[j] - c1.centre; d -= T * std::floor((d + 0.5 * T) / T); if (std::fabs(d) < 2 * w) skip[(size_t)j] = 1; }
    const Cluster c2 = bestWindow(ph, T, w, skip, &in2);
    std::vector<int> all = in1;
    if (c2.count >= 4) all.insert(all.end(), in2.begin(), in2.end());
    const int members = (int)all.size();
    if (members < 12 || members * 10 < n * 6) return out;   // not most of what was heard
    if (T < kXfPeriodSec * 0.975 || T > kXfPeriodSec * 1.025) return out;    // clock error beyond 2.5 %: not a 150 Hz link
    // the period must be the fundamental: some members are exactly one period apart (a 50 Hz hopper on the same grid would also fit every third slot)
    int oneApart = 0;
    for (size_t a = 0; a < all.size(); a++)
        for (size_t b = 0; b < all.size(); b++) {
            const double dt = q_[(size_t)all[b]].t - q_[(size_t)all[a]].t;
            if (dt > 0 && std::fabs(dt - T) < w) oneApart++;
        }
    if (oneApart < 2) return out;
    // frequency lattice: the 260 kHz grid (or the 112 kHz grid of the CE 868 plan), at least four channels
    double devSum = 0, durSum = 0, snrMax = -1e9, fmin = 1e18, fmax = -1e18;
    for (int i : all) {
        const XfBurst& b = q_[(size_t)i];
        devSum += b.devHz; durSum += b.durSec; snrMax = std::max<double>(snrMax, b.snrDb);
        fmin = std::min(fmin, b.freqHz); fmax = std::max(fmax, b.freqHz);
    }
    double R = 0, grid = 0, phi0 = 0;
    for (double g : {kXfGridHz, kXfGridCeHz}) {
        double sc = 0, ss = 0;
        for (int i : all) { const double a = 2.0 * M_PI * q_[(size_t)i].freqHz / g; sc += std::cos(a); ss += std::sin(a); }
        const double r = std::sqrt(sc * sc + ss * ss) / members;
        if (r > R) { R = r; grid = g; phi0 = std::atan2(ss, sc) / (2.0 * M_PI) * g; }
    }
    if (R < 0.8) return out;
    std::vector<long> cells;
    for (int i : all) cells.push_back(std::lround((q_[(size_t)i].freqHz - phi0) / grid));
    std::sort(cells.begin(), cells.end());
    const int distinct = (int)(std::unique(cells.begin(), cells.end()) - cells.begin());
    if (distinct < 4) return out;
    out.ok = true;
    out.periodSec = T; out.rateHz = 1.0 / T;
    out.devHz = devSum / members; out.meanDurSec = durSum / members; out.snrDb = (float)snrMax;
    out.bursts = members; out.channels = distinct; out.spanHz = fmax - fmin; out.latticeR = R; out.gridHz = grid;
    if (c2.count >= 4) {
        double d = c2.centre - c1.centre;
        d -= T * std::floor(d / T);
        out.paired = (d > 0.5e-3 && d < 4.5e-3) || (T - d > 0.5e-3 && T - d < 4.5e-3);
    }
    if (centre_ > 0) {
        const double f = 0.5 * (fmin + fmax);   // burst frequencies already include the centre
        if (f > 855e6 && f < 890e6) out.band = 868;
        else if (f > 898e6 && f < 932e6) out.band = 915;
    }
    return out;
}

} // namespace rclink
} // namespace dect2

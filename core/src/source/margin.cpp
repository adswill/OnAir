// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/source/margin.h"
#include "dect2/source/gain_opt.h"
#include <cmath>
#include <cstdio>

namespace dect2 {

namespace {
struct Row { int standard; double db; };
// Decode thresholds in the receiver's own SNR / MER / Es/N0 number (docs/SENSITIVITY*.md, tools/sens). Only the broadcast modes whose telemetry number
// and the harness SNR are the same quantity are listed (DAB 3, ISDB-T 18, DVB-C 22 dB: the 90 % points of docs/SENSITIVITY.md and -3.6.md); every other mode takes its class default and is marked estimated.
const Row kRows[] = {
    {0, 6.0}, {1, 6.5}, {2, 15.0}, {3, 3.0}, {4, 4.0}, {5, 18.0}, {6, 12.0}, {7, 3.0}, {8, 9.0}, {41, 22.0},
};
}  // namespace

Threshold thresholdFor(int standard) {
    Threshold t;
    for (const Row& r : kRows) if (r.standard == standard) { t.db = r.db; t.estimated = false; return t; }
    // class defaults by engine standard (autogain modeTargetFor classes): wide OFDM/PSK ~ 8 dB, narrowband voice ~ 10 dB, narrowband data ~ 8 dB,
    // pulsed ~ 12 dB, below-noise modes (GNSS, LoRa) ~ 0 dB
    switch (standard) {
    case 13: case 45: case 143: t.db = 12; break;   // pulsed messages (ADS-B, Mode A/C, Orbcomm bursts)
    case 14: case 73: case 22: t.db = 0; break;      // below the noise
    case 10: case 34: case 39: case 46: case 47: case 51: case 11: case 33: case 35: case 40: case 48: case 52: case 28: case 57: t.db = 10; break;
    default: t.db = 8; break;
    }
    t.estimated = true;
    return t;
}

bool convertQ(double v, QUnit from, QUnit to, double bwHz, double bitrateHz, double& out) {
    if (from == to) { out = v; return true; }
    double snr;
    switch (from) {
    case QUnit::Snr: snr = v; break;
    case QUnit::Cn0: if (!(bwHz > 0)) return false; snr = v - 10 * std::log10(bwHz); break;
    default: if (!(bwHz > 0) || !(bitrateHz > 0)) return false; snr = v + 10 * std::log10(bitrateHz / bwHz); break;
    }
    switch (to) {
    case QUnit::Snr: out = snr; return true;
    case QUnit::Cn0: if (!(bwHz > 0)) return false; out = snr + 10 * std::log10(bwHz); return true;
    default: if (!(bwHz > 0) || !(bitrateHz > 0)) return false; out = snr - 10 * std::log10(bitrateHz / bwHz); return true;
    }
}

Margin computeMargin(double estimate, QUnit estUnit, const Threshold& thr) {
    Margin m;
    double e;
    if (!std::isfinite(estimate) || !convertQ(estimate, estUnit, thr.unit, thr.bwHz, thr.bitrateHz, e)) return m;
    m.valid = true;
    m.db = e - thr.db;
    m.estimated = thr.estimated;
    m.level = m.db >= 3 ? MarginLevel::Green : m.db >= 0 ? MarginLevel::Amber : MarginLevel::Red;
    return m;
}

Margin marginFor(const RxTelemetry& rx) {
    double snr;
    if (!rxSnrDb(rx, snr)) return Margin();
    return computeMargin(snr, QUnit::Snr, thresholdFor(rx.standard));
}

std::string marginText(const Margin& m) {
    if (!m.valid) return "";
    char b[64];
    if (m.level == MarginLevel::Red) return "below threshold";
    if (m.level == MarginLevel::Amber) { snprintf(b, sizeof b, "%.0f dB: about to lose it", m.db); return b; }
    snprintf(b, sizeof b, "%.0f dB to spare", m.db);
    return b;
}

void MarginTrend::add(double now, double v) {
    pts_.emplace_back(now, v);
    while (!pts_.empty() && now - pts_.front().first > win_) pts_.pop_front();
}
double MarginTrend::slopeDbPerSec() const {
    const size_t n = pts_.size();
    if (n < 4 || pts_.back().first - pts_.front().first < 3) return 0;
    double sx = 0, sy = 0, sxx = 0, sxy = 0;
    for (auto& p : pts_) { sx += p.first; sy += p.second; sxx += p.first * p.first; sxy += p.first * p.second; }
    const double d = (double)n * sxx - sx * sx;
    return d > 0 ? ((double)n * sxy - sx * sy) / d : 0;
}
const char* MarginTrend::word() const {
    const double s = slopeDbPerSec();
    return s > 0.05 ? "rising" : s < -0.05 ? "falling" : "steady";
}

}  // namespace dect2

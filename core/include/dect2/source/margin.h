// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Signal margin: how far above its decode threshold the active mode is, in dB, from the mode's own signal-quality estimate (rxSnrDb) and a per-standard
// threshold table, plus a short trend. Pure logic (no engine, no clock).
#pragma once
#include "dect2/t2/t2rx.h"
#include <deque>
#include <string>

namespace dect2 {

enum class QUnit { Snr, Cn0, EbN0 };   // an estimate in dB (SNR / MER, per bandwidth), dBHz, or Eb/N0 in dB

struct Threshold {
    double db = 0;            // in `unit`
    QUnit unit = QUnit::Snr;
    bool estimated = true;    // false only for thresholds measured by the sens harness in the receiver's own units
    double bwHz = 0, bitrateHz = 0;   // for converting Cn0 / Eb/N0 to SNR (0: not needed)
};

// The decode threshold of an engine standard (RxTelemetry::standard); a default by modulation class when unknown (estimated = true).
Threshold thresholdFor(int standard);

// Converts an estimate between units; needs bwHz (Cn0, Eb/N0) and bitrateHz (Eb/N0). Returns false when the conversion lacks a number.
bool convertQ(double v, QUnit from, QUnit to, double bwHz, double bitrateHz, double& out);

enum class MarginLevel { None, Green, Amber, Red };
struct Margin {
    bool valid = false;
    double db = 0;            // estimate - threshold
    MarginLevel level = MarginLevel::None;
    bool estimated = true;    // the threshold is a class default
};
// >= 3 dB green, 0 .. 3 dB amber ("about to lose it"), below 0 red
Margin computeMargin(double estimate, QUnit estUnit, const Threshold& thr);
// From telemetry: needs a locked mode with a published SNR (rxSnrDb); an invalid Margin otherwise
Margin marginFor(const RxTelemetry& rx);
std::string marginText(const Margin& m);   // "6 dB to spare" / "1 dB: about to lose it" / "below threshold"

// Margin over the last `windowSec`: slope in dB per second by least squares; text "rising" / "steady" / "falling"
class MarginTrend {
public:
    explicit MarginTrend(double windowSec = 20) : win_(windowSec) {}
    void add(double nowSec, double marginDb);
    void clear() { pts_.clear(); }
    double slopeDbPerSec() const;
    const char* word() const;   // needs 4+ points over 3+ s, else "steady"
private:
    double win_;
    std::deque<std::pair<double, double>> pts_;
};

}  // namespace dect2

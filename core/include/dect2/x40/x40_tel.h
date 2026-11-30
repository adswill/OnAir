// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Telemetry of the 4.0 signal modes (family block 881 - 896, docs/X40-4.0.md) and their screens.
#pragma once
#include <array>
#include <complex>
#include <cmath>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>
#include "dect2/x40/ssb_limits.h"

namespace dect2 {

struct X40Row {
    double timeSec = 0;
    std::string kind, id, text;      // what it is (English, shown through tr()), a short value, the readout
    float levelDb = 0;
    bool hasHz = false;              // the row names a frequency: hz is its offset from the radio centre (click to tune and listen)
    double hz = 0;
};

// One generic plot of a measurement tool: series of (x, y) points with axis labels, units and optional log axes. The app draws every one the same way (x40PlotDraw).
struct X40PlotSeries { std::string name; std::vector<std::pair<double, double>> pts; };
struct X40Plot {
    std::string title, xLabel, xUnit, yLabel, yUnit;   // English, shown through tr()
    bool logX = false, logY = false;
    std::vector<X40PlotSeries> series;
};

// Allan deviation of readings y (one per sample interval) at an averaging time of tau samples: non-overlapping averages of tau readings,
// sigma^2 = mean of (difference of neighbouring averages)^2 / 2. Returns -1 when there are fewer than 4 averages.
inline double x40Adev(const std::vector<double>& y, size_t tau) {
    const size_t groups = tau ? y.size() / tau : 0; if (groups < 4) return -1;
    std::vector<double> a(groups);
    for (size_t g = 0; g < groups; g++) { double s = 0; for (size_t i = 0; i < tau; i++) s += y[g * tau + i]; a[g] = s / (double)tau; }
    double s2 = 0; for (size_t g = 1; g < groups; g++) s2 += (a[g] - a[g - 1]) * (a[g] - a[g - 1]);
    return std::sqrt(s2 / (2.0 * (double)(groups - 1)));
}

// The carrier frequency accuracy meter's reading (Hz from the tuned frequency, the scatter of the last ten, the readings so far), for the app's "Use as ppm correction".
struct X40FreqAcc {
    bool carrier = false;            // a carrier is in the window now
    int readings = 0;                // readings taken so far (restarts with the meter)
    double offsetHz = 0, scatterHz = 0, centreHz = 0;
};

struct X40Telemetry {
    // ---- the part every mode has: the engine copies it into RxTelemetry; keep these members and what they mean
    uint64_t seq = 0;
    int state = 0;                   // 0 no signal, 1 energy but nothing decoded lately, 2 decoding
    double cfoHz = 0;
    float snrDb = 0;
    bool dataValid = false;
    uint64_t blocksOk = 0, blocksBad = 0;

    // ---- this family's own fields
    int variant = -1;                // x40::Variant
    double timeSec = 0, inputRate = 0;
    float levelDb = -120;
    std::string headline;            // one line on what is being heard
    std::vector<std::pair<std::string, std::string>> facts;   // label (English, shown through tr()), value
    std::vector<X40Row> rows;        // newest first
    std::vector<std::vector<std::pair<float, float>>> ookBursts;
    std::vector<X40Plot> plots;      // the tool's curves (noise floor per band, Allan deviation, phase noise)
    double obwHz = -1;               // occupied bandwidth meter: the 99 % bandwidth in Hz, -1 when there is no measurement
    std::vector<std::complex<float>> evmSyms;   // modulation quality meter: the last 2000 equalised symbols at unit amplitude (newest last)
    int evmM = 0;                    // its PSK order (2, 4 or 8); 0 when there is no reading
    X40FreqAcc freqAcc;              // the frequency accuracy meter's reading (families 754 only)
    std::array<dect2::x40::SsbReading, dect2::x40::kSsbProducts> ssb{};   // SSB test: the numbers behind the limit check (product order)
};

inline std::string x40Summary(const X40Telemetry& t) { return t.headline; }

} // namespace dect2

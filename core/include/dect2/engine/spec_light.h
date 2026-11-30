// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Spectrum "light mode" (#734): at 10 Msps a 64k-bin analyser with two blocks a frame is ~60 big FFTs a second, which stutters a slow CPU.
// Pure logic, no clock: the engine measures how much of real time the spectrum thread used and asks here which step to run at.
// Step 0 = the full look; each step halves the bins (never below kMinBins). Steps down fast (one step per busy second), recovers slowly
// (only after kCalmSeconds calm seconds in a row) so it does not flap.
#pragma once
#include <algorithm>
#include <cstddef>

namespace dect2 {
namespace speclight {

constexpr double kBusyLoad = 0.60;    // spectrum thread above this share of real time: step down
constexpr double kCalmLoad = 0.30;    // below this: counts toward recovery
constexpr int kCalmSeconds = 5;       // calm seconds in a row before stepping back up
constexpr int kMaxStep = 3;
constexpr size_t kMinBins = 8192;
constexpr double kWideRate = 8e6;     // from this sample rate: at most 32768 bins and one block a frame

struct State { int step = 0; int calm = 0; };

// One measurement (spectrum-thread seconds over wall seconds). Returns the new step.
inline int update(State& s, double load) {
    if (load > kBusyLoad) { s.calm = 0; if (s.step < kMaxStep) s.step++; }
    else if (load < kCalmLoad) { if (s.step > 0 && ++s.calm >= kCalmSeconds) { s.step--; s.calm = 0; } }
    else s.calm = 0;
    return s.step;
}

inline size_t capBins(size_t autoBins, double fs) { return fs >= kWideRate ? std::min<size_t>(autoBins, 32768) : autoBins; }
inline size_t blocksFor(double fs, size_t dflt) { return fs >= kWideRate ? 1 : dflt; }
inline size_t binsAtStep(size_t autoBins, double fs, int step) { return std::max(kMinBins, capBins(autoBins, fs) >> std::max(0, step)); }

}  // namespace speclight
}  // namespace dect2

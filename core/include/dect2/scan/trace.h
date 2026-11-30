// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The sweep trace of one range: every hop's power spectrum is stitched into one line of points across the range (the latest power wins where
// hops overlap), so the Hunt tab can draw the whole sweep with the sweep head and the hop rate. Pure code: the hunter feeds it, the view reads
// a copy taken under the lock.
#pragma once
#include <cstddef>
#include <deque>
#include <mutex>
#include <vector>

namespace dect2 {
namespace scan {

struct TraceSnapshot {
    double loHz = 0, hiHz = 0;
    double headHz = 0;              // centre of the latest hop: the sweep head
    double hopsPerSec = 0;          // over the trailing window
    double floorDb = 0, topDb = 0;  // lowest and highest seen point (the vertical scale)
    std::vector<double> db;         // one per point; NaN where the range is not swept yet
    std::vector<double> aboveDb;    // one per point: db minus that point's own slow floor (NaN where not swept)
    double topAboveDb = 0;          // highest aboveDb: the vertical scale of the sweep
    double pointHz(size_t j) const { return loHz + ((double)j + 0.5) * (hiHz - loHz) / (double)db.size(); }
};

class SpectrumTrace {
public:
    static constexpr size_t kPoints = 2000;
    SpectrumTrace(double loHz, double hiHz, size_t points = kPoints, double windowSec = 5);
    // One hop. power: n linear bins, DC in the middle (bin i sits at centreHz + (i - n/2) * rateHz / n). Only the part of the hop within
    // usableHz of the centre counts. tSec: the clock of the hop; a value below the last one starts a new pass.
    void addHop(double centreHz, double rateHz, double usableHz, const double* power, size_t n, double tSec);
    TraceSnapshot snapshot() const;
    double hopsPerSec() const;
private:
    static double rateOf(const std::deque<double>& t);
    double lo_, hi_, window_;
    std::vector<double> db_;
    std::vector<double> floor_;     // per point: falls at once to a lower level, rises only slowly (see addHop)
    double head_ = 0;
    std::deque<double> times_;
    mutable std::mutex mu_;
};

}  // namespace scan
}  // namespace dect2

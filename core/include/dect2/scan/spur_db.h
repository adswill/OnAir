// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Learned spur database for the scanner (4.9). Every radio has a few steady carriers of its own (clock harmonics, mixer leakage, a nearby
// switching supply). They are narrow, hold their level and carry no modulation, so a scanner must never open on them.
//  - observe(): feed the peaks of one sweep. A narrow (<= maxBins) peak that keeps its level (small level spread) in N consecutive sweeps
//    becomes a spur. A spur that widens or changes level (modulation appears) is removed again.
//  - isSpur()/filter(): drop spurs from the stage-1 candidate list.
//  - age(): forget spurs that were not seen for a long time.
//  - save()/load(): simple text lines, one file per radio serial.
#pragma once
#include <cstdint>
#include <iosfwd>
#include <string>
#include <vector>

namespace dect2 {
namespace scan {

// One peak of a sweep: where it is, how strong, and how many FFT bins wide at its -3 dB points.
struct SweepPeak {
    double freqHz = 0;
    float levelDb = 0;
    float widthBins = 1;
};

struct SpurEntry {
    double freqHz = 0;
    float level = 0;
    int seenInSweeps = 0;
    double lastSeen = 0;           // seconds on the caller's clock
    bool hasModulation = false;    // always false for a stored spur: one that shows modulation is removed
};

struct SpurParams {
    double binHz = 1000;           // width of one FFT bin of the sweep; also the frequency match window
    int learnSweeps = 5;           // consecutive sweeps before a steady carrier becomes a spur
    float maxBins = 2;             // wider than this is modulated
    float maxLevelStdDb = 1.0f;    // level spread of a steady carrier
    float modLevelDb = 3.0f;       // a spur this far off its level is modulated
    double ageSeconds = 30.0 * 86400.0;
};

class SpurDb {
public:
    explicit SpurDb(SpurParams p = SpurParams()) : p_(p) {}

    // One sweep at time `now` (seconds). Learns new spurs, removes spurs that show modulation, refreshes the rest.
    void observe(const std::vector<SweepPeak>& peaks, double now);
    bool isSpur(double freqHz) const;
    std::vector<SweepPeak> filter(const std::vector<SweepPeak>& peaks) const;   // the peaks that are not spurs
    void age(double now);                                                      // drop spurs not seen for ageSeconds
    const std::vector<SpurEntry>& spurs() const { return spurs_; }
    void clear() { spurs_.clear(); cand_.clear(); }

    // Text lines: "spurdb 1 <serial>" then "freqHz level seen lastSeen" per spur. load() returns false (and keeps the list) when the serial differs.
    void save(std::ostream& os, const std::string& serial) const;
    bool load(std::istream& is, const std::string& serial);
    static std::string fileName(const std::string& serial) { return "spurs_" + serial + ".txt"; }

    const SpurParams& params() const { return p_; }

private:
    struct Cand { double freqHz; int count; double mean; double m2; bool seen; };
    SpurParams p_;
    std::vector<SpurEntry> spurs_;
    std::vector<Cand> cand_;
};

}  // namespace scan
}  // namespace dect2

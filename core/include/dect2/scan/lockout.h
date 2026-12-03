// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Scan lockouts and the noise guard. Pure logic, no UI and no radio: times are seconds on any steady clock the caller picks.
//
// LockoutBook: a frequency that keeps opening the squelch without a real signal stops costing the scanner time. An open that ends with no
// proof (no lock, no speech) is "empty"; 3 empties in a row lock it automatically, and the lock is rechecked on an ageing schedule
// (3 s, 6 s, 12 s, 30 s, 1 min, 2 min, 5 min; the last step repeats). One proven hit clears the record. Users can lock a frequency for good
// (Perm) or for a while (Timed).
//
// NoiseGuard: per band, tracks the noise floor over a rolling window. When the floor rises (a broadband burst from a nearby device) the
// stage-1 threshold of that band is raised by the rise, up to a cap, and falls back as the floor recovers. Other bands are not touched.
#pragma once
#include <cstdint>
#include <deque>
#include <map>
#include <utility>

namespace dect2::scan {

enum class LockKind { None, Perm, Timed, Auto };

struct LockRecord {
    int emptyOpens = 0;        // empty opens in a row
    int provenHits = 0;        // proven hits seen (kept when empties reset)
    double lockedUntil = 0.0;  // seconds; infinity for Perm
    LockKind kind = LockKind::None;
    int agingStep = 0;         // next index into the ageing schedule
};

constexpr int kLockEmptyLimit = 3;
constexpr int kLockScheduleSteps = 7;
double lockRecheckDelayS(int step);   // 3, 6, 12, 30, 60, 120, 300; steps past the end give 300

class LockoutBook {
public:
    // An open on freqHz ended; proven = lock or speech was seen. Returns true when this call put the frequency under an Auto lock.
    bool reportOpen(int64_t freqHz, bool proven, double now);
    void lockPerm(int64_t freqHz);
    void lockTimed(int64_t freqHz, double now, double durationS);
    void unlock(int64_t freqHz);                       // clears any lock and the record
    bool isLocked(int64_t freqHz, double now) const;
    bool isLockedNear(int64_t freqHz, double tolHz, double now) const;   // any locked frequency within tolHz (the user locks the exact peak, the sweep looks at its raster cell)
    double nextRecheck(int64_t freqHz, double now) const;   // time the lock ends; < 0 when not locked, infinity for Perm
    LockKind kind(int64_t freqHz, double now) const;
    const LockRecord* record(int64_t freqHz) const;
    const std::map<int64_t, LockRecord>& records() const { return rec_; }   // every record, locked or not (frequency order)
private:
    std::map<int64_t, LockRecord> rec_;
};

class NoiseGuard {
public:
    explicit NoiseGuard(double capDb = 12.0, double windowS = 120.0) : capDb_(capDb), windowS_(windowS) {}
    void update(int band, double floorDb, double now);   // one floor reading of a band
    double raiseDb(int band) const;                      // current rise of the band, 0..cap
    double threshold(int band, double baseDb) const { return baseDb + raiseDb(band); }
private:
    double capDb_, windowS_;
    std::map<int, std::deque<std::pair<double, double>>> samples_;   // band -> (time, floor dB)
};

}  // namespace dect2::scan

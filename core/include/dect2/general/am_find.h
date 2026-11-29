// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// AM signal finder (4.8): finds the AM signals in whatever span the radio gives (any width, any band) with no fixed raster. One FFT per frame for
// the whole span; carriers are lines standing out of a local noise floor; each is classified from its sidebands: AM (carrier + both sidebands
// that show modulation), data (a pair of tones), SSB (sideband energy without a line), a bare carrier / birdie (a line that never modulates).
// The sidebands of a stronger carrier and its splatter are not signals. Activity: a carrier is active while its line is present; a line that
// stays 90 s is continuous (ATIS, beacons). When the band's raster is known (9/10 kHz MW, 5 kHz SW, 25 / 8.33 kHz air, 10 kHz CB) the
// frequency snaps to it, with the radio's tuning error taken out of the raster fit. AmAutoTune is the scanner on top: it follows the strongest
// active AM signal with hang time, priority and lockouts. Shares the idea (not the code) of am_census.h and airband_seen.h.
#pragma once
#include "dect2/common/ring.h"
#include <memory>
#include <vector>

namespace dect2 {

enum class AmFindKind { Am, Data, Ssb, Carrier };
const char* amFindKindName(AmFindKind k);

struct AmFound {
    double hz = 0;               // measured (or on the raster when snapped)
    double rawHz = 0;            // as measured
    AmFindKind kind = AmFindKind::Am;
    float snrDb = 0;             // carrier to noise in 3 kHz
    float lineDb = 0;            // carrier line over the local floor, per bin
    float bandwidthHz = 0;       // occupied width of the sidebands (0 when none seen)
    bool active = false;         // line present now (keyed up)
    bool continuous = false;     // on for 90 s or more
    bool onRaster = false;
    double firstSec = 0, lastSec = 0;   // signal clock
    double activeSec = 0;        // how long it has been on, now
};

struct AmFindConfig {
    double onDb = 10;            // a line counts above this over the local floor (per bin)
    double rasterHz = 0;         // 0: none known
    double rasterTolHz = 450;
    double continuousSec = 90;   // on this long: a continuous carrier (not tuned to by auto tune)
    double minAmSnrDb = 5;       // a line weaker than this (carrier over 3 kHz of noise) is a carrier, not an AM
};

class AmFinder {
public:
    AmFinder();
    ~AmFinder();
    bool configure(double rate, double centreHz, const AmFindConfig& c = {});
    void reset();
    void feed(const cf32* x, size_t n);
    std::vector<AmFound> found() const;      // strongest first; every kind (any thread)
    std::vector<AmFound> signals() const;    // only AM
    double rasterOffsetHz() const;           // the radio's error found from the raster (0 until known)
    double binHz() const;
private:
    struct Impl;
    std::unique_ptr<Impl> p_;
};

struct AmAutoConfig {
    double hangSec = 4;          // stay this long after the signal ended
    double minSnrDb = 8;
    std::vector<double> priorityHz;   // preempts what is playing
    std::vector<double> lockoutHz;    // never tuned to
    double matchHz = 600;
};

class AmAutoTune {
public:
    AmAutoConfig cfg;
    // Returns the frequency to tune to now, or 0 to stay. nowSec: signal clock. curHz: what the receiver plays (0 none).
    double step(double nowSec, const std::vector<AmFound>& s, double curHz);
    double target() const { return cur_; }
private:
    bool within(double a, double b) const;
    bool locked(double hz) const;
    double cur_ = 0, lastActive_ = -1e9;
};

} // namespace dect2

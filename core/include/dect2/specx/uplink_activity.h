// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Cellular uplink activity meter (a tool of the spectrum explorer). Energy and bursts only: for each uplink band that falls inside the tuned
// span it measures the power in that band every ~50 us from a short FFT, and once a second reports bursts per second, duty cycle, and peak /
// average power, plus a one-minute history of the duty cycle. Nothing is demodulated or decoded: no identities, no content, no direction
// finding. It shows that something transmitted in the band, not who or what.
// How a burst is found: a slot level that stands riseDb over the quiet floor (10th percentile of the last two seconds) for at least minUs
// counts as one burst; gaps shorter than gapUs are bridged. A band that is busy almost all the time has no quiet floor to measure, so its duty
// cycle reads low. Single-threaded: feed() and snapshot() from the same thread. No radio, no threads.
#pragma once
#include "dect2/common/ring.h"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace dect2 {

struct UplinkBand { const char* name; double loHz, hiHz; };
const UplinkBand* uplinkBands(int& count);   // GSM 900 / 1800 UL, LTE 700 / 800 / 850 / 1900 / 2100 / 2600 UL (FDD uplink halves only)

struct UplinkConfig {
    double riseDb = 6;      // level over the quiet floor that counts as transmitting
    double minUs = 200;     // shortest burst counted (a GSM burst is 577 us)
    double gapUs = 100;     // a quiet gap shorter than this does not end a burst
};

struct UplinkSlotStats {
    size_t bursts = 0;
    double dutyPct = 0;     // share of the slots inside counted bursts
    float peakDb = -200;    // highest slot level inside a burst (-200: no burst)
    float avgDb = -200;     // mean power of the slots inside bursts, in dB
};
// One window of slot levels (dB, one per slotUs) against a quiet floor in dB.
UplinkSlotStats uplinkAnalyse(const std::vector<float>& slotDb, double slotUs, double floorDb, const UplinkConfig& cfg = UplinkConfig{});

struct UplinkBandStat {
    const char* name = "";
    double loHz = 0, hiHz = 0;        // the part of the band inside the span, RF Hz
    double burstsPerSec = 0, dutyPct = 0;
    float peakDb = -200, avgDb = -200, floorDb = -200;   // dBFS of the band power
    std::vector<float> history;       // duty cycle per second, oldest first, up to 60
    uint64_t windows = 0;             // seconds measured so far
};

class UplinkActivityMeter {
public:
    UplinkActivityMeter();
    ~UplinkActivityMeter();
    // Sample rate and RF centre of the span; bands inside it are picked automatically. centreHz <= 0 switches the meter off.
    void configure(double rateHz, double centreHz);
    void setConfig(const UplinkConfig& c);
    void feed(const cf32* x, size_t n);
    bool active() const;
    void snapshot(std::vector<UplinkBandStat>& out) const;
    double slotUs() const;
private:
    struct Impl;
    std::unique_ptr<Impl> p_;
};

} // namespace dect2

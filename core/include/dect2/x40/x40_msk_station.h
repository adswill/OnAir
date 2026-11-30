// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Per-station state of the VLF MSK transmitter monitor: on air, off air, bit rate changed. Hysteresis: a station comes on after 2 reports with
// its carrier, goes off after 2 reports without it, and its bit rate changes only after 2 reports that differ from the announced rate by more than 8 %.
// Pure logic, no I/O: the decoder feeds one observation per report and turns the returned event into a row (and the app into a notification).
#pragma once
#include <cmath>
#include <map>
#include <string>

namespace dect2::x40 {

struct MskStationEvent {
    enum Kind { None, On, Off, RateChanged };
    Kind kind = None;
    std::string key;          // the station
    double rateBd = 0;        // the bit rate the event reports (On, RateChanged)
};

class MskStationTracker {
public:
    static constexpr int kOnReports = 2, kOffReports = 2, kRateReports = 2;
    static constexpr double kRateTol = 0.08;

    // present: the carrier was found in this report; rateBd: its bit rate, 0 when not read (carrier only)
    MskStationEvent update(const std::string& key, bool present, double rateBd) {
        Station& s = st_[key];
        MskStationEvent e; e.key = key;
        if (!s.on) {
            if (!present) { s.onCnt = 0; return e; }
            if (++s.onCnt < kOnReports) return e;
            s.on = true; s.onCnt = 0; s.offCnt = 0; s.rateCnt = 0; s.rate = rateBd;
            e.kind = MskStationEvent::On; e.rateBd = rateBd; return e;
        }
        if (!present) {
            s.onCnt = 0;
            if (++s.offCnt < kOffReports) return e;
            s.on = false; s.offCnt = 0; s.rateCnt = 0; s.rate = 0;
            e.kind = MskStationEvent::Off; return e;
        }
        s.offCnt = 0;
        if (rateBd <= 0) { s.rateCnt = 0; return e; }                       // carrier only: nothing to compare
        if (s.rate <= 0) { s.rate = rateBd; s.rateCnt = 0; return e; }      // first rate read while on: announced silently
        if (!differs(rateBd, s.rate)) { s.rateCnt = 0; return e; }
        if (++s.rateCnt < kRateReports) return e;
        s.rate = rateBd; s.rateCnt = 0;
        e.kind = MskStationEvent::RateChanged; e.rateBd = rateBd; return e;
    }

    bool on(const std::string& key) const { auto it = st_.find(key); return it != st_.end() && it->second.on; }

private:
    struct Station { bool on = false; int onCnt = 0, offCnt = 0, rateCnt = 0; double rate = 0; };
    static bool differs(double a, double b) { return std::fabs(a - b) > kRateTol * b; }
    std::map<std::string, Station> st_;
};

}  // namespace dect2::x40

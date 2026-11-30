// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// KAAL heard-beacon list: one row per station (callsign) with the first and last time it was heard, the number of beacon frames,
// the latest grid and position, and the best SNR. Pure logic, no GUI, so it is tested on its own (tests/kaal/test_kaal_heard.cpp).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace dect2 {

struct KaalHeard {
    std::string callsign, grid;
    double lat = 0, lon = 0;        // latest position reported by the station
    double firstUtc = 0, lastUtc = 0;   // unix time, seconds
    uint64_t count = 0;             // beacon frames counted for this station
    double bestSnrDb = 0;
};

// One beacon frame as the receiver reports it. frameNo is the receiver's running count of valid beacon frames.
struct KaalHeardSample {
    std::string callsign, grid;
    double lat = 0, lon = 0;
    double snrDb = 0;
    double utc = 0;                 // unix time, seconds
    uint64_t frameNo = 0;
};

class KaalHeardList {
public:
    // Counts one frame. Returns false, and changes nothing, for an empty callsign or for a frameNo equal to the last one counted
    // (the same frame polled twice). Any other frameNo is counted, so a receiver restart, where the count starts again, is not blocked.
    bool observe(const KaalHeardSample& s) {
        if (s.callsign.empty()) return false;
        if (seen_ && s.frameNo == lastFrame_) return false;
        seen_ = true;
        lastFrame_ = s.frameNo;
        KaalHeard* h = nullptr;
        for (KaalHeard& r : rows_) if (r.callsign == s.callsign) { h = &r; break; }
        if (!h) {
            rows_.push_back(KaalHeard{});
            h = &rows_.back();
            h->callsign = s.callsign;
            h->firstUtc = s.utc;
            h->lastUtc = s.utc;
            h->bestSnrDb = s.snrDb;
        }
        h->grid = s.grid;
        h->lat = s.lat;
        h->lon = s.lon;
        if (s.utc > h->lastUtc) h->lastUtc = s.utc;
        if (s.snrDb > h->bestSnrDb) h->bestSnrDb = s.snrDb;
        h->count++;
        return true;
    }
    void clear() { rows_.clear(); seen_ = false; lastFrame_ = 0; }
    // stations in the order they were first heard
    const std::vector<KaalHeard>& entries() const { return rows_; }

private:
    std::vector<KaalHeard> rows_;
    uint64_t lastFrame_ = 0;
    bool seen_ = false;
};

} // namespace dect2

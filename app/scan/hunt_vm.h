// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// What the Hunt tab shows, as plain data (no ImGui): the Found list with its filters and sort, the Catch card for each hand-off state, and the
// hang countdown. Pure logic: tests/scan/test_scan_hunt_vm.cpp.
#pragma once
#include "dect2/fastscan/handoff.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace huntvm {

struct Row {
    double freqHz = 0;
    double bwHz = 0;      // the signal's width when known (sweep only): a wide signal is one row however its peak wanders
    std::string mode;     // empty: not proven yet
    std::string guess;    // not proven: the best guess, shown grey as "maybe ..." (empty: none)
    std::string proof;    // one line: why it counts, or the numbers behind an unknown row
    int hits = 0;
    double lastSec = 0;   // clock of the last time it was heard
    bool proven = false, locked = false, star = false;
    std::string tag;
};

enum class Filter { All, Proven, Unknown, LockedOut };
enum class Sort { LastHeard, Frequency, Hits };

inline bool matches(const Row& r, Filter f) {
    switch (f) {
    case Filter::Proven: return r.proven && !r.locked;
    case Filter::Unknown: return !r.proven && !r.locked;
    case Filter::LockedOut: return r.locked;
    default: return true;
    }
}
inline int count(const std::vector<Row>& v, Filter f) {
    int n = 0;
    for (const Row& r : v) if (matches(r, f)) n++;
    return n;
}
// the indices of the rows to show, in order: priority stars first, then the sort (ties by frequency)
inline std::vector<int> visible(const std::vector<Row>& v, Filter f, Sort s) {
    std::vector<int> ix;
    for (int i = 0; i < (int)v.size(); i++) if (matches(v[i], f)) ix.push_back(i);
    std::stable_sort(ix.begin(), ix.end(), [&](int a, int b) {
        const Row &x = v[a], &y = v[b];
        if (x.star != y.star) return x.star;
        if (s == Sort::Frequency) return x.freqHz < y.freqHz;
        if (s == Sort::Hits && x.hits != y.hits) return x.hits > y.hits;
        if (s == Sort::LastHeard && x.lastSec != y.lastSec) return x.lastSec > y.lastSec;
        return x.freqHz < y.freqHz;
    });
    return ix;
}
// "now", "12 s", "1 min", "2 h"
inline std::string lastText(double agoSec) {
    char b[24];
    if (agoSec < 2) return "now";
    if (agoSec < 60) std::snprintf(b, sizeof b, "%d s", (int)agoSec);
    else if (agoSec < 3600) std::snprintf(b, sizeof b, "%d min", (int)(agoSec / 60));
    else std::snprintf(b, sizeof b, "%d h", (int)(agoSec / 3600));
    return b;
}

// The list of everything the hunt heard: one row per frequency (within 4 kHz), newest proof text kept
class FoundBook {
public:
    Row& seen(double freqHz, const std::string& mode, const std::string& proof, double now) {
        for (Row& r : rows_) if (std::fabs(r.freqHz - freqHz) < 4000) {
            r.hits++; r.lastSec = now;
            if (!mode.empty()) { r.mode = mode; r.proven = true; }
            if (!proof.empty()) r.proof = proof;
            return r;
        }
        Row r; r.freqHz = freqHz; r.mode = mode; r.proof = proof; r.proven = !mode.empty(); r.hits = 1; r.lastSec = now;
        rows_.push_back(r);
        return rows_.back();
    }
    // A candidate no proof confirmed: an unknown row with its guess and evidence (a proven row on the same frequency keeps its proof)
    Row& unknown(double freqHz, const std::string& guess, const std::string& evidence, double now, double bwHz = 0) {
        Row* r = nullptr;
        for (Row& x : rows_) if (std::fabs(x.freqHz - freqHz) < std::max(4000.0, (x.bwHz + bwHz) * 0.5)) { r = &x; break; }
        if (!r) { Row fresh; fresh.freqHz = freqHz; fresh.bwHz = bwHz; fresh.hits = 0; rows_.push_back(fresh); r = &rows_.back(); }
        else if (bwHz > r->bwHz) r->bwHz = bwHz;
        r->hits++; r->lastSec = now;
        if (!r->proven) { r->guess = guess; r->proof = evidence; }
        return *r;
    }
    const Row* find(double freqHz) const { for (const Row& r : rows_) if (std::fabs(r.freqHz - freqHz) < 4000) return &r; return nullptr; }
    Row* find(double freqHz) { for (Row& r : rows_) if (std::fabs(r.freqHz - freqHz) < 4000) return &r; return nullptr; }
    const std::vector<Row>& rows() const { return rows_; }
    std::vector<Row>& rows() { return rows_; }
    void clear() { rows_.clear(); }
private:
    std::vector<Row> rows_;
};

// ---- the Catch card
enum class CatchKind { NoRadio, Idle, Sweeping, Caught, Holding };
struct CatchCard {
    CatchKind kind = CatchKind::Idle;
    const char* word = "Idle";      // the state word of the setup bar (English key, shown through tr())
    bool showSignal = false;         // frequency, mode, proof and meter are filled in
    bool ringActive = false;         // the hang ring is drawn
    double hangRemainSec = 0;
    double ringFrac = 0;             // 1 full .. 0 empty
};
// hangEndSec: the clock when the hang runs out (only read in the Hang state). held: the user pressed Hold: the ring stays full.
inline CatchCard catchCard(dect2::fastscan::Handoff::State st, bool haveRadio, bool held, double nowSec, double hangEndSec, double hangSec) {
    using S = dect2::fastscan::Handoff;
    CatchCard c;
    if (!haveRadio) { c.kind = CatchKind::NoRadio; c.word = "No radio"; return c; }
    switch (st) {
    case S::Idle: c.kind = CatchKind::Idle; c.word = "Idle"; break;
    case S::Sweeping:
    case S::Confirming: c.kind = CatchKind::Sweeping; c.word = "Sweeping"; break;
    case S::Parked:
    case S::Hang:
        c.showSignal = true; c.ringActive = true;
        if (held) { c.kind = CatchKind::Holding; c.word = "Holding"; c.ringFrac = 1; c.hangRemainSec = hangSec; }
        else if (st == S::Parked) { c.kind = CatchKind::Caught; c.word = "Caught"; c.ringFrac = 1; c.hangRemainSec = hangSec; }
        else {
            c.kind = CatchKind::Holding; c.word = "Holding";
            c.hangRemainSec = std::max(0.0, std::min(hangSec, hangEndSec - nowSec));
            c.ringFrac = hangSec > 0 ? c.hangRemainSec / hangSec : 0;
        }
        break;
    }
    return c;
}
inline std::string remainText(double sec) { char b[16]; std::snprintf(b, sizeof b, "%.1f", sec); return b; }
// "122.5000" in MHz with 5 decimals for the Catch frequency: "461.03750"
inline std::string mhzText(double hz, int decimals = 4) { char b[32]; std::snprintf(b, sizeof b, "%.*f", decimals, hz / 1e6); return b; }

}  // namespace huntvm

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// What the Radios tab shows, as plain data (no ImGui): one card per connected radio with its caps, planned sweep speed, role and current
// task. The Board owns the RadioPool the roles live in; the tab only draws its cards and forwards clicks. Pure logic: tests/scan/test_scan_radios_vm.cpp.
#pragma once
#include "dect2/fastscan/plan.h"
#include "dect2/scan/radio_pool.h"
#include <cstdio>
#include <string>
#include <vector>

namespace radiosvm {

struct RadioIn {   // what the tab knows about a connected radio (from its DeviceInfo)
    int id = 0;
    std::string name, serial, board;
    double maxRateHz = 0, minFreqHz = 0, maxFreqHz = 0;
};

struct Card {
    int id = 0;
    std::string name, serial;
    std::string range;     // "1.0 - 6000.0 MHz", "" when the radio does not list one
    std::string usable;    // usable bandwidth, "2.1 MHz"
    std::string sweep;     // planned sweep speed, "12.3 MHz/s"
    dect2::scan::RadioRole role = dect2::scan::RadioRole::Listen;
    enum class Task { Off, Sweeping, Idle, Parked, Decoding, Listening } task = Task::Idle;
    std::string freq, mode; // the frequency (MHz, 4 decimals) and mode of the task; empty when there is none
};

inline std::string mhzText(double hz, int decimals) {
    char b[32];
    snprintf(b, sizeof b, "%.*f", decimals, hz / 1e6);
    return b;
}

inline const char* roleWord(dect2::scan::RadioRole r) {
    switch (r) {
        case dect2::scan::RadioRole::Scan: return "Scan";
        case dect2::scan::RadioRole::Listen: return "Listen";
        case dect2::scan::RadioRole::Decode: return "Decode";
        case dect2::scan::RadioRole::Off: return "Off";
    }
    return "Off";
}

// The caps the pool plans with, from what the radio reports and its profile (fastscan::profileForBoard).
inline dect2::scan::RadioCaps capsOf(const RadioIn& r) {
    const dect2::fastscan::RadioProfile p = dect2::fastscan::profileForBoard(r.board, r.maxRateHz);
    dect2::scan::RadioCaps c;
    c.bandwidthHz = p.rateHz * p.usableFrac;
    c.hopLatencyMs = (p.nativeSweep ? p.nativeRetuneSec : p.retuneSec) * 1e3;
    c.loHz = r.minFreqHz > 0 ? r.minFreqHz : 1e3;
    c.hiHz = r.maxFreqHz > 0 ? r.maxFreqHz : 6e9;
    return c;
}

inline double sweepMhzPerSec(const RadioIn& r) {
    return dect2::fastscan::ceilingMhzPerSec(dect2::fastscan::profileForBoard(r.board, r.maxRateHz), 0.004);
}

class Board {
public:
    // Keeps the pool in step with the connected radios: new ones are added, gone ones removed, changed caps re-added.
    void sync(const std::vector<RadioIn>& radios) {
        for (auto it = radios_.begin(); it != radios_.end();) {
            bool still = false;
            for (const RadioIn& r : radios) still = still || r.id == it->id;
            if (still) ++it; else { pool_.removeRadio(it->id); it = radios_.erase(it); }
        }
        for (const RadioIn& r : radios) {
            auto it = find(r.id);
            if (it == radios_.end()) { radios_.push_back(r); pool_.addRadio(r.id, capsOf(r)); continue; }
            if (it->maxRateHz != r.maxRateHz || it->board != r.board || it->minFreqHz != r.minFreqHz || it->maxFreqHz != r.maxFreqHz) {
                pool_.removeRadio(r.id);
                pool_.addRadio(r.id, capsOf(r));
            }
            *it = r;
        }
    }

    void setRole(int id, dect2::scan::RadioRole role) { pool_.setRole(id, role); }
    void setAuto(bool on) { pool_.setAutoRoles(on); }
    bool autoRoles() const { return pool_.autoRoles(); }
    dect2::scan::RadioPool& pool() { return pool_; }   // the scanner hands catches to it (and the tests drive it)

    std::vector<Card> cards() const {
        std::vector<Card> out;
        for (const RadioIn& r : radios_) {
            const dect2::scan::Radio* p = pool_.find(r.id);
            if (!p) continue;
            Card c;
            c.id = r.id;
            c.name = r.name;
            c.serial = r.serial;
            c.role = p->role;
            if (r.minFreqHz > 0 && r.maxFreqHz > 0) c.range = mhzText(r.minFreqHz, 1) + " - " + mhzText(r.maxFreqHz, 1) + " MHz";
            char u[32];
            snprintf(u, sizeof u, "%s MHz", mhzText(p->caps.bandwidthHz, 1).c_str());
            c.usable = u;
            char s[32];
            snprintf(s, sizeof s, "%.1f MHz/s", sweepMhzPerSec(r));
            c.sweep = s;
            taskOf(*p, c);
            out.push_back(c);
        }
        return out;
    }

private:
    std::vector<RadioIn>::iterator find(int id) {
        for (auto it = radios_.begin(); it != radios_.end(); ++it) if (it->id == id) return it;
        return radios_.end();
    }

    static void taskOf(const dect2::scan::Radio& p, Card& c) {
        using R = dect2::scan::RadioRole;
        if (p.role == R::Off) { c.task = Card::Task::Off; return; }
        if (!p.hasTask) { c.task = p.role == R::Scan ? Card::Task::Sweeping : Card::Task::Idle; return; }
        c.task = p.role == R::Scan ? Card::Task::Parked : p.role == R::Decode ? Card::Task::Decoding : Card::Task::Listening;
        c.freq = mhzText(p.task.freqHz, 4);
        c.mode = p.task.mode;
    }

    std::vector<RadioIn> radios_;
    dect2::scan::RadioPool pool_;
};

}  // namespace radiosvm

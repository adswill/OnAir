// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The Scan bar of the General screen: its pure logic. A scan of the memories (or of the band under the VFO) that stays in the same demodulator: the
// bar only retunes the channel (live engine.retune), never switches the mode or restarts the radio. The channel stepping, the dwell, the hang (resume
// delay) and the priority revisit are scanlist::Machine's (app/scan/scan_list.h); this header decides what the machine is given (memories of this
// mode only, the band's bounds from the band plan) and keeps the lockout list. No ImGui, no engine: tests/app/test_general_scan.cpp drives it.
#pragma once
#include "../scan/scan_list.h"
#include "../scan/scan_plan.h"
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace genscan {

// One memory as the bar sees it (the UI copies these out of the memory bank).
struct Mem {
    double mhz = 0;
    std::string mode, name;
    double dwellSec = 0;               // 0: the bar's default
    bool lockout = false, priority = false;
};

enum class What { Memories, Band };

struct Settings {
    double dwellSec = 2;               // how long a quiet channel is listened to
    double resumeSec = 3;              // after the squelch closes, stay this long before moving on
    double prioritySec = 5;            // the priority channel is looked at this often (0: never)
    bool priorityOn = true;
    double stepKhz = 25;               // band scan step
};

inline constexpr size_t kMaxBandSteps = 5000;

// Memories the bar can scan in this demodulator: the ones whose mode key equals the General mode's, with a usable frequency.
inline std::vector<Mem> sameMode(const std::vector<Mem>& all, const std::string& modeKey) {
    std::vector<Mem> v;
    for (const Mem& m : all) if (m.mhz > 0 && m.mode == modeKey) v.push_back(m);
    return v;
}
// True when a memory of the scan needs another mode: then the existing scanner (which switches modes) takes over.
inline bool needsOtherMode(const std::vector<Mem>& all, const std::string& modeKey) {
    for (const Mem& m : all) if (m.mhz > 0 && m.mode != modeKey) return true;
    return false;
}

// True when the dial was turned by hand: it now sits more than half a step away from the value the scan last set (a scan's own retune never does).
inline bool movedByHand(double lastSetMhz, double nowMhz, double stepKhz) {
    return std::fabs(nowMhz - lastSetMhz) * 1000.0 > stepKhz * 0.5 + 1e-9;
}

// A band's bounds: clipped to what the engine can tune is the UI's business; here the range must be ordered and the step positive, and the number of
// steps is capped (a huge band at a tiny step is cut, not allocated).
struct BandRange { double loMhz = 0, hiMhz = 0, stepKhz = 25; bool ok = false; };
inline BandRange bandRange(double loHz, double hiHz, double stepKhz) {
    BandRange r;
    if (!(stepKhz > 0)) stepKhz = 25;
    if (!(loHz > 0) || hiHz < loHz) return r;
    r.loMhz = loHz / 1e6; r.hiMhz = hiHz / 1e6; r.stepKhz = stepKhz;
    const double n = (r.hiMhz - r.loMhz) * 1000.0 / stepKhz;
    if (n > (double)kMaxBandSteps - 1) r.hiMhz = r.loMhz + (kMaxBandSteps - 1) * stepKhz / 1000.0;
    r.ok = true;
    return r;
}

class Scan {
public:
    scanlist::Machine m;
    What what = What::Memories;
    std::vector<double> lockedMhz;     // everything locked out during this run (the UI writes memories' lockouts back)

    bool running() const { return m.running(); }
    const scanlist::Target& target() const { return m.target(); }

    void apply(const Settings& s) {
        m.hangSec = std::max(0.0, s.resumeSec);
        m.prioritySec = s.priorityOn ? std::max(0.0, s.prioritySec) : 0;
        m.settleSec = 0.3;
    }
    // Memories of this mode. false: nothing to scan (every one locked out, or none). The caller tunes to target().
    bool startMemories(const std::vector<Mem>& mems, const Settings& s, double now) {
        what = What::Memories; lockedMhz.clear();
        apply(s);
        m.useBand = false; m.list.clear(); m.bandLockouts.clear();
        bool prio = false;
        for (const Mem& x : mems) {
            scanlist::Entry e;
            e.mhz = x.mhz; e.mode = x.mode; e.name = x.name;
            e.dwellSec = x.dwellSec > 0 ? x.dwellSec : s.dwellSec;
            e.lockout = x.lockout;
            e.priority = s.priorityOn && x.priority && !prio;
            prio = prio || e.priority;
            m.list.push_back(e);
        }
        return m.start(now);
    }
    bool startBand(const BandRange& b, const std::string& modeKey, const Settings& s, double now) {
        what = What::Band; lockedMhz.clear();
        if (!b.ok) return false;
        apply(s);
        m.useBand = true; m.list.clear(); m.bandLockouts.clear();
        m.band.startMhz = b.loMhz; m.band.stopMhz = b.hiMhz; m.band.stepKhz = b.stepKhz; m.band.mode = modeKey; m.band.dwellSec = s.dwellSec;
        return m.start(now);
    }
    void stop() { m.stop(); }
    // Once a frame. ready: the receiver delivers; squelchOpen: the General receiver's squelch is open (the activity). true: tune to target().
    bool tick(double now, bool ready, bool squelchOpen) { return m.tick(now, ready, squelchOpen); }
    // Lock out the channel now on and move on. true: tune to target(); false: nothing left (the scan stopped).
    bool lockout(double now) {
        if (!m.running()) return false;
        lockedMhz.push_back(m.target().mhz);
        return m.lockout(now);
    }
    bool skip(double now) { return m.skip(now); }
    // Plain-words status for the bar.
    std::string status() const {
        switch (m.state()) {
        case scanlist::Machine::Idle: return "Not scanning";
        case scanlist::Machine::Dwell: return "Listening for a signal";
        case scanlist::Machine::Hold: return "Signal: holding";
        case scanlist::Machine::Hang: return "Signal ended: waiting before moving on";
        }
        return "";
    }
};

// What the squelch-based stop means, for the bar's tooltip and its warning line.
inline std::string rule(const Settings& s, bool squelchOn) {
    char b[200];
    if (!squelchOn) return "Squelch is off, so nothing counts as a signal: turn the squelch on for the scan to stop on stations.";
    snprintf(b, sizeof b, "Stops while the squelch is open; moves on %.0f s after it closes; each quiet channel is heard for %.0f s.", s.resumeSec, s.dwellSec);
    return b;
}

}  // namespace genscan

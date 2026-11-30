// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The hunt on the spectrum: "Scan" dropdown (range, target, bandwidth, Start / Stop) and the hand-off. The sweep runs on a worker thread; on a
// proof the radio is retuned live to the hit, the decoder of the mode starts with the pre-roll, the carrier is followed, and after the hang
// the sweep starts again by itself.
#pragma once
#include <memory>
#include "../app.h"
#include "dect2/fastscan/handoff.h"
#include "dect2/fastscan/plan.h"
#include "dect2/scan/lockout.h"
#include "dect2/scan/spur_db.h"
#include "dect2/scan/trace.h"
#include "hunt_vm.h"

namespace huntrun {
bool running();
void stop();
std::string sweepKey(const dect2::DeviceInfo& d);   // the key a radio is kept under as the "Sweep with" pick (name and serial)
void dropdown(App& a, double viewLoHz, double viewHiHz);   // the "Scan" button + pop-up; viewLoHz / viewHiHz: the visible span (0: unknown)
struct HuntView {   // what the Hunt tab draws (one copy per frame; book and spurs point at the hunt's own lists)
    bool hasRadio = false, active = false, held = false;
    dect2::fastscan::Handoff::State state = dect2::fastscan::Handoff::Idle;
    double freqHz = 0, hangSec = 1.5, hangEnd = 0, hopsPerSec = 0, elapsedSec = 0;
    std::string mode, note;
    int passes = 0, spursSkipped = 0;
    std::vector<dect2::fastscan::FreqRange> ranges;
    const huntvm::FoundBook* book = nullptr;
    const dect2::scan::SpurDb* spurs = nullptr;
    std::vector<std::shared_ptr<const dect2::scan::SpectrumTrace>> traces;   // one per range (parallel to ranges): the sweep the spectrum draws
};
HuntView view(const App& a);
bool start(App& a, const std::vector<dect2::fastscan::FreqRange>& ranges, int target, double bwKhz);   // target: index in huntChoices()
void hold(bool on);                // keep the parked channel until released
void skip();                       // back to the sweep now
void lockOutCurrent();             // lock out the parked frequency, then skip
void lockOut(double freqHz);       // toggle a row's lockout
const dect2::scan::LockoutBook& lockBook();                // the hunt's lockouts (Lists tab)
void unlock(double freqHz);                                // clears a lockout of the hunt
void setPriority(double freqHz, double everySec, double bwKhz);   // priority channel: visited every everySec s (0 or freq 0: off)
void togglePriority(double freqHz);
void tick(App& a);                                          // every frame: takes a lock, parks, follows the carrier, resumes
}  // namespace huntrun

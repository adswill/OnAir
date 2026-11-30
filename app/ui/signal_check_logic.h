// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Signal check verdict (pure, no ImGui): turns a reception doctor diagnosis into one verdict for the card:
// a problem word and tone, one line of cause, and one fix id. The first real problem wins, in this order:
// radio/driver, clipping, no signal / weak signal, off-centre / rate too narrow / wrong mode, drops, interferer.
// LooksFine, DC spike and I/Q imbalance never decide the verdict (they stay in the details).
// Tested in tests/app/test_signal_check.cpp.
#pragma once
#include "dect2/doctor/reception_doctor.h"
#include <climits>
#include <string>

namespace signalcheck {

enum class Problem { Ok, Radio, Overload, NoSignal, Weak, OffCentre, RateTooNarrow, WrongMode, Drops, Interferer };
enum class Tone { Good, Warn, Bad };   // the UI maps these to palette colours (pal::), never literal colours

struct Verdict {
    Problem problem = Problem::Ok;
    Tone tone = Tone::Good;
    std::string word;                       // the problem word on the card ("OK" when nothing is wrong)
    std::string cause;                      // one line: why, in plain words
    dect2::doctor::Code code = dect2::doctor::Code::LooksFine;   // the doctor's code behind the verdict (LooksFine for OK / radio)
    dect2::doctor::Fix fix = dect2::doctor::Fix::None;    // the one fix id, taken from the chosen finding
    double value = 0;                       // the fix's number (dB, Hz, rate), from the finding
    std::string modeId, subId;              // SwitchMode: the mode to open
};

// Rank of a doctor code in the verdict order (lower wins); -1 for codes that never decide the verdict.
inline int verdictRank(dect2::doctor::Code c) {
    switch (c) {
        case dect2::doctor::Code::Clipping: return 0;
        case dect2::doctor::Code::NoSignal: return 1;
        case dect2::doctor::Code::WeakSignal: return 2;
        case dect2::doctor::Code::OffCentre: return 3;
        case dect2::doctor::Code::RateTooNarrow: return 4;
        case dect2::doctor::Code::WrongMode: return 5;
        case dect2::doctor::Code::UsbDrops: return 6;
        case dect2::doctor::Code::CpuDrops: return 7;
        case dect2::doctor::Code::Interferer: return 8;
        default: return -1;
    }
}

inline Verdict signalVerdict(const dect2::doctor::Report& rep, bool radioOrDriverProblem) {
    Verdict v;
    if (radioOrDriverProblem) {
        v.problem = Problem::Radio;
        v.tone = Tone::Bad;
        v.word = "Radio";
        v.cause = "The radio or its driver is not delivering samples.";
        return v;
    }
    const dect2::doctor::Finding* best = nullptr;
    int bestRank = INT_MAX;
    for (const auto& f : rep.findings) {
        int r = verdictRank(f.code);
        if (r >= 0 && r < bestRank) { best = &f; bestRank = r; }
    }
    if (!best) {
        v.problem = Problem::Ok;
        v.tone = Tone::Good;
        v.word = "OK";
        v.cause = "Nothing is wrong with the signal.";
        return v;
    }
    v.code = best->code;
    v.cause = best->text;
    v.fix = best->fix;
    v.value = best->value;
    v.modeId = best->modeId;
    v.subId = best->subId;
    switch (best->code) {
        case dect2::doctor::Code::Clipping:      v.problem = Problem::Overload;      v.tone = Tone::Bad;  v.word = "Overload"; break;
        case dect2::doctor::Code::NoSignal:      v.problem = Problem::NoSignal;      v.tone = Tone::Bad;  v.word = "No signal"; break;
        case dect2::doctor::Code::WeakSignal:    v.problem = Problem::Weak;          v.tone = Tone::Warn; v.word = "Weak"; break;
        case dect2::doctor::Code::OffCentre:     v.problem = Problem::OffCentre;     v.tone = Tone::Warn; v.word = "Off centre"; break;
        case dect2::doctor::Code::RateTooNarrow: v.problem = Problem::RateTooNarrow; v.tone = Tone::Warn; v.word = "Rate too narrow"; break;
        case dect2::doctor::Code::WrongMode:     v.problem = Problem::WrongMode;     v.tone = Tone::Warn; v.word = "Wrong mode"; break;
        case dect2::doctor::Code::UsbDrops:
        case dect2::doctor::Code::CpuDrops:      v.problem = Problem::Drops;         v.tone = Tone::Bad;  v.word = "Drops"; break;
        case dect2::doctor::Code::Interferer:    v.problem = Problem::Interferer;    v.tone = Tone::Warn; v.word = "Interferer"; break;
        default: break;
    }
    return v;
}

// The card's state, and the numbers in its Details part (pure; the card draws them with tr()).
struct CardState { bool open = false; bool have = false; };
inline bool showsCard(const CardState& s) { return s.open && s.have; }   // a closed card draws nothing, and an open one waits for a result

struct Details {
    double levelDbfs = 0, peak = 0, clipPct = 0, floorDbfs = 0, overFloorDb = 0;
    double offsetKhz = 0, bwKhz = 0, dcDb = 0, imageRejDb = 0;
    bool drops = false;
};
inline Details details(const dect2::doctor::Report& rep, bool drops) {
    const auto& m = rep.m;
    Details d;
    d.levelDbfs = m.rmsDbfs; d.peak = m.peak; d.clipPct = m.clipPct; d.floorDbfs = m.floorDbfs;
    d.overFloorDb = m.strongestOverFloorDb; d.offsetKhz = m.strongestHz / 1e3; d.bwKhz = m.strongestBwHz / 1e3;
    d.dcDb = m.dcOverDb; d.imageRejDb = m.imageRejDb; d.drops = drops;
    return d;
}

} // namespace signalcheck

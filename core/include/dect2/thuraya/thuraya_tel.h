// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Thuraya (GMR-1) receiver telemetry, shared by the receiver and the UI.
// The first members are copied into RxTelemetry (history plot, top bar): keep them and their meaning.
#pragma once
#include "dect2/thuraya/gmr1_l3.h"
#include <complex>
#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

namespace dect2 {

constexpr size_t kThurayaEventsMax = 400;
constexpr size_t kThurayaSymbolPts = 512;

// one 31.25 kHz carrier being watched
struct ThurayaCarrier {
    int arfcn = 0;               // 0: not on the grid yet (dial frequency unknown)
    double freqMhz = 0;          // where it is, with the measured offset
    double offsetHz = 0;         // against the capture's centre
    float snrDb = 0;             // in the channel, against the band's floor
    int role = 0;                // 0 unknown, 1 BCCH (broadcast, FCCH found), 2 traffic / dedicated, 3 CCCH (paging / access)
    bool locked = false;         // frame timing known
    double cfoHz = 0;            // measured (FCCH or bursts) against the grid
    float burstSnrDb = 0;        // the last decoded burst
    uint64_t bursts = 0, crcOk = 0, crcBad = 0;
    // traffic: what was seen in the last frames (counts per burst type)
    uint64_t voiceBursts = 0, keepAlive = 0, facchClear = 0, facchCiphered = 0, sdcch = 0, data6 = 0, data9 = 0;
    int activeSlots = 0;         // timeslots with traffic bursts now
    std::string lastText;
    double lastSeenSec = 0;
};

struct ThurayaEvent {
    int64_t utc = 0;
    double timeSec = 0;
    int arfcn = 0;
    int kind = 0;                // 0 system, 1 paging, 2 assignment, 3 reject, 4 cell broadcast, 5 signalling in the clear, 6 ciphered, 7 traffic
    std::string text;
};

struct ThurayaBeam {             // one spot beam (one BCCH carrier)
    int arfcn = 0;
    gmr1::SystemInfo si;
    int fn = -1;                 // TDMA frame number of the last BCCH block with segment 2A
    gmr1::GpsBroadcast gps;      // the GPS broadcast channel (GBCH), when the beam sends one
    double lastSec = 0;
};

// a signal in the capture that is not a single GMR-1 carrier (Investigate)
struct ThurayaOtherSignal {
    double freqMhz = 0, offsetHz = 0, widthKhz = 0;
    float snrDb = 0;             // peak over the floor
    std::string fit;             // what its width fits (or what a sync signal found in it proved)
    std::string confirmed;       // a sync signal found in it (3GPP NB-NTN NPSS), empty: not looked for or not found
    double firstSec = 0, lastSec = 0;
    int scans = 0;
    bool reported = false;
};

// a message or system information segment the decoder does not know (Investigate)
struct ThurayaUnknown {
    std::string what;
    uint64_t count = 0;
    double firstSec = 0, lastSec = 0;
    int arfcn = 0;
    std::string rawHex;          // broadcast segments only (control channel content is never kept)
};

// the GPS broadcast channel's orbit of one GPS satellite against the almanac's (Investigate)
struct ThurayaGpsCheck {
    int prn = 0, arfcn = 0;
    double diffKm = 0, fitTowSec = 0;
};

// one satellite over the session (Investigate): the position its beams broadcast (segment 3A) and its broadcast carrier's frequency error.
// A satellite in an inclined orbit moves north and south once a day and its frequency swings with it; the receiver's own drift is in
// the frequency too (it cancels between two satellites heard at once).
struct ThurayaSatTrack {
    int satId = -1;
    double firstSec = 0, lastSec = 0;
    double latMin = 1e9, latMax = -1e9, lonMin = 1e9, lonMax = -1e9, radMin = 1e9, radMax = -1e9;
    std::vector<std::pair<double, float>> cfo;   // (session time s, Hz) every 30 s, the last 24 h
    bool movedNoted = false;                     // an event said its latitude moves
};

// a broadcast segment whose content changed (Investigate): the network changing what it tells every terminal (access barring, position
// policy, neighbours, power control...). A new content counts once it is seen twice.
struct ThurayaSiChange {
    double sec = 0;
    int arfcn = 0;
    std::string segment;         // "1A", "3I"...
    std::string before, after;   // the segment's bits, hex
};

// network activity minute by minute (Investigate): counts only, never who
struct ThurayaMinute {
    double startSec = 0;
    uint32_t pages = 0, pagedTerminals = 0, assignments = 0, rejects = 0;
    uint32_t alertBursts = 0;    // BACH bursts (high-penetration alerts to handsets that cannot hear paging; counted, never read)
    int busySlots = 0;           // the most traffic timeslots busy at once in that minute
};

struct ThurayaTelemetry {
    uint64_t seq = 0;
    int state = 0;               // 0 nothing, 1 carriers seen, 2 an FCCH found (frame lock), 3 system information decoded
    double cfoHz = 0;            // the receiver's frequency error (from the FCCH), Hz at the tuned frequency
    float snrDb = 0;             // Es/N0 of the broadcast carrier (its BCCH bursts averaged)
    float levelDb = -200;
    bool dataValid = false;      // a BCCH block passed its CRC in the last 5 s
    uint64_t blocksOk = 0;       // CRC passed (all channels)
    uint64_t blocksBad = 0;
    double timeSec = 0, inputRate = 0, dialMhz = 0;
    double ppm = 0;              // the receiver's clock error estimated from the FCCH
    int carriersSeen = 0, carriersActive = 0;
    uint64_t bcchBlocks = 0, pages = 0, pagedTerminals = 0, assignments = 0, rejects = 0, cbchPages = 0, clearSignalling = 0, cipheredBlocks = 0;
    uint64_t voiceBursts = 0, keepAliveBursts = 0, dataBursts = 0, fcchBursts = 0;
    uint64_t alertBursts = 0;    // BACH bursts on the broadcast carrier: 15 make one alert to one handset (counted, never read)
    uint64_t dc6Combined = 0;    // paging / access grant / cell broadcast blocks recovered the same way
    uint64_t bcchCombined = 0;   // BCCH blocks recovered by adding repeats (below the single-block threshold)
    uint64_t gbchBlocks = 0;     // GPS broadcast channel blocks
    uint64_t gbchCombined = 0;   // of those, recovered by adding repeats
    int activeCalls = 0;         // traffic channels busy now (voice / data timeslot groups)
    // position policy: refusals by reject cause, position checks accepted, country / region names sent (counted, never shown), redirects,
    // and the position reporting the network asks for in its rejects
    std::map<std::string, uint64_t> rejectCauses;
    uint64_t positionAccepted = 0, regionTexts = 0, redirects = 0;
    int rejectPosTimerMin = -1, rejectPosDistKm = -1;
    std::vector<ThurayaOtherSignal> otherSignals;
    std::vector<ThurayaUnknown> unknowns;
    std::vector<ThurayaGpsCheck> gpsChecks;
    std::vector<ThurayaSatTrack> satTracks;
    std::vector<ThurayaSiChange> siChanges;    // oldest first, at most 100
    std::vector<ThurayaMinute> activity;       // oldest first, the last 24 h
    gmr1::GpsAlmanac almanac;    // the GPS almanac sent in unused paging slots (the same in every beam)
    std::vector<ThurayaCarrier> carriers;
    std::vector<ThurayaBeam> beams;
    std::vector<ThurayaEvent> events;          // newest first
    std::vector<std::string> cbchTexts;        // cell broadcast pages, newest first
    std::vector<std::complex<float>> symbols;  // the newest burst's symbols
    std::vector<float> spectrum;               // channel powers over the capture, dB (one per 31.25 kHz)
    double spectrumStartMhz = 0;
};

inline std::string thurayaSummary(const ThurayaTelemetry& t) {
    char b[200];
    if (t.state >= 3 && !t.beams.empty()) {
        const auto& s = t.beams.front().si;
        if (s.has3A) snprintf(b, sizeof b, "Thuraya: spot beam on carrier %d, network %03d-%02d, LAC %d, %zu beams", t.beams.front().arfcn, s.mcc, s.mnc, s.lac, t.beams.size());
        else snprintf(b, sizeof b, "Thuraya: spot beam on carrier %d, system information", t.beams.front().arfcn);
        return b;
    }
    if (t.state == 2) return "Thuraya: frame lock, reading the broadcast channel";
    if (t.state == 1) { snprintf(b, sizeof b, "Thuraya: %d active carriers, looking for a broadcast channel", t.carriersActive); return b; }
    return "Thuraya: no signal";
}

} // namespace dect2

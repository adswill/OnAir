// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// What the DVB-NIP receiver reports (see dvbnip_rx.h): the physical layer report, the announcement documents, the sessions and the files.
#pragma once
#include "dect2/dvbnip/dvbnip_meta.h"
#include "dect2/dvbs/dvbs_tel.h"
#include <cstdint>
#include <string>
#include <vector>

namespace dect2 {

// One file of a FLUTE session
struct DvbNipFileTel {
    std::string session;                  // "announcement" or "group:port" of a service session
    std::string location, type;           // Content-Location and Content-Type from the FDT (empty until the FDT names the TOI)
    uint64_t toi = 0, length = 0, symbolsHave = 0, symbolsTotal = 0;
    bool complete = false;
    int md5 = -1;                         // 1 matched, 0 did not, -1 none given
    std::string kind;                     // "nif", "sif", "servicelist", "gateway", "slep", "mpd", "segment", "" for a complete file
};
struct DvbNipSessionTel {
    std::string name, protocol, group, source;   // protocol "FLUTE"
    int port = 0;
    bool announcement = false;
    uint64_t packets = 0, bad = 0, fdtInstances = 0, files = 0, filesComplete = 0, bytes = 0;
};

struct DvbNipTelemetry {
    // ---- the part every mode has (copied from the physical layer): see DvbsTelemetry
    uint64_t seq = 0;                     // grows with every change of the physical layer report or of anything below, never restarts
    int state = 0;                        // 0 searching, 1 partly locked, 2 locked and decoding
    double cfoHz = 0;
    float snrDb = 0;
    bool dataValid = false;               // announcement files are arriving
    uint64_t blocksOk = 0, blocksBad = 0;

    // ---- this mode's own fields
    DvbsTelemetry phy;                    // the whole physical layer report (standard, MODCOD, symbol rate, GSE content, ...)
    uint64_t gseFrames = 0, ipPackets = 0, udpDatagrams = 0;
    bool announcement = false;            // the announcement channel was seen
    std::string announceSource;           // source address of the announcement channel (one per NIP stream)
    uint64_t streamChanges = 0;           // times the announcement channel source address changed
    bool haveNif = false, haveSif = false, haveGateway = false;
    dvbnip::Nif nif;
    dvbnip::Sif sif;
    std::vector<dvbnip::DvbiServiceList> serviceLists;
    dvbnip::GatewayConfig gateway;
    std::vector<DvbNipSessionTel> sessions;
    std::vector<DvbNipFileTel> files;     // the files of every session, announcement first (at most 256)
    size_t serviceCount = 0;              // services in all the service lists
};

inline std::string dvbnipSummary(const DvbNipTelemetry& t) {
    char b[240];
    snprintf(b, sizeof b, "DVB-NIP: %s  %.3f Msym/s  Es/N0 %.1f dB  IP packets %llu  files %zu  services %zu", t.announcement ? "announcement found" : "searching",
             t.phy.symbolRate / 1e6, t.snrDb, (unsigned long long)t.ipPackets, t.files.size(), t.serviceCount);
    return b;
}

} // namespace dect2

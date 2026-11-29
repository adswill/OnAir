// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// DVB-NIP receiver (ETSI TS 103 876): a DVB-S2 / S2X carrier whose BBFRAMEs carry GSE-Lite (or GSE-HEM, or GSE) with IP multicast inside.
// It wraps DvbsReceiver (the whole physical layer: symbol rate, MODCOD, S2X, ISI), takes the BBFRAMEs it hands over, de-encapsulates the GSE
// and the IP packets, and reads the announcement channel (FLUTE on 224.0.23.14:3937, TSI 0): the Network Information File, the Service
// Information File, DVB-I service lists, the multicast gateway configuration. The sessions the gateway configuration names (FLUTE) are
// received too and their files kept, so a later stage can play the DASH services. Same contract as the other receivers: configure() once,
// feed() from the analysis thread, telemetry() and the setters from the interface thread.
// Not covered: ROUTE sessions, IPv6 multicast (FF0X::12D), ROHC-U compressed headers, AL-FEC other than FEC encoding id 0, content protection.
#pragma once
#include "dect2/dvbnip/dvbnip_flute.h"
#include "dect2/dvbnip/dvbnip_meta.h"
#include "dect2/dvbs/dvbs_rx.h"
#include <cstdint>
#include <functional>
#include <memory>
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

class DvbNipReceiver {
public:
    DvbNipReceiver();
    ~DvbNipReceiver();

    void configure(double inputRateHz);
    bool ready() const;
    void reset();                         // after a retune: forget the signal and everything learned from it
    void resetNow();                      // reset() on the calling thread (nothing may be feeding)
    void feed(const cf32* x, size_t n);
    bool telemetry(DvbNipTelemetry& out, uint64_t lastSeq);   // true when something changed since lastSeq (lastSeq 0: always, once there is a report)
    void flush();                         // waits until everything fed so far is decoded and delivered (recordings, tests)
    void setLogCallback(std::function<void(const std::string&)> cb);

    // physical layer controls, passed on to DvbsReceiver
    void setSymbolRate(double hz) { phy().setSymbolRate(hz); }
    void setRollOff(double r) { phy().setRollOff(r); }
    void selectCarrier(bool on, double offsetHz) { phy().selectCarrier(on, offsetHz); }
    void setIsi(int isi) { phy().setIsi(isi); }
    void setPlScrambling(int n) { phy().setPlScrambling(n); }
    void setComputeMode(int m) { phy().setComputeMode(m); }
    void setBlocking(bool b) { phy().setBlocking(b); }

    // IP packets from another source than the signal (a recording of IP, tests): same path as the packets the GSE de-encapsulation finds
    void feedIp(const uint8_t* ip, size_t n);

    // A file is whole (any session): `session` as in DvbNipFileTel. Runs on the receiver thread. A later stage plays the DASH services from these.
    using FileCallback = std::function<void(const std::string& session, const dvbnip::FluteFileInfo&, const std::vector<uint8_t>&)>;
    void setFileCallback(FileCallback cb);
    bool fileData(const std::string& location, std::vector<uint8_t>& out) const;   // the latest complete file of that Content-Location, any session

    DvbsReceiver& phy();

private:
    struct Impl;
    std::unique_ptr<Impl> p_;
};

} // namespace dect2

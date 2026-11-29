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
#include "dect2/dvbnip/dvbnip_tel.h"
#include "dect2/dvbs/dvbs_rx.h"
#include "dect2/engine/mode_tuning.h"
#include "dect2/engine/mode_synth.h"
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace dect2 {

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

ModeTuning dvbnipTuning();   // same bands and rates as DVB-S/S2; engine standard 906
// Test signal: the test stream (announcement channel, gateway configuration, one media session) in DVB-S2 QPSK; SynthConfig: snrDb Es/N0, cfoHz
std::unique_ptr<ModeSynth> makeDvbNipSynth(const SynthConfig& cfg, double sampleRate);

} // namespace dect2

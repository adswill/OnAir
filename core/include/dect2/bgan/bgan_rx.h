// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Inmarsat BGAN forward bearers (ETSI TS 102 744 "Family SL"), signalling and structure only: which carriers are BGAN, what bearer type they are, satellite,
// spot beam, network, load and the system information the network broadcasts. No subscriber identity. User data is an opt-in capture (bgan_data.h, off by
// default, counts-only summary, pcap saved by the user); IPv4 is found by header checksum inside each connection's stream, because the payload framing
// above the connection PDU is not known.
// Not validated on a real BGAN signal: synthetic signals only (docs/BGAN-3.7.md). Engine standard 247, active standard 246, family 245.
#pragma once
#include "dect2/engine/mode_tuning.h"
#include "dect2/bgan/bgan_tel.h"
#include <complex>
#include <cstddef>
#include <functional>
#include <memory>
#include <string>

namespace dect2 {

class BganReceiver {
public:
    BganReceiver();
    ~BganReceiver();
    void configure(double inputRateHz);
    void setSignalOffset(double hz);              // not used: the carriers are found anywhere in the capture
    void setCenterHz(double hz);
    bool ready() const;
    void reset();                                 // a new tuning (the tables stay)
    void clearResults();
    void feed(const std::complex<float>* x, size_t n);
    bool telemetry(BganTelemetry& out, uint64_t lastSeq);
    void setLogCallback(std::function<void(const std::string&)> cb);
    void setScanStatus(bool scanning, int step, int steps);
    void setCaptureData(bool on);                 // user data of forward bearers: counts and a pcap the user saves; off by default
    std::string dataPcap() const;                 // the carved IPv4 packets as a pcap file (link type RAW)
private:
    struct Impl;
    std::unique_ptr<Impl> p_;
};

ModeTuning bganTuning();
std::string bganSummary(const BganTelemetry& t);

} // namespace dect2

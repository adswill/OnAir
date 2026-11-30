// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// WirelessHART monitor (IEC 62591): a wide capture of the 2.4 GHz band is split into the 2 MHz 802.15.4 channels (11 - 26, 5 MHz apart) that
// fit inside it, each channel is demodulated by the 802.15.4 O-QPSK receiver (zigbee_rx.h), so the network's channel hopping does not matter, and
// the frames are read as WirelessHART link and network headers (whart_proto.h). Receive only: the MIC and the payloads under session keys are
// shown as encrypted; nothing is decrypted.
//
// Written to the engine's contract: configure() once the sample rate is known, feed() from the analysis thread (never blocks),
// telemetry() and the setters from the interface thread.
#pragma once
#include "dect2/engine/mode_tuning.h"
#include "dect2/common/ring.h"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace dect2 {

struct WhartTelemetry;   // whart_tel.h

class WhartReceiver {
public:
    WhartReceiver();
    ~WhartReceiver();

    void configure(double inputRateHz);
    // The radio's centre frequency in Hz: which channels lie inside the capture. 0 (unknown, a file): one channel at the centre of the capture.
    void setCenterHz(double hz);
    // Channels to decode when the window holds more than the user wants (bit k: channel 11 + k); default all of them
    void setChannelMask(uint32_t mask);
    bool ready() const;
    void reset();                         // the demodulators only: the tables stay
    void clearResults();
    void feed(const cf32* x, size_t n);
    bool telemetry(WhartTelemetry& out, uint64_t lastSeq);
    std::string saveResults() const;                     // for the results file (results_io.h)
    bool loadResults(const std::string& blob);           // false: not this build's format, nothing changes

private:
    struct Impl;
    std::unique_ptr<Impl> p_;
};

ModeTuning whartTuning();   // engine standard 909, 2.4 GHz channels 11 - 26, a wide window

} // namespace dect2

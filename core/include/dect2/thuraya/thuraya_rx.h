// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Thuraya (GMR-1) satellite phone downlink receiver, 1525 - 1559 MHz. Receive only.
//
// One wide capture holds many 31.25 kHz carriers. An FFT channeliser (overlap-save) cuts out every active carrier; each runs at
// 4 samples a symbol (93.6 kHz) through a root raised cosine filter. A carrier with the FCCH chirp is a spot beam's broadcast carrier:
// the chirp gives the frame timing and the frequency error, then the BCCH system information (network, satellite and beam positions,
// neighbour beams, carrier lists, timers), the paging and access grant channel (paging counts, channel assignments) and the cell
// broadcast are decoded. The other carriers are scanned slot by slot for traffic bursts (voice, data, keep-alive) and their signalling
// (FACCH, SDCCH), which is shown when it was sent in the clear (CRC passes) and counted as ciphered otherwise.
//
// Never decoded: voice, short messages, identities (see gmr1_l3.h). No cipher is attacked.
//
// Written to the engine's contract: configure() once the sample rate is known, feed() from the analysis thread, telemetry() and the setters
// from the interface thread.
#pragma once
#include "thuraya_tel.h"
#include "dect2/engine/mode_tuning.h"
#include "dect2/common/ring.h"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace dect2 {

class ThurayaReceiver {
public:
    ThurayaReceiver();
    ~ThurayaReceiver();
    void configure(double inputRateHz);
    void setSignalOffset(double hz);       // where the dial frequency sits relative to 0 Hz of the input
    void setDialFreqHz(double hz);           // the frequency tuned (0: unknown; carrier numbers are then not known)
    void setWallClock(bool on);
    void setMaxCarriers(int n);            // carriers demodulated at once (default 24)
    bool ready() const;
    void reset();
    void feed(const cf32* x, size_t n);
    bool telemetry(ThurayaTelemetry& out, uint64_t lastSeq);
    void clearResults();
    std::string saveResults() const;                     // for the results file (results_io.h): events, cell broadcast texts, counts
    bool loadResults(const std::string& blob);           // false: not this build's format, nothing changes
    void setLogCallback(std::function<void(const std::string&)> cb);
private:
    struct Impl;
    std::unique_ptr<Impl> p_;
};

ModeTuning thurayaTuning();

} // namespace dect2

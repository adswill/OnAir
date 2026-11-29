// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// PilotAware P3i receiver: 869.525 MHz, 2-FSK 38.4 kbit/s. Receive only. Packet facts: p3i_proto.h.
// Engine contract: configure() once the rate is known, feed() from the analysis thread (never blocks), telemetry() and setters from the interface thread.
#pragma once
#include "dect2/engine/mode_tuning.h"
#include "dect2/common/ring.h"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace dect2 {

struct P3iTelemetry;   // p3i_tel.h

class P3iReceiver {
public:
    P3iReceiver();
    ~P3iReceiver();
    void configure(double inputRateHz);
    void setSignalOffset(double hz);                      // the signal is this far above the radio's centre
    void setReference(double latDeg, double lonDeg);      // the receiver's position: distance and bearing
    void clearReference();
    void setExpiry(double seconds);                       // an aircraft silent this long leaves the table (default 120)
    bool ready() const;
    void reset();
    void feed(const cf32* x, size_t n);
    bool telemetry(P3iTelemetry& out, uint64_t lastSeq);
    void clearResults();
    std::string saveResults() const;                     // for the results file (results_io.h)
    bool loadResults(const std::string& blob);           // false: not this build's format, nothing changes
    void setLogCallback(std::function<void(const std::string&)> cb);
private:
    struct Impl;
    std::unique_ptr<Impl> p_;
};

ModeTuning p3iTuning();

} // namespace dect2

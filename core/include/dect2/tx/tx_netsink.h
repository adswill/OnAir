// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Two more places a transmission can go instead of a radio (no radio is opened or claimed, no radio-only prompt applies):
//  - the network: the IQ as OnAir IQ-stream packets (docs/IQ-STREAM.md) over UDP or TCP, with the sample rate and the centre frequency in every packet,
//    so a receiver of OnAir that has the source "OnAir TX (UDP)" or "OnAir TX (TCP)" tunes and decodes it as if it were a radio. UDP sends to host:port;
//    TCP serves on host:port (127.0.0.1 this computer only, 0.0.0.0 every network interface) and the receiver connects.
//  - a sound card: the signal as stereo audio (left = I, right = Q) or as a mono real signal, for a cable into another radio or a virtual audio cable.
// Both write at the pace of the signal's own sample rate, so the generator is not run ahead of the listener.
#pragma once
#include "dect2/source/source.h"
#include <atomic>
#include <memory>
#include <string>

namespace dect2 {

struct TxSinkCounters {   // what the panel shows while the session owns the sink
    std::atomic<uint64_t> samples{0};
    std::atomic<int> clients{0};     // TCP: receivers connected
    std::atomic<double> rateHz{0};
    double seconds() const { const double r = rateHz.load(); return r > 0 ? (double)samples.load() / r : 0.0; }
};

struct TxNetConfig {
    bool udp = true;
    std::string host = "127.0.0.1";   // UDP: where to send. TCP: the address to serve on
    int port = 7355;
    std::string modeId;               // for the log of the receiving side
    std::shared_ptr<TxSinkCounters> counters;
};
std::unique_ptr<TxSink> makeNetTxSink(const TxNetConfig& c);

struct TxAudioConfig {
    std::string device;               // an output device by name (AudioOut::devices()); "" = the system default
    bool mono = false;                // false: left = I, right = Q. true: the real part on both channels
    float level = 0.7f;               // times the samples (1 = full scale)
    std::shared_ptr<TxSinkCounters> counters;
};
std::unique_ptr<TxSink> makeAudioTxSink(const TxAudioConfig& c);

} // namespace dect2

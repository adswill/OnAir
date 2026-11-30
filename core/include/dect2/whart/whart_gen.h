// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
// WirelessHART test signal: 802.15.4 O-QPSK frames (the PHY of zigbee_gen.h) on several of channels 11 - 26 in one wide capture, sent in 10 ms
// time slots that hop from channel to channel, over complex white noise. Nothing is transmitted: the samples only exist in memory or in a file.
//
// A schedule of frames, one per slot (every slotsPerFrame slots): frame i is sent at slot i, 2.12 ms into the slot, on its own channel;
// the schedule repeats. Every frame has its own carrier offset on top of the capture's, and the chip clock is off by clockPpm.
// SynthConfig (makeWhartSynth): snrDb (carrier to noise in 2 MHz), cfoHz; the radio sits at 2440 MHz.
#pragma once
#include "dect2/engine/mode_synth.h"
#include <cstdint>
#include <memory>
#include <vector>

namespace dect2 {

struct WhartGenFrame {
    std::vector<uint8_t> psdu;   // the DLPDU with its FCS (whart::build)
    int channel = 15;            // 11 - 26
    double cfoHz = 0;            // this device's own carrier offset
    double ampScale = 1;
    bool badFcs = false;         // tests: the last symbol of the PSDU sent as another one
    int slotsPerFrame = 1;       // slots before the next frame of the schedule
};
struct WhartGenConfig {
    double rate = 20e6;
    double centerHz = 2440e6;    // the radio's centre: sets where every channel lies in the capture
    double snrDb = 30;           // carrier to noise in 2 MHz; >= 99: no noise
    double cfoHz = 0;
    double clockPpm = 0;
    double amp = 0.3;
    double slotSec = 0.010;
    double txOffsetSec = 0.00212;
    double leadSec = 0.0005;
    bool loop = true;
    uint32_t seed = 1;
    std::vector<WhartGenFrame> frames;
};
class WhartGenerator {
public:
    explicit WhartGenerator(const WhartGenConfig& c);
    ~WhartGenerator();
    void generate(cf32* out, size_t n);
    static double noiseSigma(const WhartGenConfig& c);
private:
    struct Impl;
    std::unique_ptr<Impl> p_;
};

// The channel a hopping network uses in slot asn: the 15 channels 11 - 25, a fixed permutation (test signal only)
int whartHopChannel(uint64_t asn, int offset = 0);
// A manager and a gateway advertising, devices joining and reporting on several channels: broadcast advertisements, keep-alives, ACKs, data of every
// priority with 2-byte and 8-byte addresses, graph and source routes, a second network, frames under the join key. Network ID 0x1A62 and 0x2B3C.
std::vector<WhartGenFrame> whartTestSchedule(int firstChannel = 11, int lastChannel = 25);
std::unique_ptr<ModeSynth> makeWhartSynth(const SynthConfig& cfg, double sampleRate);

} // namespace dect2

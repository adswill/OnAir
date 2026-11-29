// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Shared by the LR-FHSS tests: LoRaWAN frames, a noisy capture of one or several transmitters, and the receiver run over it.
#pragma once
#include "dect2/lorawan/lorawan_plan.h"
#include "dect2/lrfhss/lrfhss.h"
#include "dect2/lrfhss/lrfhss_rx.h"
#include <cmath>
#include <complex>
#include <random>
#include <vector>

namespace lt {
using namespace dect2;

inline std::vector<uint8_t> frame(int frmLen, uint32_t addr, uint16_t fcnt, int port, unsigned seed) {
    lorawan::Build b;
    b.mtype = 2; b.devAddr = addr; b.fcnt = fcnt; b.fport = frmLen > 0 ? port : -1;
    std::mt19937 g(seed);
    for (int i = 0; i < frmLen; i++) b.frm.push_back((uint8_t)(g() & 0xFF));
    b.mic = g();
    return lorawan::build(b);
}

struct Tx {
    lrfhss::Params p;
    std::vector<uint8_t> phy;
    double startSec = 0.3, cfoHz = 0, ppm = 0;
    float amp = 0.2f;
};

struct Result { std::vector<LrfhssPacketRow> rows; uint64_t ok = 0, bad = 0; };

// snrDb: tone power over the noise in 488 Hz (one symbol rate) for amplitude 0.2
inline Result run(double fs, const std::vector<Tx>& txs, double snrDb, unsigned seed, double rxOffsetHz = 0, double tailSec = 0.9) {
    double end = 0;
    for (const Tx& t : txs) end = std::max(end, t.startSec + lrfhss::packetSeconds(t.p, (int)t.phy.size()));
    const size_t n = (size_t)((end + tailSec) * fs);
    std::vector<std::complex<float>> buf(n, std::complex<float>(0, 0));
    std::mt19937 rng(seed);
    std::normal_distribution<float> nd(0.f, 1.f);
    const double amp = 0.2;
    const double sigma2 = amp * amp * fs / (lrfhss::kSymRate * std::pow(10.0, snrDb / 10.0));
    const float sc = (float)std::sqrt(sigma2 / 2.0);
    for (auto& v : buf) v = std::complex<float>(sc * nd(rng), sc * nd(rng));
    for (const Tx& t : txs) lrfhss::addPacket(buf, fs, t.startSec * fs, t.p, t.phy, t.cfoHz, t.amp, t.ppm);
    LrfhssReceiver rx;
    rx.configure(fs);
    rx.setSignalOffset(rxOffsetHz);
    const size_t chunk = 16384;
    for (size_t i = 0; i < n; i += chunk) rx.feed(buf.data() + i, std::min(chunk, n - i));
    Result r;
    LrfhssTelemetry tel;
    if (rx.telemetry(tel, 0)) { r.rows = tel.packets; r.ok = tel.blocksOk; r.bad = tel.blocksBad; }
    return r;
}

inline bool has(const Result& r, const std::vector<uint8_t>& phy) {
    const std::string h = lorawan::hex(phy.data(), phy.size());
    for (const auto& row : r.rows) if (row.hex == h) return true;
    return false;
}
inline int count(const Result& r, const std::vector<uint8_t>& phy) {
    const std::string h = lorawan::hex(phy.data(), phy.size());
    int c = 0;
    for (const auto& row : r.rows) if (row.hex == h) c++;
    return c;
}

} // namespace lt

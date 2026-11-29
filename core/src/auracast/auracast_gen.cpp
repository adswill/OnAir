// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/auracast/auracast_gen.h"
#include "dect2/ble/ble_proto.h"
#include "dect2/dsp/gen_util.h"
#include "dect2/common/mathconst.h"
#include <algorithm>
#include <cmath>

namespace dect2 {
namespace auracast {

Base defaultBase() {
    Base b;
    b.presentationDelayUs = 40000;
    BaseSubgroup s;
    s.numBis = 2; s.codingFormat = 0x06; s.samplingHz = 48000; s.frameMs = 10; s.octets = 100; s.framesPerSdu = 1;
    s.programInfo = "Gate 12 announcements"; s.language = "eng"; s.streamingContexts = 0x0004;
    s.bisIndex = {1, 2}; s.bisChanAlloc = {1, 2};
    b.subgroups.push_back(s);
    return b;
}

std::vector<uint8_t> airBits(const std::vector<uint8_t>& pdu, uint32_t aa, uint32_t crcInit, int channel) {
    std::vector<uint8_t> air = pdu;
    const uint32_t c = ble::crc24(pdu.data(), pdu.size(), crcInit);
    air.push_back((uint8_t)c); air.push_back((uint8_t)(c >> 8)); air.push_back((uint8_t)(c >> 16));
    ble::whiten(air.data(), air.size(), channel);
    std::vector<uint8_t> bits;
    const uint8_t pre = (aa & 1) ? 0x55 : 0xAA;
    for (int i = 0; i < 8; i++) bits.push_back(pre >> i & 1);
    for (int i = 0; i < 32; i++) bits.push_back(aa >> i & 1);
    for (uint8_t v : air) for (int i = 0; i < 8; i++) bits.push_back(v >> i & 1);
    return bits;
}

namespace {
SyncInfo syncOf(const GenConfig& c) {
    SyncInfo s;
    s.offsetUnits = 100; s.us300 = true; s.intervalUnits = (int)std::lround(c.intervalSec / 1.25e-3);
    for (int i = 0; i < 4; i++) s.chMap[i] = 0xFF;
    s.chMap[4] = 0x1F; s.sca = 2; s.aa = c.syncAa; s.crcInit = c.syncCrcInit; s.eventCounter = 7;
    return s;
}
}

std::vector<uint8_t> makeAuxAdv(const GenConfig& c) {
    ExtPdu e;
    e.advMode = 0; e.hasAdvA = true;
    std::copy(c.advA, c.advA + 6, e.advA);
    e.sid = c.sid; e.did = c.did;
    e.hasSync = true; e.sync = syncOf(c);
    e.txPower = 0;
    e.data = adAnnouncement(c.broadcastId, c.publicAnn, c.features, c.name);
    return buildExt(e);
}
std::vector<uint8_t> makeAuxSync(const GenConfig& c) {
    ExtPdu e;
    e.advMode = 0;
    e.txPower = 0;
    std::vector<uint8_t> big = c.bigInfo;
    if (big.empty()) { big.resize(kBigInfoPlain); for (size_t i = 0; i < big.size(); i++) big[i] = (uint8_t)(i * 7 + 3); }
    e.acad = adStruct(kAdBigInfo, big);
    e.data = adBase(c.base.subgroups.empty() ? defaultBase() : c.base);
    return buildExt(e);
}

namespace {
void burst(std::vector<cf32>& out, size_t start, const std::vector<uint8_t>& bits, double rate, double offHz, double ppm, double amp) {
    using dect2::math::kPi;
    constexpr int kSpan = 6, kRes = 512;
    static const std::vector<double> pulse = [] {
        std::vector<double> t(kSpan * kRes + 2);
        for (size_t j = 0; j < t.size(); j++) t[j] = genutil::gfskPulse((double)j / kRes - kSpan / 2.0, 0.5);
        return t;
    }();
    auto g = [&](double tau) {
        const double x = (tau + kSpan / 2.0) * kRes;
        const size_t j = (size_t)x;
        if (j + 1 >= pulse.size()) return 0.0;
        return pulse[j] + (pulse[j + 1] - pulse[j]) * (x - (double)j);
    };
    const int nb = (int)bits.size();
    const double pad = 3, bps = 1e6 * (1 + ppm * 1e-6) / rate;
    const size_t ns = (size_t)std::ceil((nb + 2 * pad) / bps);
    double ph = 0;
    for (size_t i = 0; i < ns && start + i < out.size(); i++) {
        const double u = i * bps - pad;
        double f = 0;
        const int k0 = (int)std::floor(u);
        for (int k = k0 - 2; k <= k0 + 2; k++) if (k >= 0 && k < nb) f += (bits[(size_t)k] ? 1.0 : -1.0) * g(u - k - 0.5);
        ph += 2 * kPi * (f * 250e3 + offHz) / rate;
        ph = std::remainder(ph, 2 * kPi);
        const double edge = std::min(u + pad, nb + pad - u) / 2;
        const double a = edge >= 1 ? amp : edge <= 0 ? 0.0 : amp * (0.5 - 0.5 * std::cos(kPi * edge));
        out[start + i] += cf32((float)(a * std::cos(ph)), (float)(a * std::sin(ph)));
    }
}
}

std::vector<cf32> makeCapture(const GenConfig& c) {
    std::vector<cf32> out((size_t)std::llround(c.seconds * c.rate), cf32(0, 0));
    const auto advBits = airBits(makeAuxAdv(c), ble::kAdvAccess, ble::kAdvCrcInit, c.advChannel);
    const auto syncBits = airBits(makeAuxSync(c), c.syncAa, c.syncCrcInit, c.syncChannel);
    const double offA = ble::channelMhz(c.advChannel) * 1e6 - c.centerHz + c.cfoHz;
    const double offS = ble::channelMhz(c.syncChannel) * 1e6 - c.centerHz + c.cfoHz;
    for (double t = 0.002; t < c.seconds - 0.012; t += c.intervalSec) {
        burst(out, (size_t)(t * c.rate), advBits, c.rate, offA, c.clockPpm, c.amp);
        burst(out, (size_t)((t + 0.006) * c.rate), syncBits, c.rate, offS, c.clockPpm, c.amp);
    }
    if (c.snrDb < 99) {
        const double nb = c.amp * c.amp / std::pow(10.0, c.snrDb / 10);
        genutil::NoiseSource ns(c.seed);
        ns.add(out.data(), out.size(), (float)std::sqrt(nb * c.rate / 1e6 / 2));
    }
    return out;
}

} // namespace auracast
} // namespace dect2

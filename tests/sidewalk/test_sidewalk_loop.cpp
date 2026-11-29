// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Amazon Sidewalk FSK: CRC / whitening / header round trips, hopping sequence, and GFSK loopback with carrier offset, off-centre channels,
// clock error, the alternative whitening seed and FCS conventions, and a noise sweep (the 90 % decode SNR is printed).
#include "dect2/sidewalk/sidewalk.h"
#include <algorithm>
#include <cmath>
#include <random>
using namespace dect2::sidewalk;
#include "../common/test_util.h"
using cf = std::complex<float>;

static std::vector<cf> addNoise(std::vector<cf> v, double snrDb, double fs, unsigned seed) {
    std::mt19937 r(seed); std::normal_distribution<float> g(0.f, 1.f);
    const double s = std::sqrt(1.0 / std::pow(10.0, snrDb / 10.0) * (fs / 200000.0) / 2.0);
    for (auto& x : v) x += cf(g(r), g(r)) * (float)s;
    return v;
}
static std::vector<cf> pad(const std::vector<cf>& a, size_t n) { std::vector<cf> o(n, cf(0, 0)); o.insert(o.end(), a.begin(), a.end()); o.insert(o.end(), n, cf(0, 0)); return o; }
static std::vector<cf> resample(const std::vector<cf>& a, double ratio) {
    std::vector<cf> o; for (double p = 0; p + 1 < (double)a.size(); p += ratio) { size_t k = (size_t)p; float f = (float)(p - k); o.push_back(a[k] * (1 - f) + a[k + 1] * f); } return o;
}
static bool got(const std::vector<Rx>& r, const std::vector<uint8_t>& psdu) { for (auto& x : r) if (x.phy.psdu == psdu) return true; return false; }

int main() {
    // known values
    const uint8_t chk[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    CHECK(crc16(chk, 9, 0) == 0x2189, "802.15.4 FCS check value %04x", crc16(chk, 9, 0));
    CHECK(crc16(chk, 9, 1) == 0x29B1, "CCITT-FALSE check value %04x", crc16(chk, 9, 1));
    std::vector<uint8_t> w{1, 2, 3, 4, 5}; auto w0 = w; whiten(w, 0x1FF); CHECK(w != w0, "whitening changes data"); whiten(w, 0x1FF); CHECK(w == w0, "whitening is its own inverse");
    // headers
    const auto bc = buildBeacon(0x1122334455ull, 0x0A0B0C0D0Eull, 0xDEADBEEF, 4321);
    MacInfo mb = parseMac(bc);
    CHECK(mb.ok && mb.isBeacon && mb.gwId == 0x1122334455ull && mb.panId == 0x0A0B0C0D0Eull && mb.hopSeed == 0xDEADBEEF && mb.hopSeq == 4321, "beacon fields");
    const auto dm = buildMessage(kData, 0x0112233445ull, 0, 700, std::vector<uint8_t>(30, 1));
    MacInfo md = parseMac(dm);
    CHECK(md.ok && md.type == kData && md.src == 0x0112233445ull && md.srcFmt == 1 && md.dstFmt == 1 && md.seqNum == 700 && md.payloadLen == 30 && md.ackReq, "data frame fields");
    MacInfo ma = parseMac(buildMessage(kAck, 0x31, 0x42, 5, {}, false));
    CHECK(ma.ok && ma.type == kAck && ma.src == 0x31 && ma.dst == 0x42 && ma.seqNum == 5 && ma.payloadLen == 0, "ack fields");
    CHECK(!parseMac({0x00, 0x00, 0x00}).ok, "wrong protocol version rejected");
    // hopping
    for (int n : {69, 64, 31}) { auto s = shuffledChannels(0xCAFEF00D, 3, n); auto t = s; std::sort(t.begin(), t.end()); bool perm = true; for (int i = 0; i < n; i++) perm &= t[i] == i; CHECK(perm, "shuffled list is a permutation (%d)", n); }
    CHECK(shuffledChannels(0, 0, 69) == shuffledChannels(0, 0, 69) && shuffledChannels(1, 0, 69) != shuffledChannels(2, 0, 69), "hop list is seed dependent");
    CHECK(beaconChannel(7, 69 * 2 + 5, 69) == shuffledChannels(7, 2, 69)[5], "beacon channel indexing");

    const std::vector<uint8_t> psdu = buildMessage(kData, 0x0112233445ull, 0, 9, std::vector<uint8_t>(60, 0x3C));
    PhyFrame f; f.psdu = psdu;
    const auto frame = encodePhy(f);
    // clean loopback at several rates and carrier offsets
    for (double fs : {200000.0, 400000.0, 1000000.0})
        for (double cfo : {0.0, 3000.0, -8000.0, 12000.0, -15000.0}) {
            auto r = demodulate(pad(modulate(frame, fs, cfo), 3000), fs);
            CHECK(got(r, psdu) && r.size() == 1, "fs %.0f cfo %.0f: decoded %zu", fs, cfo, r.size());
            if (!r.empty()) CHECK(std::fabs(r[0].cfoHz - cfo) < 2500, "fs %.0f cfo %.0f: estimate %.0f", fs, cfo, r[0].cfoHz);
        }
    // wide capture, off-centre channels at 2 Msps: every channel of the grid inside +-0.9 MHz
    {
        const double fs = 2000000.0; int ok = 0, tot = 0;
        for (int k = -4; k <= 4; k++) {
            PhyFrame g; g.psdu = buildBeacon(0x55, 0x66, 1, (uint16_t)(100 + k));
            auto iq = pad(modulate(encodePhy(g), fs, k * 200000.0 + 4000.0), 20000);
            auto ch = channelize(iq, fs, k * 200000.0, 200000.0);
            auto r = demodulate(ch, 200000.0); tot++; if (got(r, g.psdu)) ok++;
        }
        CHECK(ok == tot, "off-centre channels decoded %d of %d", ok, tot);
    }
    // clock error
    for (double ppm : {0.0, 40.0, -40.0, 500.0, -500.0}) {
        auto r = demodulate(resample(pad(modulate(frame, 400000.0, 2000.0), 3000), 1.0 + ppm * 1e-6), 400000.0);
        CHECK(got(r, psdu), "clock error %.0f ppm", ppm);
    }
    // other conventions, no whitening, short and long frames
    { PhyFrame g = f; g.seed = 0x00F; auto r = demodulate(pad(modulate(encodePhy(g), 400000.0, 0), 3000), 400000.0); CHECK(got(r, psdu) && r[0].seed == 0x00F, "whitening seed 0x00F"); }
    for (int v = 0; v < kCrcVariants; v++) { PhyFrame g = f; g.crcVariant = v; auto r = demodulate(pad(modulate(encodePhy(g), 400000.0, 0), 3000), 400000.0); CHECK(got(r, psdu) && r[0].crcVariant == v, "FCS variant %d", v); }
    { PhyFrame g = f; g.whitened = false; auto r = demodulate(pad(modulate(encodePhy(g), 400000.0, 0), 3000), 400000.0); CHECK(got(r, psdu), "no whitening"); }
    for (size_t len : {(size_t)4, (size_t)30, kMaxPsdu - 2}) { PhyFrame g; g.psdu = buildMessage(kData, 1, 2, 3, std::vector<uint8_t>(len > 12 ? len - 10 : 0, 0x77)); if (g.psdu.size() > kMaxPsdu - 2) g.psdu.resize(kMaxPsdu - 2); auto r = demodulate(pad(modulate(encodePhy(g), 400000.0, 0), 3000), 400000.0); CHECK(got(r, g.psdu), "length %zu", g.psdu.size()); }
    // noise sweep: SNR (in the 200 kHz channel) where 90 % of 20 frames decode
    double thr = 99; int okAt15 = 0;
    for (double snr = 20; snr >= 0; snr -= 1) {
        int ok = 0;
        for (int t = 0; t < 20; t++) { auto r = demodulate(addNoise(pad(modulate(frame, 200000.0, (t % 5 - 2) * 3000.0), 3000), snr, 200000.0, 100 + t), 200000.0); if (got(r, psdu)) ok++; }
        if (snr == 15) okAt15 = ok;
        if (ok >= 18) thr = snr;
    }
    printf("Sidewalk: 90%% decode at %.0f dB SNR in 200 kHz\n", thr);
    CHECK(okAt15 >= 19, "15 dB: %d of 20", okAt15);
    CHECK(thr <= 14, "threshold %.0f dB", thr);
    // false alarms: noise only
    { auto r = demodulate(addNoise(std::vector<cf>(400000, cf(0, 0)), 0, 200000.0, 5), 200000.0); CHECK(r.empty(), "noise only gave %zu frames", r.size()); }
    return testSummary("sidewalk_loop");
}

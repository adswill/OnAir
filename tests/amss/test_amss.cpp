// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// AMSS decoder test: an AM carrier phase modulated by the AMSS waveform (ETSI TS 102 386, clause 7) carries a service
// identifier and a label. At 30 dB SNR the decoder must output both; on a plain AM carrier it must output nothing.

#include "dect2/amss/amss.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

using namespace dect2::amss;

namespace {

constexpr double kRate = 12000.0;                 // the decoder's input rate: 256 samples per data bit
constexpr double kTb = 1.0 / kBitRate;            // data bit period
constexpr double kPi = 3.14159265358979323846;
constexpr uint32_t kService = 0x5A3C1E;
const std::string kLabel = "OnAir AMSS";
constexpr int kLeadBits = 120;                    // random data before the first group, lets the carrier lock
constexpr int kGroups = 12;                       // 4 segments: the label is complete after 4 groups

// The data entity group: one entity of type 1 (the label), padded to 4 segments, CRC-16 in the last two bytes.
std::vector<uint8_t> entityGroup(const std::string& label) {
    std::vector<uint8_t> d;
    d.push_back((uint8_t)(label.size() << 1));
    d.push_back((uint8_t)(1 << 4));
    for (char c : label) d.push_back((uint8_t)c);
    while (d.size() < 14) d.push_back(0);
    const uint16_t crc = (uint16_t)(crc16Sdc(d.data(), d.size()) ^ 0xFFFF);
    d.push_back((uint8_t)(crc >> 8));
    d.push_back((uint8_t)(crc & 0xFF));
    return d;
}

void appendBits(std::vector<int>& bits, uint64_t block) {
    for (int i = 46; i >= 0; i--) bits.push_back((int)((block >> i) & 1));
}

// Data bits: lead-in, then kGroups groups of block 1 (service) and block 2 (one 32-bit segment of the entity group).
std::vector<int> dataBits() {
    std::mt19937 rng(1234);
    std::vector<int> bits;
    for (int i = 0; i < kLeadBits; i++) bits.push_back((int)(rng() & 1));
    const std::vector<uint8_t> ent = entityGroup(kLabel);
    for (int g = 0; g < kGroups; g++) {
        const uint64_t p1 = ((uint64_t)0 << 35) | ((uint64_t)0 << 32) | ((uint64_t)3 << 28) | ((uint64_t)1 << 24) | kService;
        appendBits(bits, blockEncode(p1, kOffsetBlock1));
        const int addr = g % 4;
        uint64_t seg = 0;
        for (int i = 0; i < 4; i++) seg = (seg << 8) | ent[(size_t)(4 * addr + i)];
        const uint64_t p2 = ((uint64_t)addr << 32) | seg;
        appendBits(bits, blockEncode(p2, kOffsetBlock2));
    }
    return bits;
}

// Complex baseband of the carrier: exp(j theta(t)), theta the AMSS phase waveform (impulse pair per bit, shaped by H_T)
// peaking at +-20 degrees. Noise is added for the given SNR in dB; with phaseMod false the carrier has no modulation.
std::vector<std::complex<float>> carrier(const std::vector<int>& bits, bool phaseMod, double snrDb) {
    const size_t n = (size_t)((double)bits.size() * kTb * kRate) + 4 * 256;
    std::vector<double> theta(n, 0.0);
    if (phaseMod) {
        const int span = 6;                        // bits either side of the sample, the impulse response is truncated
        for (size_t i = 0; i < n; i++) {
            const double t = (double)i / kRate;
            const long k0 = (long)std::floor(t / kTb);
            double acc = 0;
            for (long k = k0 - span; k <= k0 + span; k++) {
                if (k < 0 || k >= (long)bits.size()) continue;
                const double s = bits[(size_t)k] ? 1.0 : -1.0;
                const double tk = t - (double)k * kTb;
                acc += s * (shapingImpulse(tk) - shapingImpulse(tk - kTb / 2));
            }
            theta[i] = acc;
        }
        double peak = 0;
        for (double v : theta) peak = std::fmax(peak, std::fabs(v));
        const double scale = (20.0 * kPi / 180.0) / (peak > 0 ? peak : 1.0);
        for (double& v : theta) v *= scale;
    }
    std::mt19937 rng(777);
    std::normal_distribution<double> gauss(0.0, 1.0);
    const double sigma = std::sqrt(0.5 * std::pow(10.0, -snrDb / 10.0));
    std::vector<std::complex<float>> x(n);
    for (size_t i = 0; i < n; i++) {
        const std::complex<double> z = std::polar(1.0, theta[i]) + std::complex<double>(sigma * gauss(rng), sigma * gauss(rng));
        x[i] = {(float)z.real(), (float)z.imag()};
    }
    return x;
}

AmssStatus decode(const std::vector<std::complex<float>>& x) {
    AmssDecoder dec;
    dec.reset(kRate);
    const size_t chunk = 1000;
    for (size_t i = 0; i < x.size(); i += chunk) dec.feed(x.data() + i, std::min(chunk, x.size() - i));
    return dec.status();
}

int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) failures++;
}

// TEMP DIAGNOSTICS (AMSS-3): removed before the final push
void diagnose(const std::vector<int>& bits, double snr) {
    const auto x = carrier(bits, true, snr);
    AmssDecoder dec;
    dec.reset(kRate);
    const size_t chunk = 1000;
    for (size_t i = 0; i < x.size(); i += chunk) dec.feed(x.data() + i, std::min(chunk, x.size() - i));
    const AmssStatus st = dec.status();
    std::printf("DIAG snr=%.0f locked=%d sid=%06X label='%s' groups=%llu\n", snr, (int)st.locked, st.serviceId,
                st.label.c_str(), (unsigned long long)st.groupsOk);
    const auto ideal = carrier(bits, true, 200.0);
    std::vector<double> th;
    for (size_t m = 0; 4 * m + 2 < ideal.size(); m++) th.push_back(std::arg(std::complex<double>(ideal[4 * m + 2])));
    const std::vector<float>& ph = dec.dbgPhi;
    double bestC = 0, bestSxy = 0, bestSxx = 0, bestSyy = 0;
    int bestL = 0;
    for (int L = -300; L <= 300; L++) {
        double sxy = 0, sxx = 0, syy = 0;
        for (size_t m = 0; m < ph.size(); m++) {
            const long j = (long)m - L;
            if (j < 0 || j >= (long)th.size()) continue;
            sxy += (double)ph[m] * th[(size_t)j];
            sxx += (double)ph[m] * (double)ph[m];
            syy += th[(size_t)j] * th[(size_t)j];
        }
        const double c = sxy / std::sqrt(sxx * syy + 1e-30);
        if (std::fabs(c) > std::fabs(bestC)) { bestC = c; bestL = L; bestSxy = sxy; bestSxx = sxx; bestSyy = syy; }
    }
    std::printf("DIAG phase: n3k=%zu rmsPll=%.4f rmsIdeal=%.4f bestLag=%d corr=%.3f slope=%.3f\n", ph.size(),
                std::sqrt(bestSxx / (double)ph.size()), std::sqrt(bestSyy / (double)th.size()), bestL, bestC,
                bestSxy / (bestSyy + 1e-30));
    const std::vector<uint8_t>& db = dec.dbgBits;
    std::printf("DIAG decisions=%zu genBits=%zu\n", db.size(), bits.size());
    std::string a, b;
    for (size_t j = 0; j < 48 && j < db.size(); j++) a += db[j] ? '1' : '0';
    for (size_t j = 100; j < 148 && j < bits.size(); j++) b += bits[j] ? '1' : '0';
    std::printf("DIAG dec[0..47]=%s\nDIAG gen[100..147]=%s\n", a.c_str(), b.c_str());
    double bestRate = 2.0;
    int bestS = 0, bestInv = 0;
    size_t bestHd = 0, bestCnt = 0;
    for (int s = -60; s <= 200; s++) {
        for (int inv = 0; inv < 2; inv++) {
            size_t hd = 0, cnt = 0;
            for (size_t j = 0; j < db.size() && j < 400; j++) {
                const long g = (long)j + s;
                if (g < 0 || g >= (long)bits.size()) continue;
                cnt++;
                hd += ((bits[(size_t)g] ^ inv) != (int)db[j]);
            }
            if (cnt > 100 && (double)hd / (double)cnt < bestRate) {
                bestRate = (double)hd / (double)cnt;
                bestS = s; bestInv = inv; bestHd = hd; bestCnt = cnt;
            }
        }
    }
    std::printf("DIAG best bit alignment: shift=%d inverted=%d hd=%zu of %zu\n", bestS, bestInv, bestHd, bestCnt);
    int w1 = 0, w2 = 0, w1i = 0, w2i = 0;
    for (size_t p = 46; p < db.size(); p++) {
        uint64_t w = 0;
        for (size_t k = p - 46; k <= p; k++) w = (w << 1) | db[k];
        const uint64_t wi = (~w) & ((1ULL << 47) - 1);
        w1 += blockValid(w, kOffsetBlock1) ? 1 : 0;
        w2 += blockValid(w, kOffsetBlock2) ? 1 : 0;
        w1i += blockValid(wi, kOffsetBlock1) ? 1 : 0;
        w2i += blockValid(wi, kOffsetBlock2) ? 1 : 0;
    }
    std::printf("DIAG windows valid: block1=%d block2=%d inverted block1=%d block2=%d\n", w1, w2, w1i, w2i);
    int hist[64] = {0};
    for (int r : dec.dbgPhase) if (r >= 0 && r < 64) hist[r]++;
    int mode = 0;
    for (int r = 1; r < 64; r++) if (hist[r] > hist[mode]) mode = r;
    std::printf("DIAG bit phase mode=%d count=%d of %zu\n", mode, hist[mode], dec.dbgPhase.size());
}

} // namespace

int main() {
    // the block code on its own: a block built with an offset word checks with it, and one bit error is corrected
    const uint64_t b = blockEncode(0x123456789ULL, kOffsetBlock1);
    check(blockValid(b, kOffsetBlock1) && !blockValid(b, kOffsetBlock2), "block code: a built block checks with its offset word only");
    uint64_t e = b ^ (1ULL << 20);
    check(blockCorrect(e, kOffsetBlock1) && e == b, "block code: a single bit error is corrected");

    const std::vector<int> bits = dataBits();
    diagnose(bits, 200.0);
    diagnose(bits, 30.0);
    const AmssStatus on = decode(carrier(bits, true, 30.0));
    check(on.locked, "AMSS at 30 dB SNR: the block and group sync is found");
    check(on.serviceId == kService, "AMSS at 30 dB SNR: the service identifier is output");
    check(on.label == kLabel, "AMSS at 30 dB SNR: the label is output");

    const AmssStatus off = decode(carrier(bits, false, 30.0));
    check(!off.locked && off.serviceId == 0 && off.label.empty(), "plain AM carrier: no service identifier and no label");

    std::printf("%d failure(s)\n", failures);
    return failures == 0 ? 0 : 1;
}

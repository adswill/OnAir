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

} // namespace

int main() {
    // the block code on its own: a block built with an offset word checks with it, and one bit error is corrected
    const uint64_t b = blockEncode(0x123456789ULL, kOffsetBlock1);
    check(blockValid(b, kOffsetBlock1) && !blockValid(b, kOffsetBlock2), "block code: a built block checks with its offset word only");
    uint64_t e = b ^ (1ULL << 20);
    check(blockCorrect(e, kOffsetBlock1) && e == b, "block code: a single bit error is corrected");

    const std::vector<int> bits = dataBits();
    const AmssStatus on = decode(carrier(bits, true, 30.0));
    check(on.locked, "AMSS at 30 dB SNR: the block and group sync is found");
    check(on.serviceId == kService, "AMSS at 30 dB SNR: the service identifier is output");
    check(on.label == kLabel, "AMSS at 30 dB SNR: the label is output");

    const AmssStatus off = decode(carrier(bits, false, 30.0));
    check(!off.locked && off.serviceId == 0 && off.label.empty(), "plain AM carrier: no service identifier and no label");

    std::printf("%d failure(s)\n", failures);
    return failures == 0 ? 0 : 1;
}

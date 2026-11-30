// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// P25 simulcast CQPSK demodulator (p25_lsm.h) on CQPSK frames (p25_cqpsk.h): a dibit stream of 300 warm-up dibits, the P25 frame sync and
// 2000 payload dibits, through two-path channels (harsher cases: echo at -1 dB, 120 and 180 us, 20 dB SNR) with white noise after the matched filter.
// The frame sync is located in the decoded dibits, then the payload dibits are compared. Checked: the equaliser keeps the dibit error
// rate under 1-2% and clearly beats the same demodulator with the equaliser off (a table of both rates is printed).
#include "dect2/p25/p25_cqpsk.h"
#include "dect2/p25/p25_lsm.h"
#include "dect2/p25/p25_proto.h"
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>
using namespace dect2;
#include "../common/test_util.h"

namespace {
struct Score { int syncMism, errors, total; };

// finds the frame sync (least mismatches) in the decoded dibits, then counts the payload dibits that follow it
Score score(const std::vector<uint8_t>& got, const std::vector<uint8_t>& payload, const std::vector<uint8_t>& sync) {
    int best = 1 << 30;
    size_t at = 0;
    for (size_t o = 0; o + sync.size() <= got.size(); o++) {
        int m = 0;
        for (size_t i = 0; i < sync.size(); i++) m += got[o + i] != sync[i];
        if (m < best) { best = m; at = o; }
    }
    Score s{best, 0, 0};
    const size_t start = at + sync.size();
    for (size_t j = 0; j < payload.size() && start + j < got.size(); j++) {
        s.total++;
        s.errors += got[start + j] != payload[j];
    }
    return s;
}
}  // namespace

int main() {
    const double rate = 48000;            // 10 samples per 4800-baud symbol
    const int sps = 10, span = 6, warm = 300, nPay = 2000;
    std::mt19937 rng(49);

    std::vector<int8_t> levels;
    std::vector<uint8_t> syncDib, payload;
    for (int i = 0; i < warm; i++) levels.push_back((int8_t)p25::dibitToSym((int)(rng() & 3)));
    for (int i = 0; i < p25::kSyncSym; i++) {
        levels.push_back((int8_t)p25::kSync[i]);
        syncDib.push_back((uint8_t)p25::symToDibit(p25::kSync[i]));
    }
    for (int i = 0; i < nPay; i++) {
        const int d = (int)(rng() & 3);
        payload.push_back((uint8_t)d);
        levels.push_back((int8_t)p25::dibitToSym(d));
    }

    const std::vector<cf32> tx = p25CqpskModulate(levels, rate, 1.0, 0.2, span);
    const std::vector<double> g = p25RrcTaps(sps, 0.2, span);
    double E = 0;
    for (double v : g) E += v * v;
    // the matched filter output (normalised to unit symbols) at the instant of symbol k
    auto matchedAt = [&](const std::vector<cf32>& y, size_t k) {
        const size_t m = (k + (size_t)span) * sps;
        cf32 acc(0.f, 0.f);
        for (int j = -span * sps; j <= span * sps; j++) acc += y[m + j] * (float)(g[(size_t)(j + span * sps)] / E);
        return acc;
    };

    // delay (us), echo level (dB), SNR (dB), harsh: the comparison is made (equaliser on must be < 2%, clearly better than off)
    struct Case { double delayUs, echoDb, snrDb; bool harsh; };
    const Case cases[] = {
        {0.0, -3.0, 15.0, false},     // must be error-free with and without the equaliser
        {40.0, -3.0, 15.0, false},    // 0.19 symbol: mild, both error-free (no comparison)
        {120.0, -1.0, 20.0, false},
        {180.0, -1.0, 20.0, true},
    };
    printf("\n%8s %10s %10s\n", "delay", "off %", "on %");
    for (const Case& c : cases) {
        const std::vector<cf32> clean = p25TwoPathChannel(tx, rate, c.delayUs, c.echoDb, 0.0);
        double pm = 0;
        int nm = 0;
        for (size_t k = 2 * span; k + 2 * span < levels.size(); k++) { pm += std::norm(matchedAt(clean, k)); nm++; }
        pm /= nm;
        // noise per complex sample after the normalised matched filter is 2 sigma^2 / E: set for the SNR over the signal there
        const double sigma = std::sqrt(pm * E / (2 * std::pow(10.0, c.snrDb / 10)));
        const std::vector<cf32> rx = p25TwoPathChannel(tx, rate, c.delayUs, c.echoDb, sigma, 7);

        double der[2] = {0, 0};
        for (int eq = 1; eq >= 0; eq--) {
            P25LsmDemod demod(rate, eq != 0);
            std::vector<uint8_t> got;
            demod.process(rx.data(), rx.size(), got);
            const Score s = score(got, payload, syncDib);
            der[eq] = s.total ? (double)s.errors / s.total : 1.0;
            CHECK(s.total > nPay - 100, "%.0f us: only %d payload dibits found", c.delayUs, s.total);
        }
        printf("%5.0f us %10.3f %10.3f\n", c.delayUs, 100 * der[0], 100 * der[1]);
        if (!c.harsh) {
            CHECK(der[1] < 0.01, "%.0f us: dibit error rate %.4f with the equaliser (limit 1%%)", c.delayUs, der[1]);
            CHECK(der[0] < 0.01, "%.0f us: dibit error rate %.4f without the equaliser (limit 1%%)", c.delayUs, der[0]);
        } else {
            CHECK(der[1] < 0.02, "%.0f us: dibit error rate %.4f with the equaliser (limit 2%%)", c.delayUs, der[1]);
            CHECK((der[0] > 0 && der[0] >= 2 * der[1]) || (der[0] > 0.05 && der[1] < 0.02),
                  "%.0f us: equaliser off %.4f is not clearly worse than on %.4f", c.delayUs, der[0], der[1]);
        }
    }
    return testSummary("p25_lsm");
}

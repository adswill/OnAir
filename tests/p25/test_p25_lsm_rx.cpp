// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The P25 receiver with the simulcast (CQPSK) demodulator: the P25 test schedule's transmissions as C4FM levels, modulated as CQPSK
// (p25CqpskModulate) and sent through a 120 us two-path channel with light noise, into the full receiver. The choice LSM must decode
// the blocks (NIDs, TSBKs, link controls); the choice Auto (C4FM until no frame sync for about 2 s, then LSM) must decode them too.
// C4FM is printed for reference only.
#include "dect2/p25/p25_cqpsk.h"
#include "dect2/p25/p25_gen.h"
#include "dect2/p25/p25_rx.h"
#include "dect2/p25/p25_tel.h"
#include "../common/test_util.h"
#include <algorithm>
#include <cstdio>
#include <vector>
using namespace dect2;

namespace {
const double kRate = 480000;   // 100 samples per 4800-baud symbol

// the CQPSK baseband of the first transmissions of the test schedule, about secs long
std::vector<cf32> cqpskSignal(double secs) {
    std::vector<int8_t> levels;
    const size_t want = (size_t)(secs * 4800);
    for (const P25GenTx& tx : p25TestSchedule()) {
        if (levels.size() >= want) break;
        std::vector<int8_t> sym;
        p25TxSymbols(tx, sym);
        levels.insert(levels.end(), sym.begin(), sym.end());
    }
    const std::vector<cf32> tx = p25CqpskModulate(levels, kRate, 1.0, 0.2, 6);
    return p25TwoPathChannel(tx, kRate, 120.0, -1.0, 0.05, 11);
}

// the blocks the receiver decodes from x with this demodulator choice
uint64_t blocks(P25Receiver::Demod d, const std::vector<cf32>& x) {
    P25Receiver rx;
    rx.setSilent(true);
    rx.setDemodulator(d);
    rx.configure(kRate);
    for (size_t i = 0; i < x.size(); i += 48000) rx.feed(x.data() + i, std::min<size_t>(48000, x.size() - i));
    P25Telemetry t;
    rx.telemetry(t, 0);
    return t.blocksOk;
}
}  // namespace

int main() {
    const std::vector<cf32> x = cqpskSignal(6.0);
    const uint64_t lsm = blocks(P25Receiver::Demod::Lsm, x);
    const uint64_t aut = blocks(P25Receiver::Demod::Auto, x);
    const uint64_t c4 = blocks(P25Receiver::Demod::C4fm, x);
    printf("p25 simulcast receiver: %zu samples of CQPSK; blocks decoded: LSM %llu, Auto %llu, C4FM (reference) %llu\n", x.size(),
           (unsigned long long)lsm, (unsigned long long)aut, (unsigned long long)c4);
    CHECK(lsm >= 10, "LSM: %llu blocks decoded from the CQPSK frames", (unsigned long long)lsm);
    CHECK(aut >= 10, "Auto: %llu blocks decoded from the CQPSK frames (it must switch to LSM)", (unsigned long long)aut);
    return testSummary("p25 simulcast receiver");
}

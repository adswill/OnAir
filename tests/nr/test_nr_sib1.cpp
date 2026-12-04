// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// 5G NR cells: the SIB1 scheduling DCI (scene 3: n28, CORESET#0 24 RBs x 3 symbols) found after the SSB search, with a carrier offset and
// noise; its fields equal those sent; a DCI scrambled with another RNTI is not accepted; the other scenes are unchanged.
#include "dect2/nr/nr_gen.h"
#include "dect2/nr/nr_sib1.h"
#include "dect2/common/stable_random.h"
#include <cmath>
#include <cstdio>
#include <random>
using namespace dect2;
using namespace dect2::nr;
#include "../common/test_util.h"

static std::vector<cf32> capture(const GenCell& g, double cfo, double snrDb, double sec, uint32_t seed) {
    const double fs = 1e3 * g.nfft * g.scsKhz;
    const size_t n = (size_t)(fs * sec);
    std::vector<cf32> s = generate(g, (int)std::ceil(sec / 0.005) + 1);
    s.resize(n);
    const double w = 2 * M_PI * cfo / fs;
    const float sd = (float)std::sqrt(0.04 * (g.nfft / 256.0) / std::pow(10.0, snrDb / 10) / 2);
    std::mt19937 rng(seed);
    dect2::normal_distribution<float> nd(0, 1);
    for (size_t i = 0; i < n; i++) s[i] = s[i] * cf32((float)std::cos(w * (double)i), (float)std::sin(w * (double)i)) + cf32{sd * nd(rng), sd * nd(rng)};
    return s;
}

int main() {
    const auto sc = nrTestScene(3);
    CHECK(sc.size() == 1, "check failed");
    GenCell g = sc[0].g;
    const double fs = 1e3 * g.nfft * g.scsKhz;
    SearchOpts o; o.scsKhz = 15;
    for (double snr : {18.0, 10.0}) {
        const auto x = capture(g, 600, snr, 0.060, 3);
        const auto r = searchDecode(x.data(), x.size(), fs, 0, o);
        CHECK(!r.empty() && r[0].hasMib && r[0].hasAnchor, "check failed");
        if (r.empty() || !r[0].hasMib) continue;
        const Sib1Info s = sib1FindDci(x.data(), x.size(), fs, 0, r[0]);
        printf("  snr %.0f dB: found %d al %d cce %d slot %d RBs %d+%d mcs %d time %d\n", snr, s.found, s.al, s.cce, s.slot, s.rbStart, s.rbLen, s.dci.mcs, s.dci.time);
        CHECK(s.found, "check failed");
        CHECK(s.al == 4 && s.cce == 4 && s.slot == 2 && s.rbStart == 5 && s.rbLen == 10, "check failed");
        CHECK(s.dci.freq == g.dci.freq && s.dci.time == 3 && s.dci.mcs == 7 && s.dci.rv == 0 && s.dci.vrb == 0 && s.dci.siInd == 0, "check failed");
    }
    // another RNTI (a DCI for one phone) is not SI-RNTI
    {
        GenCell g2 = g; g2.dciRnti = 0x1234;
        const auto x = capture(g2, 600, 18, 0.060, 3);
        const auto r = searchDecode(x.data(), x.size(), fs, 0, o);
        CHECK(!r.empty() && r[0].hasMib, "check failed");
        if (!r.empty()) CHECK(!sib1FindDci(x.data(), x.size(), fs, 0, r[0]).found, "check failed");
        if (!r.empty()) CHECK(sib1FindDci(x.data(), x.size(), fs, 0, r[0], 0x1234).found, "check failed");
    }
    // no DCI sent: nothing found
    {
        GenCell g2 = g; g2.dciOn = false;
        const auto x = capture(g2, 0, 18, 0.060, 4);
        const auto r = searchDecode(x.data(), x.size(), fs, 0, o);
        if (!r.empty()) CHECK(!sib1FindDci(x.data(), x.size(), fs, 0, r[0]).found, "check failed");
    }
    // resource indication values round trip
    for (int st = 0; st < 24; st++) for (int len = 1; st + len <= 24; len++) { int a, b; sib1RivDecode(sib1Riv(st, len, 24), 24, a, b); CHECK(a == st && b == len, "check failed"); }
    return testSummary("nr sib1");
}

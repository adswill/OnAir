// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// PACTOR-II data frames end to end: the generator sends real packets (convolutional code, puncturing, interleaver, CRC-16, Huffman / PMC
// compression, standard and data cycles, the tones swapped every cycle), the analysis recovers the two tones' symbols and p2Scan finds the packets
// and the text, at speed levels 1 and 2 (D-BPSK and D-QPSK), with noise and a tuning offset. Noise alone must never produce a packet. The bit-order conventions the
// SCS descriptions leave open are assumed (FrameHyp default) on both ends, so this proves the chain is self-consistent, not that it matches a
// live transmitter. Levels 3 and 4 (8 and 16 phase steps) are only covered by the frame library round trip: the physical layer does not yet
// recover 8 / 16-PSK symbols of PACTOR-II (no 4th power line to find the carrier, ISI of the 100 baud pulses).
#include "dect2/pactorhf/pactorhf_dsp.h"
#include "dect2/pactorhf/pactorhf_frame.h"
#include "dect2/pactorhf/pactorhf_gen.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>
#include <string>
#include <vector>
using namespace dect2;
#include "../common/test_util.h"

static std::vector<float> audio(PactorHfGenConfig c, double sec) {
    c.rate = pactorhf::kFs; c.analytic = false;
    PactorHfGenerator g(c);
    std::vector<cf32> o((size_t)(sec * c.rate));
    g.generate(o.data(), o.size());
    std::vector<float> x(o.size());
    for (size_t i = 0; i < x.size(); i++) x[i] = o[i].real();
    return x;
}

static std::string decode(const std::vector<float>& x, int& packets, int& maxSl, bool& anyFound) {
    const pactorhf::Analysis a = pactorhf::analyse(x.data(), x.size(), 0);
    anyFound = a.found;
    packets = 0; maxSl = 0;
    if (!a.found || a.variant == 4 || a.car.size() != 2) return "";
    const auto pk = pactorhf::p2Scan(a.car[0].sym, a.car[1].sym, pactorhf::FrameHyp(), 3);
    std::string t;
    for (const auto& p : pk) { t += p.text; packets++; maxSl = std::max(maxSl, p.sl); }
    return t;
}

int main() {
    const std::string msg = "CQ CQ CQ DE DL6MAA DL6MAA PSE K ";
    struct Case { const char* name; int sl; bool data; int type; double snr; double cfo; };
    const Case cs[] = {
        {"level 1 Huffman", 1, false, 1, 25, 0},
        {"level 1 ASCII", 1, false, 0, 25, 0},
        {"level 2 Huffman", 2, false, 1, 25, 0},
        {"level 2 data cycle PMC English", 2, true, 6, 25, 0},
        {"level 2 PMC English tuning -15 Hz", 2, false, 6, 22, -15},
    };
    {   // the speed level clamp: out-of-range levels must map to 1 .. 4 (a chained std::max / std::min of temporaries read index -1 under gcc 13)
        CHECK(pactorhf::p2DataBytes(0, false) == 5 && pactorhf::p2DataBytes(9, false) == 59 && pactorhf::p2DataBytes(-3, true) == 36, "p2DataBytes clamp");
        CHECK(pactorhf::p2Level(0).sl == 1 && pactorhf::p2Level(7).sl == 4, "p2Level clamp");
    }
    for (const auto& k : cs) {
        PactorHfGenConfig c; c.variant = 2; c.frames = true; c.sl = k.sl; c.order = pactorhf::p2Level(k.sl).order; c.dataMode = k.data; c.dataType = k.type;
        c.text = msg; c.snrDb = k.snr; c.cfoHz = k.cfo;
        const auto x = audio(c, 20);
        int n, sl; bool found;
        const std::string t = decode(x, n, sl, found);
        CHECK(found, "%s: nothing found", k.name);
        CHECK(n >= 2, "%s: only %d packets", k.name, n);
        CHECK(sl == k.sl, "%s: speed level %d reported", k.name, sl);
        CHECK(t.find("CQ CQ CQ DE DL6MAA DL6MAA PSE K") != std::string::npos, "%s: text \"%.80s\"", k.name, t.c_str());
    }
    {   // noise and a bare tone pair carry no packets
        std::mt19937 rng(7);
        std::normal_distribution<float> nd(0.f, 0.3f);
        for (int rep = 0; rep < 1; rep++) {
            std::vector<float> x((size_t)(20 * pactorhf::kFs));
            for (auto& v : x) v = nd(rng);
            int n, sl; bool found;
            const std::string t = decode(x, n, sl, found);
            CHECK(n == 0 && t.empty(), "noise %d: %d packets \"%.40s\"", rep, n, t.c_str());
        }
        for (int sl : {1, 2}) {   // the non-frame PACTOR-II signal (random data): no CRC may match
            PactorHfGenConfig c; c.variant = 2; c.order = pactorhf::p2Level(sl).order; c.snrDb = 20;
            const auto x = audio(c, 20);
            int n, s2; bool found;
            decode(x, n, s2, found);
            CHECK(n == 0, "random PACTOR-II symbols (level %d): %d packets", sl, n);
        }
    }
    return testSummary("pactorhf frames");
}

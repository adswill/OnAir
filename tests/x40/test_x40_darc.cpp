// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// DARC (FM 76 kHz data subcarrier): the block code against the spec's worked example, then blocks (BIC, scrambling, CRC, parity) sent as 16 kbit/s MSK on 76 kHz in an
// FM multiplex with a 19 kHz pilot and audio, at three input rates, normal and inverted, with two bit errors per block, and noise only. Simulated signals only.
#include "x40_gen.h"
#include "dect2/x40/darc_code.h"
#include <cstring>
#include <string>
using namespace x40gen; using namespace dect2;
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

static std::string hexRight(const uint8_t* bits, int n) {      // n bits, right aligned in whole nibbles
    const int pad = (4 - n % 4) % 4; std::string s;
    for (int i = -pad; i < n; i += 4) { int v = 0; for (int k = 0; k < 4; k++) { const int j = i + k; v = v * 2 + (j >= 0 ? bits[j] : 0); } s += "0123456789ABCDEF"[v]; }
    return s;
}

static void specVector() {
    const char* hex = "40008040EC040A4AF252A2C22A04B2829272B2A272AA";
    uint8_t info[176], body[272];
    for (int i = 0; i < 22; i++) { const int v = (std::string("0123456789ABCDEF").find(hex[2 * i]) << 4) | (int)std::string("0123456789ABCDEF").find(hex[2 * i + 1]); for (int k = 0; k < 8; k++) info[i * 8 + k] = (v >> (7 - k)) & 1; }
    darc::encodeInfo(info, body);
    const std::string crc = hexRight(body + 176, 14), par = hexRight(body + 190, 82);
    unsigned v = 0; for (int i = 0; i < 14; i++) v = v * 2 + body[176 + i];
    CHECK(v == 0x1C10 || v == 0x3704, "CRC 0x%04X (%s)", v, crc.c_str());
    CHECK(par == "24202A6000892ADDF597B", "parity %s", par.c_str());
    CHECK(darc::mod82(body, 272, 0).zero(), "a whole block has a zero syndrome");
    body[5] ^= 1; body[200] ^= 1;
    const auto& tab = darc::errorTable(); const auto it = tab.find(darc::mod82(body, 272, 0));
    CHECK(it != tab.end() && ((it->second.first == 5 && it->second.second == 200) || (it->second.first == 200 && it->second.second == 5)), "two-bit syndrome lookup");
}

struct Gen { double fs; bool inv = false; int errs = 0, blocks = 60, scr = 0; bool noData = false; };
static std::vector<cf32> make(const Gen& g, unsigned seed) {
    Rng rng(seed);
    std::vector<uint8_t> bits;
    uint8_t seq[272]; darc::scrambleSeq(g.scr, seq);
    static const int ch[4] = {8, 9, 0xA, 0xB};
    for (int b = 0; b < g.blocks; b++) {
        uint8_t info[176], body[272];
        for (int i = 0; i < 176; i++) info[i] = (uint8_t)(rng.r() & 1);
        const int si = ch[b % 4]; for (int k = 0; k < 4; k++) info[k] = (si >> (3 - k)) & 1;
        darc::encodeInfo(info, body);
        for (int i = 0; i < 272; i++) body[i] ^= seq[i];
        for (int e = 0; e < g.errs; e++) body[(rng.r() % 136) + e * 136] ^= 1;
        for (int k = 0; k < 16; k++) bits.push_back((darc::kBic[b % 4] >> (15 - k)) & 1);
        for (int i = 0; i < 272; i++) bits.push_back(body[i]);
    }
    const size_t n = (size_t)(bits.size() / 16000.0 * g.fs) + (size_t)g.fs / 4;
    std::vector<cf32> x(n);
    double pm = 0, ps = 0, pp = 0, pa = 0;
    for (size_t i = 0; i < n; i++) {
        const double t = (double)i / g.fs;
        const size_t bi = (size_t)(t * 16000.0);
        double f = 0;
        if (!g.noData && bi < bits.size()) { const int one = (bits[bi] != 0) != g.inv; f = 76000.0 + (one ? 4000.0 : -4000.0); }
        ps += 2 * kPi * f / g.fs; pp += 2 * kPi * 19000.0 / g.fs; pa += 2 * kPi * 1000.0 / g.fs;
        const double mpx = 20000.0 * std::sin(pa) + 7500.0 * std::sin(pp) + (f != 0 ? 7500.0 * std::sin(ps) : 0.0);
        pm += 2 * kPi * mpx / g.fs;
        x[i] = cf32((float)std::cos(pm), (float)std::sin(pm));
    }
    addNoise(x, 1e-3, seed + 7);
    return x;
}

int main() {
    specVector();
    for (double fs : {250000.0, 500000.0, 1000000.0}) {
        for (int inv = 0; inv < 2; inv++) {
            Gen g; g.fs = fs; g.inv = inv; g.scr = inv;
            auto t = run(x40::Darc, make(g, 11), fs);
            const int n = (int)t.rows.size();
            CHECK(n >= 50, "fs %.0f inv %d: %d blocks of %d", fs, inv, n, g.blocks);
            for (const char* k : {"Service block", "Short message channel", "Long message channel", "Block message channel"}) CHECK(countKind(t, k) >= 8, "fs %.0f inv %d: %s rows %d", fs, inv, k, countKind(t, k));
            if (n < 50) for (auto& f : t.facts) printf("    %s: %s\n", f.first.c_str(), f.second.c_str());
        }
    }
    for (int e = 1; e <= 2; e++) {
        Gen g; g.fs = 250000; g.errs = e;
        auto t = run(x40::Darc, make(g, 21), g.fs);
        CHECK((int)t.rows.size() >= 50, "%d bit errors per block: %d of %d blocks", e, (int)t.rows.size(), g.blocks);
        if ((int)t.rows.size() < 50) for (auto& f : t.facts) printf("    %s: %s\n", f.first.c_str(), f.second.c_str());
    }
    {
        Gen g; g.fs = 250000; g.noData = true; g.blocks = 60;
        auto t = run(x40::Darc, make(g, 31), g.fs);
        CHECK(t.rows.empty(), "noise only gave %d blocks", (int)t.rows.size());
    }
    if (fails) printf("x40_darc: %d FAILED\n", fails); else printf("x40_darc: all passed\n");
    return fails ? 1 : 0;
}

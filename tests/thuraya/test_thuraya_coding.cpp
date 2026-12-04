// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// GMR-1 layer 1 (gmr1_l1, gmr1_phy) and layer 3 (gmr1_l3): every channel coding through noise and back, CRCs refusing random bits,
// every burst type through the modulator, a channel with noise and a frequency error and the demodulator, and the layer 3 parsers on
// hand-made blocks (paging without identities, an immediate assignment, LAPSat call control with a cause, a short message never shown, the GPS
// broadcast channel).
#include "dect2/thuraya/gmr1_l1.h"
#include "dect2/thuraya/gmr1_l3.h"
#include "dect2/thuraya/gmr1_phy.h"
#include <cmath>
#include <cstring>
#include <random>
#include <vector>
using namespace dect2::gmr1;
#include "../common/test_util.h"

static std::mt19937 rng(7);

static Soft noisy(const Bits& b, float sigma) {
    std::normal_distribution<float> n(0, 1);
    Soft s(b.size());
    for (size_t i = 0; i < b.size(); i++) s[i] = (b[i] ? -1.f : 1.f) + sigma * n(rng);
    return s;
}

// a burst through a channel: noise at this Es/N0, a frequency error, then the matched filter
static std::vector<cf> channel(const std::vector<cf>& b, int pre, double cfo, double esn0Db, double phase) {
    std::normal_distribution<float> n(0, 1);
    std::vector<cf> x(b.size() + 2 * (size_t)pre);
    for (size_t i = 0; i < b.size(); i++) x[i + (size_t)pre] = b[i];
    double sig = 0;
    for (auto& v : b) sig += std::norm(v);
    sig /= (double)b.size();
    const float sd = (float)std::sqrt(sig / std::pow(10, esn0Db / 10) * kSps / 2);
    for (size_t i = 0; i < x.size(); i++) {
        const double p = 2 * 3.14159265358979 * cfo * (double)i / kChanRate + phase;
        x[i] = x[i] * cf((float)std::cos(p), (float)std::sin(p)) + cf(sd * n(rng), sd * n(rng));
    }
    const auto& h = rrcTaps();
    const int hl = (int)h.size() / 2;
    std::vector<cf> y(x.size());
    for (int i = 0; i < (int)x.size(); i++) {
        cf a;
        for (int k = 0; k < (int)h.size(); k++) { const int j = i + k - hl; if (j >= 0 && j < (int)x.size()) a += x[(size_t)j] * h[(size_t)k]; }
        y[(size_t)i] = a;
    }
    return y;
}

int main() {
    uint8_t m[38];
    for (auto& v : m) v = (uint8_t)rng();
    {   // channel codings through soft noise (sigma 0.6 for rate 1/2, 0.8 for rate 1/4: about 3 dB and 0.9 dB Eb/N0)
        int ok[7] = {};
        for (int t = 0; t < 40; t++) {
            { auto d = decodeBcch(noisy(encodeBcch(m), 0.6f)); ok[0] += d.ok && std::memcmp(d.octets.data(), m, 24) == 0; }
            { auto d = decodeDc6(noisy(encodeDc6(m), 0.6f)); ok[1] += d.ok && std::memcmp(d.octets.data(), m, 24) == 0; }
            { auto e = encodeSdcch(m); auto d = decodeSdcch(noisy(e[0], 0.8f), noisy(e[1], 0.8f)); ok[2] += d.ok && d.octets[3] == m[3]; }
            { auto e = encodeFacch3(m); Soft s[4]; const Soft* p[4]; for (int i = 0; i < 4; i++) { s[i] = noisy(e[(size_t)i], 0.8f); p[i] = &s[i]; } auto d = decodeFacch3(p); ok[3] += d.ok && d.octets[2] == m[2]; }
            { auto d = decodeFacch9(noisy(encodeFacch9(m), 0.6f)); ok[4] += d.ok && d.octets[30] == m[30]; }
            { auto d = decodeFacch6(noisy(encodeFacch6(m), 0.6f)); ok[5] += d.ok && d.octets[20] == m[20]; }
            { auto e = encodeDc2(m); auto d = decodeDc2(noisy(e[0], 0.6f), noisy(e[1], 0.6f)); ok[6] += d.ok && d.octets[10] == m[10]; }
        }
        const char* nm[7] = {"BCCH", "DC6", "SDCCH", "FACCH3", "FACCH9", "FACCH6", "DC2"};
        for (int i = 0; i < 7; i++) CHECK(ok[i] >= 36, "%s: %d/40 through noise", nm[i], ok[i]);
        int pass = 0;
        std::normal_distribution<float> n(0, 1);
        for (int t = 0; t < 2000; t++) { Soft r(424); for (auto& x : r) x = n(rng); pass += decodeBcch(r).ok; }
        CHECK(pass <= 1, "random soft bits pass the BCCH CRC %d times in 2000", pass);
        { const Bits one(8, 1), zero(8, 0); CHECK(crc(one.data(), 8, 16) != crc(zero.data(), 8, 16), "CRC depends on the data"); }
    }
    {   // CRC-aided list decoding: at Es/N0 1 dB (sigma 0.89) the 16 best paths give clearly more good blocks than the Viterbi path alone, none
        // wrong; on noise it passes the CRC rarely (about 16 x 1.5e-5 per block)
        std::normal_distribution<float> n(0, 1);
        int one = 0, list = 0, wrong = 0;
        for (int t = 0; t < 200; t++) {
            uint8_t msg[24];
            for (auto& v : msg) v = (uint8_t)rng();
            const Soft s = noisy(encodeDc6(msg), 0.89f);
            const Decoded a = decodeDc6(s);
            one += a.ok;
            ListDecoding ld(16);
            const Decoded b = decodeDc6(s);
            if (b.ok) { if (std::memcmp(b.octets.data(), msg, 24) == 0) list++; else wrong++; }
        }
        CHECK(list >= one + 25 && wrong == 0, "list decoding at 1 dB: %d good blocks (Viterbi path alone %d), %d wrong", list, one, wrong);
        int pass = 0;
        ListDecoding ld(16);
        for (int t = 0; t < 2000; t++) { Soft r(432); for (auto& x : r) x = n(rng); pass += decodeDc6(r).ok; }
        CHECK(pass <= 4, "list decoding: random soft bits pass the CRC %d times in 2000", pass);
    }
    {   // every burst type: modulator, channel (Es/N0 6 dB, 150 Hz error, the hint as the receiver would have it), demodulator, decoder
        int ok = 0, n = 0;
        for (int t = 0; t < 10; t++) {
            { auto y = channel(modulateBurst(BurstType::Bcch, encodeBcch(m)), 400, 150, 6, t); auto r = demodBurst(y, 402, BurstType::Bcch, 8, 0.4f, 140); n++; ok += r.found && decodeBcch(r.soft).ok; }
            { auto y = channel(modulateBurst(BurstType::Dc6, encodeDc6(m)), 400, 150, 6, t); auto r = demodBurst(y, 398, BurstType::Dc6, 8, 0.4f, 140); n++; ok += r.found && decodeDc6(r.soft).ok; }
            {
                auto e = encodeSdcch(m); Soft s[2]; bool all = true;
                for (int b = 0; b < 2; b++) { auto y = channel(modulateBurst(BurstType::Sdcch1, e[(size_t)b]), 300, 150, 6, t + b); auto r = demodBurst(y, 300, BurstType::Sdcch1, 4, 0.4f, 140); all &= r.found; s[b] = r.soft; }
                n++; ok += all && decodeSdcch(s[0], s[1]).ok;
            }
        }
        CHECK(ok >= n - 2, "bursts through the channel: %d/%d decoded", ok, n);
        // the FCCH chirp is found and its frequency error measured
        std::vector<cf> fc = fcchBurst();
        auto y = channel(fc, 600, -900, 3, 0.3);
        const FcchHit h = findFcch(y, 400, 800);
        CHECK(h.found && std::fabs(h.start - 600) < 3 && std::fabs(h.cfoHz + 900) < 120, "FCCH: found %d at %.1f (600), %.0f Hz (-900)", h.found, h.start, h.cfoHz);
    }
    {   // layer 3: paging (identities counted, never shown), an immediate assignment, a reject
        uint8_t o[24];
        std::memset(o, 0x2B, 24);
        o[0] = (19 << 2) | 1; o[1] = 0x06; o[2] = 0x21;
        for (int i = 3; i < 20; i++) o[i] = (uint8_t)(0x11 * i);
        CcchMessage p = parseCcch(o);
        CHECK(p.valid && p.pagedTerminals == 2 && p.text.find("not shown") != std::string::npos, "paging: %s", p.text.c_str());
        std::memset(o, 0x2B, 24);
        o[0] = (18 << 2) | 1; o[1] = 0x06; o[2] = 0x3F; o[3] = 0; o[4] = 0x23; o[5] = 0x21; o[6] = 0x12; o[7] = 0x34;
        const int kab = 5, rx = 6, arfcn = 485, tx = 14, ct = 1;
        o[8] = (uint8_t)(kab << 2 | (rx >> 3)); o[9] = (uint8_t)((rx & 7) << 5 | (arfcn >> 6)); o[10] = (uint8_t)((arfcn & 63) << 2 | (tx >> 3)); o[11] = (uint8_t)((tx & 7) << 5 | ct);
        o[12] = 0; o[13] = 0; o[14] = 0; o[15] = 0;
        p = parseCcch(o);
        CHECK(p.valid && p.assignArfcn == 485 && p.assignRxTn == 6 && p.assignChanType == 1 && p.kabLocation == 5, "assignment: %s", p.text.c_str());
        o[2] = 0x3A; o[6] = 3; o[7] = 20;
        p = parseCcch(o);
        CHECK(p.valid && p.text.find("cause 3, wait 20 s") != std::string::npos, "reject: %s", p.text.c_str());
        // paging type 3 with the TMSI availability mask 0101: identities in slots 1 and 3 (counted, not read), GPS almanac words in 2 and 4
        std::memset(o, 0x2B, 24);
        o[0] = (23 << 2) | 1; o[1] = 0x06; o[2] = 0x24; o[3] = 0x50;
        const uint8_t aw[5] = {(uint8_t)(7 << 3 | 2), 0x12, 0x34, 0x56, 0x80};
        std::memcpy(o + 8, aw, 5); std::memcpy(o + 17, aw, 5);
        p = parseCcch(o);
        CHECK(p.valid && p.pagedTerminals == 2 && p.almanacWords.size() == 2 && p.almanacWords[1][1] == 0x12 && p.text.find("not shown") != std::string::npos,
              "paging with almanac words: %s", p.text.c_str());
        GpsAlmanac alm;
        alm.push(aw);
        CHECK(alm.wordsReceived == 1 && alm.have[1][7] == 4 && alm.words[1][7][2] == 0x123456 && alm.satellites() == 0, "almanac word stored by page and word");
        AlmanacSat as; as.valid = true; as.prn = 5; as.sqrtA = 5153.6; as.inclDeg = 55; as.e = 0.01;
        double la = 0, lo = 0, alt = 0;
        bool posOk = true;
        for (double tow = 0; tow < 86400 && posOk; tow += 3600) posOk = almanacPosition(as, tow, la, lo, alt) && std::fabs(la) <= 55.01 && alt > 19800 && alt < 20600;
        CHECK(posOk, "almanac orbit: latitude within the inclination, height %.0f km", alt);
        o[1] = 0x05;
        CHECK(!parseCcch(o).valid, "another protocol is not taken for RR");
    }
    {   // dedicated channels: LAPSat I frame, call control DISCONNECT with cause 17; a short message (SAPI 3) is never shown
        std::vector<uint8_t> f = {0x80, 0x00, 0x00, 0x05, 0x03, 0x25, 0x02, 0xE0, 0x91, 0x2B};
        const std::string d = describeDcch(f, 76);
        CHECK(d.find("CC DISCONNECT") != std::string::npos && d.find("cause 17 user busy") != std::string::npos, "DCCH: %s", d.c_str());
        std::vector<uint8_t> sms = {0x8C, 0x00, 0x00, 0x05, 0x09, 0x01, 0x48, 0x45, 0x4C, 0x4C};
        const std::string s = describeDcch(sms, 76);
        CHECK(s.find("short message (content not shown)") != std::string::npos && s.find("HELL") == std::string::npos, "SMS hidden: %s", s.c_str());
    }
    {   // GPS broadcast channel: time (type 1), the visibility list with Dopplers (type 2), one satellite's orbit polynomials (types 8 and 9)
        struct W { uint8_t o[14] = {}; int pos = 0; void u(long v, int w) { for (int i = w - 1; i >= 0; i--, pos++) if ((v >> i) & 1) o[pos >> 3] |= (uint8_t)(0x80 >> (pos & 7)); } };
        GpsBroadcast g;
        auto P = [&](W& w) { w.o[13] >>= 4; return parseGbch(w.o, g); };   // layer 1 carries the last 4 of the 108 bits in octet 14's low half
        W t1; t1.u(0, 1); t1.u(2, 2); t1.u(0, 5); t1.u(345600, 20); t1.u(1 << 19, 20); t1.u(345000, 20); t1.u(0, 20); t1.u(0, 1); t1.u(4242, 19);
        CHECK(P(t1) && g.hasTime && std::fabs(g.towSec - 345600.5) < 1e-6 && g.fitTowSec == 345000 && g.frameNumber == 4242 &&
              gpsWeekTime(g.towSec) == "Thu 00:00:00.500", "GBCH time: %.3f (%s), frame %d", g.towSec, gpsWeekTime(g.towSec).c_str(), g.frameNumber);
        W t2; t2.u(0, 1); t2.u(2, 2); t2.u(1, 5);
        for (int i = 0; i < 10; i++) t2.u(i < 6 ? 5 + i : 0, 6);
        for (int i = 0; i < 5; i++) t2.u((i - 2) & 0xFF, 8);
        CHECK(P(t2) && g.visible() == 6 && g.sats[0].prn == 5 && g.sats[5].prn == 10 && g.sats[0].dopplerHz == -80 && g.sats[4].dopplerHz == 80,
              "GBCH visibility: %d satellites, Doppler %.0f Hz", g.visible(), g.sats[0].dopplerHz);
        // satellite 2 (messages 6 and 7) over 0 N 90 E at 26560 km: X = 0, Y = 26560 km, Z = 0
        W t8; t8.u(0, 1); t8.u(2, 2); t8.u(6, 5); t8.u(0, 24); t8.u(3000 * 32, 18); t8.u(0, 8); t8.u(26560000 / 4, 24); t8.u(0, 18); t8.u(0, 8);
        W t9; t9.u(0, 1); t9.u(2, 2); t9.u(7, 5); t9.u(0, 13); t9.u(0, 13); t9.u(0, 24); t9.u(2000 * 32, 18); t9.u(0, 13); t9.u(0, 8); t9.u(0, 11);
        CHECK(P(t8) && !g.sats[1].posKnown && P(t9) && g.sats[1].posKnown && std::fabs(g.sats[1].lonEastDeg - 90) < 0.01 &&
              std::fabs(g.sats[1].latDeg) < 0.01 && std::fabs(g.sats[1].altKm - 20189) < 1 && std::fabs(g.sats[1].speedKms - 3.606) < 0.01,
              "GBCH orbit: %.2f N %.2f E, %.0f km, %.3f km/s", g.sats[1].latDeg, g.sats[1].lonEastDeg, g.sats[1].altKm, g.sats[1].speedKms);
        W t3; t3.u(0, 1); t3.u(3, 2); t3.u(1, 5);
        CHECK(P(t3) && g.visible() == 0 && !g.sats[1].posKnown, "a new data set starts the satellite list again");
        W esc; esc.u(1, 1);
        CHECK(!P(esc), "escape bit set: not taken");
    }
    for (int high = 0; high < 2; high++) {   // the last half octet's place is learnt: satellite 5's Doppler, last in T2, again in T6
        struct W { uint8_t o[14] = {}; int pos = 0; void u(long v, int w) { for (int i = w - 1; i >= 0; i--, pos++) if ((v >> i) & 1) o[pos >> 3] |= (uint8_t)(0x80 >> (pos & 7)); } };
        GpsBroadcast g;
        auto P = [&](W w) { if (!high) w.o[13] >>= 4; return parseGbch(w.o, g); };
        auto t2 = [&](int d5) { W w; w.u(0, 1); w.u(1, 2); w.u(1, 5); for (int i = 0; i < 10; i++) w.u(i < 6 ? 3 + i : 0, 6); for (int i = 0; i < 5; i++) w.u((i == 4 ? d5 : 1) & 0xFF, 8); return w; };
        auto t6 = [&](int d5) { W w; w.u(0, 1); w.u(1, 2); w.u(18, 5); w.u(0, 8); for (int i = 0; i < 6; i++) w.u((i == 4 ? d5 : 2) & 0xFF, 8); w.u(0, 22); w.u(0, 22); return w; };
        for (int k = 0; k < 4; k++) { P(t2(5 + k)); P(t6(5 + k)); }
        P(t2(-7));
        CHECK(g.halfHigh == (high == 1) && g.sats[4].dopplerHz == -280 && g.sats[0].dopplerHz == 40,
              "GBCH half octet in the %s half: learnt %s, satellite 5 Doppler %.0f Hz", high ? "high" : "low", g.halfHigh ? "high" : "low", g.sats[4].dopplerHz);
    }
    {   // cell broadcast: four blocks make a page
        CbchAssembler a;
        uint8_t page[88] = {};
        page[0] = 0x40; page[1] = 0x01; page[2] = 0x00; page[3] = 0x32; page[4] = 0x0F; page[5] = 0x11;
        const char* txt = "HELLO";
        for (int i = 0; i < 5; i++) {   // GSM 7-bit packing
            const unsigned v = (unsigned)txt[i];
            const int bit = i * 7, by = bit / 8, sh = bit % 8;
            page[6 + by] |= (uint8_t)(v << sh);
            if (sh > 1) page[6 + by + 1] |= (uint8_t)(v >> (8 - sh));
        }
        CbchPage out;
        bool done = false;
        for (int s = 0; s < 4; s++) {
            uint8_t b[24] = {};
            b[0] = (uint8_t)(0x20 | (s == 3 ? 0x10 : 0) | s);
            std::memcpy(b + 1, page + s * 22, 22);
            done = a.push(b, out);
        }
        CHECK(done && out.messageId == 50 && out.page == 1 && out.pages == 1 && out.text.rfind("HELLO", 0) == 0, "cell broadcast: '%s'", out.text.c_str());
        // block 0, then blocks 1 - 3 long after (missed blocks between): not one page
        CbchAssembler a2;
        bool stitched = false;
        for (int s = 0; s < 4; s++) {
            uint8_t b[24] = {};
            b[0] = (uint8_t)(0x20 | (s == 3 ? 0x10 : 0) | s);
            std::memcpy(b + 1, page + s * 22, 22);
            stitched |= a2.push(b, out, s == 0 ? 10.0 : 12.5 + 0.3 * s);
        }
        CHECK(!stitched, "cell broadcast: blocks far apart are not stitched into a page");
    }
    return testSummary("thuraya_coding");
}

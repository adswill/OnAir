// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// RTCM 3 decoder (dect2/gnss/rtcm3.h): CRC-24Q, round trips through a test encoder (written from the layouts, cross-checked against RTKLIB's rtcm3.c),
// random bytes, a stream split at every size, and two short real recordings from the RTKLIB test data (tests/data/gnss/, credited in THIRD_PARTY.md).
#include "dect2/gnss/rtcm3.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <random>
#include <string>

using namespace dect2::rtcm;

#ifndef DECT2_SOURCE_DIR
#define DECT2_SOURCE_DIR "."
#endif
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)
#define NEAR(a, b, t) do { const double _a = (a), _b = (b); if (!(std::fabs(_a - _b) <= (t))) { std::printf("FAIL line %d: %s = %.12g, want %.12g\n", __LINE__, #a, _a, _b); fails++; } } while (0)

struct BW {
    std::vector<uint8_t> b; int n = 0;
    void u(uint64_t v, int bits) { for (int i = bits - 1; i >= 0; i--) { if (n % 8 == 0) b.push_back(0); if ((v >> i) & 1u) b.back() |= (uint8_t)(0x80 >> (n % 8)); n++; } }
    void s(int64_t v, int bits) { u((uint64_t)v & (bits == 64 ? ~0ull : ((1ull << bits) - 1)), bits); }
};
static Message decodeFrame(const std::vector<uint8_t>& payload, bool& ok) {
    Decoder d; std::vector<Message> out;
    const auto f = frame(payload);
    d.feed(f.data(), f.size(), out);
    ok = out.size() == 1;
    return ok ? out[0] : Message{};
}
static std::vector<uint8_t> readFile(const std::string& rel) {
    std::ifstream in(std::string(DECT2_SOURCE_DIR) + "/" + rel, std::ios::binary);
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

static void testCrc() {
    const uint8_t d[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    CHECK(crc24q(d, 9) == 0xCDE703u);                       // CRC-24Q check value of "123456789"
    CHECK(crc24q(d, 0) == 0);
    std::vector<uint8_t> p(20, 0x55);
    p[0] = 0x3E; p[1] = 0xD0;
    const auto f = frame(p);
    CHECK(f.size() == 26 && f[0] == 0xD3 && f[1] == 0 && f[2] == 20);
    CHECK(crc24q(f.data(), f.size()) == 0);                 // the CRC over the frame including its own CRC is zero
    CHECK(frame(std::vector<uint8_t>(1024)).empty());
}

static void test1005() {
    for (int type : {1005, 1006}) {
        BW w; w.u(type, 12); w.u(1234, 12); w.u(14, 6); w.u(1, 1); w.u(1, 1); w.u(0, 1); w.u(1, 1);
        w.s(-39312345678LL, 38); w.u(0, 1); w.u(0, 1); w.s(41234567890LL, 38); w.u(0, 2); w.s(-52000001LL, 38);
        if (type == 1006) w.u(15000, 16);
        bool ok; const Message m = decodeFrame(w.b, ok);
        CHECK(ok && m.kind == MsgKind::Station && m.station.type == type);
        NEAR(m.station.x, -3931234.5678, 1e-6); NEAR(m.station.y, 4123456.7890, 1e-6); NEAR(m.station.z, -5200.0001, 1e-6);
        CHECK(m.station.stationId == 1234 && m.station.itrfYear == 14 && m.station.gps && m.station.glonass && !m.station.galileo && m.station.refStation);
        NEAR(m.station.antennaHeight, type == 1006 ? 1.5 : 0.0, 1e-9);
    }
    BW w; w.u(1005, 12); w.u(1, 12);                        // too short
    bool ok; decodeFrame(w.b, ok); CHECK(!ok);
}

static void test1019() {
    BW w; w.u(1019, 12); w.u(17, 6); w.u(700, 10); w.u(3, 4); w.u(1, 2); w.s(-100, 14); w.u(77, 8); w.u(5000, 16);
    w.s(-3, 8); w.s(-1234, 16); w.s(-653210, 22); w.u(555, 10); w.s(-2000, 16); w.s(1500, 16); w.s(-1000000000, 32);
    w.s(-300, 16); w.u(10000000, 32); w.s(400, 16); w.u(2702160000ULL, 32); w.u(6000, 16);
    w.s(-100, 16); w.s(500000000, 32); w.s(200, 16); w.s(1000000000, 32); w.s(-2048, 16); w.s(-500000000, 32);
    w.s(-5000, 24); w.s(-7, 8); w.u(2, 6); w.u(1, 1); w.u(1, 1);
    CHECK(w.n == 488);
    bool ok; const Message m = decodeFrame(w.b, ok);
    CHECK(ok && m.kind == MsgKind::Kepler && m.kepler.sys == Sys::GPS);
    const Kepler& k = m.kepler;
    CHECK(k.prn == 17 && k.week == 700 && k.ura == 3 && k.codeOnL2 == 1 && k.iode == 77 && k.iodc == 555 && k.health == 2 && k.l2pFlag == 1 && k.fitFlag == 1);
    const double pi = 3.14159265358979323846;
    NEAR(k.idot, -100.0 * std::ldexp(1.0, -43) * pi, 1e-18); NEAR(k.toc, 80000, 1e-9); NEAR(k.af2, -3.0 * std::ldexp(1.0, -55), 1e-25);
    NEAR(k.af1, -1234.0 * std::ldexp(1.0, -43), 1e-20); NEAR(k.af0, -653210.0 * std::ldexp(1.0, -31), 1e-15);
    NEAR(k.crs, -2000.0 / 32, 1e-12); NEAR(k.deltaN, 1500.0 * std::ldexp(1.0, -43) * pi, 1e-18); NEAR(k.m0, -1e9 * std::ldexp(1.0, -31) * pi, 1e-9);
    NEAR(k.e, 1e7 * std::ldexp(1.0, -33), 1e-12); NEAR(k.sqrtA, 2702160000.0 * std::ldexp(1.0, -19), 1e-9); NEAR(k.toe, 96000, 1e-9);
    NEAR(k.omega0, 5e8 * std::ldexp(1.0, -31) * pi, 1e-9); NEAR(k.omegaDot, -5000.0 * std::ldexp(1.0, -43) * pi, 1e-17); NEAR(k.tgd, -7.0 * std::ldexp(1.0, -31), 1e-15);
    NEAR(k.sqrtA, 5153.6, 1.0);                             // a plausible GPS orbit: the test value is the real sqrt(A)
}

static void test1033() {
    BW w; w.u(1033, 12); w.u(77, 12);
    const char* parts[] = {"LEIAR25.R3      NONE", nullptr, "SN1234", "LEICA GR50", "4.31", "RS999"};
    auto put = [&](const char* s) { w.u(std::strlen(s), 8); for (const char* c = s; *c; c++) w.u((uint8_t)*c, 8); };
    put(parts[0]); w.u(3, 8); put(parts[2]); put(parts[3]); put(parts[4]); put(parts[5]);
    bool ok; const Message m = decodeFrame(w.b, ok);
    CHECK(ok && m.kind == MsgKind::Antenna && m.antenna.stationId == 77 && m.antenna.setupId == 3);
    CHECK(m.antenna.antenna == parts[0] && m.antenna.antennaSerial == "SN1234" && m.antenna.receiver == "LEICA GR50" && m.antenna.firmware == "4.31" && m.antenna.receiverSerial == "RS999");
}

static void test1230() {
    BW w; w.u(1230, 12); w.u(5, 12); w.u(0, 1); w.u(0, 3); w.u(0xB, 4); w.s(50, 16); w.s(-32768, 16); w.s(-10, 16);
    bool ok; const Message m = decodeFrame(w.b, ok);
    CHECK(ok && m.kind == MsgKind::GloBias && m.bias.mask == 0xB);
    NEAR(m.bias.l1ca, 1.0, 1e-9); CHECK(std::isnan(m.bias.l1p));                      // L1 P is not in the mask
    CHECK(std::isnan(m.bias.l2ca));                                                   // 0x8000 is the invalid pattern
    NEAR(m.bias.l2p, -0.2, 1e-9);
}

// MSM test encoder: ns satellites 1..ns, signals sigIds, every cell present, values derived from the indices
static std::vector<uint8_t> encodeMsm(int type, int level, bool glo, int ns, const std::vector<int>& sigIds, uint32_t epoch30) {
    BW w; w.u(type, 12); w.u(3210, 12); w.u(epoch30, 30); w.u(0, 1); w.u(3, 3); w.u(0, 7); w.u(0, 2); w.u(0, 2); w.u(0, 1); w.u(0, 3);
    uint64_t sm = 0; for (int i = 0; i < ns; i++) sm |= 1ull << (63 - i);
    w.u(sm, 64);
    uint32_t gm = 0; for (int id : sigIds) gm |= 1u << (32 - id);
    w.u(gm, 32);
    const int ng = (int)sigIds.size();
    for (int i = 0; i < ns * ng; i++) w.u(1, 1);
    const int nc = ns * ng;
    for (int i = 0; i < ns; i++) w.u(70 + i, 8);                                    // rough range integer ms
    if (level == 7) for (int i = 0; i < ns; i++) w.u(glo ? 7 + (i % 4) : 15, 4);     // GLONASS: channel + 7
    for (int i = 0; i < ns; i++) w.u(100 * i + 3, 10);
    if (level == 7) for (int i = 0; i < ns; i++) w.s(-50 + i, 14);
    for (int c = 0; c < nc; c++) w.s(level == 7 ? 1000 * (c + 1) : 100 * (c + 1), level == 7 ? 20 : 15);
    for (int c = 0; c < nc; c++) w.s(level == 7 ? -2000 * (c + 1) : 3000 * (c + 1), level == 7 ? 24 : 22);
    for (int c = 0; c < nc; c++) w.u(level == 7 ? 100 : 5, level == 7 ? 10 : 4);
    for (int c = 0; c < nc; c++) w.u(c & 1, 1);
    for (int c = 0; c < nc; c++) w.u(level == 7 ? 16 * 45 + 8 : 42, level == 7 ? 10 : 6);
    if (level == 7) for (int c = 0; c < nc; c++) w.s(200 * (c + 1), 15);
    return w.b;
}

static void testMsm() {
    const double ms = kC / 1000.0;
    for (int level : {4, 7}) {
        const std::vector<int> sigs = {2, 15, 23};                                  // GPS 1C, 2S, 5Q
        bool ok; const Message m = decodeFrame(encodeMsm(level == 4 ? 1074 : 1077, level, false, 3, sigs, 345600123), ok);
        CHECK(ok && m.kind == MsgKind::Obs);
        const ObsEpoch& o = m.obs;
        CHECK(o.sys == Sys::GPS && o.msm == level && o.stationId == 3210 && o.iods == 3 && o.sats.size() == 3);
        NEAR(o.towMs, 345600123, 0);
        for (int i = 0; i < 3; i++) {
            const ObsSat& s = o.sats[(size_t)i];
            CHECK(s.prn == i + 1 && s.sig.size() == 3);
            const double rough = (70 + i + (100 * i + 3) / 1024.0) * ms;
            NEAR(s.roughRangeM, rough, 1e-3);
            if (level == 7) NEAR(s.roughRateMps, -50.0 + i, 1e-9); else CHECK(std::isnan(s.roughRateMps));
            for (int j = 0; j < 3; j++) {
                const ObsSignal& g = s.sig[(size_t)j];
                const int c = i * 3 + j;
                CHECK(g.sigId == sigs[(size_t)j]);
                const double pr = level == 7 ? 1000.0 * (c + 1) * std::ldexp(1.0, -29) : 100.0 * (c + 1) * std::ldexp(1.0, -24);
                const double cp = level == 7 ? -2000.0 * (c + 1) * std::ldexp(1.0, -31) : 3000.0 * (c + 1) * std::ldexp(1.0, -29);
                NEAR(g.pseudorangeM, rough + pr * ms, 1e-3);
                NEAR(g.phaseRangeM, rough + cp * ms, 1e-3);
                NEAR(g.cn0, level == 7 ? 45.5 : 42.0, 1e-9);
                NEAR(g.lockMs, level == 7 ? 144.0 : 512.0, 1e-9);                 // DF407 100: (100 - 96) * 4 + 128; DF402 5: 32 << 4
                CHECK(g.halfCycle == ((c & 1) != 0));
                if (level == 7) { NEAR(g.rangeRateMps, -50.0 + i + 0.0001 * 200 * (c + 1), 1e-9); NEAR(g.dopplerHz, -g.rangeRateMps * g.freqHz / kC, 1e-6); }
                else CHECK(std::isnan(g.dopplerHz));
            }
        }
        CHECK(std::string(o.sats[0].sig[0].code) == "1C" && std::string(o.sats[0].sig[1].code) == "2S" && std::string(o.sats[0].sig[2].code) == "5Q");
        NEAR(o.sats[0].sig[0].freqHz, 1575.42e6, 1); NEAR(o.sats[0].sig[2].freqHz, 1176.45e6, 1);
    }
    // GLONASS MSM7: day of week in the epoch, channel from the extended info, G1 and G2 carriers shifted by the channel
    bool ok; const Message m = decodeFrame(encodeMsm(1087, 7, true, 4, {2, 8, 11}, (3u << 27) | 43200000u), ok);
    CHECK(ok && m.obs.sys == Sys::GLO && m.obs.glonassDow == 3);
    NEAR(m.obs.towMs, 43200000, 0);
    for (int i = 0; i < 4; i++) {
        const ObsSat& s = m.obs.sats[(size_t)i];
        CHECK(s.glonassChannel == i % 4);
        NEAR(s.sig[0].freqHz, 1602.0e6 + (i % 4) * 562500.0, 1); NEAR(s.sig[1].freqHz, 1246.0e6 + (i % 4) * 437500.0, 1);
        NEAR(s.sig[2].freqHz, 1202.025e6, 1); CHECK(std::string(s.sig[2].code) == "3I");
    }
    // limits: more than 64 cells, no satellites
    const auto big = encodeMsm(1077, 7, false, 30, {2, 15, 23}, 0);   // 90 cells
    decodeFrame(big, ok); CHECK(!ok);
}

static void testSignalTables() {
    char c[4]; double f;
    CHECK(msmSignal(Sys::BDS, 2, c, f) && std::string(c) == "2I" && std::fabs(f - 1561.098e6) < 1);
    CHECK(msmSignal(Sys::BDS, 8, c, f) && std::string(c) == "6I" && std::fabs(f - 1268.52e6) < 1);
    CHECK(msmSignal(Sys::BDS, 14, c, f) && std::string(c) == "7I" && std::fabs(f - 1207.14e6) < 1);
    CHECK(msmSignal(Sys::QZS, 9, c, f) && std::string(c) == "6S");
    CHECK(msmSignal(Sys::GAL, 14, c, f) && std::string(c) == "7I" && std::fabs(f - 1207.14e6) < 1);
    CHECK(msmSignal(Sys::GAL, 18, c, f) && std::string(c) == "8I" && std::fabs(f - 1191.795e6) < 1);
    CHECK(msmSignal(Sys::GLO, 2, c, f, 0) && std::fabs(f - 1602e6) < 1);
    CHECK(msmSignal(Sys::GLO, 11, c, f) && std::fabs(f - 1202.025e6) < 1);          // CDMA: no channel needed
    CHECK(!msmSignal(Sys::GPS, 1, c, f) && !msmSignal(Sys::BDS, 5, c, f));
    NEAR(lockTimeMs7(63), 63, 0); NEAR(lockTimeMs7(64), 64, 0); NEAR(lockTimeMs7(96), 128, 0); NEAR(lockTimeMs7(704), 67108864, 0);
    NEAR(lockTimeMs4(0), 0, 0); NEAR(lockTimeMs4(1), 32, 0); NEAR(lockTimeMs4(15), 524288, 0);
}

static void testStream() {
    std::mt19937 rng(5);
    Decoder d; std::vector<Message> out;
    std::vector<uint8_t> noise(20000);
    for (auto& b : noise) b = (uint8_t)rng();
    d.feed(noise.data(), noise.size(), out);                                         // never crashes; chance frames fail their CRC
    CHECK(out.empty());
    for (int t = 0; t < 300; t++) {                                                  // random payloads in valid frames: decode must not crash
        std::vector<uint8_t> p((size_t)(2 + rng() % 200));
        for (auto& b : p) b = (uint8_t)rng();
        const int type = (int)(rng() % 7);
        const int ty[] = {1005, 1019, 1020, 1033, 1077, 1127, 1230};
        p[0] = (uint8_t)(ty[type] >> 4); p[1] = (uint8_t)((p[1] & 0x0F) | ((ty[type] & 15) << 4));
        const auto f = frame(p);
        d.feed(f.data(), f.size(), out);
    }
    // a frame split into every possible two pieces, with garbage before it
    BW w; w.u(1005, 12); w.u(1, 12); w.u(0, 6); w.u(0, 4); w.s(1000000, 38); w.u(0, 2); w.s(2000000, 38); w.u(0, 2); w.s(3000000, 38);
    const auto f = frame(w.b);
    for (size_t cut = 0; cut <= f.size(); cut++) {
        Decoder e; std::vector<Message> o;
        const uint8_t junk[] = {0x00, 0xD3, 0xFF, 0x12};
        e.feed(junk, 4, o); e.feed(f.data(), cut, o); e.feed(f.data() + cut, f.size() - cut, o);
        CHECK(o.size() == 1);
    }
    std::vector<uint8_t> bad = f; bad[8] ^= 0x10;
    Decoder e; std::vector<Message> o; e.feed(bad.data(), bad.size(), o);
    CHECK(o.empty() && e.stats().crcErrors >= 1);
}

static void testRealStation() {
    const auto d = readFile("tests/data/gnss/rtklib_testglo_1005.rtcm3");
    CHECK(d.size() > 3000);
    Decoder dec; std::vector<Message> out;
    dec.feed(d.data(), d.size(), out);
    CHECK(dec.stats().crcErrors == 0 && dec.stats().badPayload == 0);
    int st = 0, gps = 0, glo = 0;
    for (const Message& m : out) {
        if (m.kind == MsgKind::Station) {
            st++;
            const double r = std::sqrt(m.station.x * m.station.x + m.station.y * m.station.y + m.station.z * m.station.z);
            CHECK(r > 6.3e6 && r < 6.4e6);                                           // on the Earth's surface
        }
        if (m.kind == MsgKind::Kepler) { gps++; CHECK(m.kepler.sqrtA > 5100 && m.kepler.sqrtA < 5200 && m.kepler.e >= 0 && m.kepler.e < 0.05 && m.kepler.prn >= 1 && m.kepler.prn <= 32); }
        if (m.kind == MsgKind::Glonass) { glo++; CHECK(m.glonass.channel >= -7 && m.glonass.channel <= 6 && m.glonass.prn >= 1 && m.glonass.prn <= 24); }
    }
    CHECK(st == 2 && gps == 2 && glo == 2);
}

static void testRealMsm7() {
    const auto d = readFile("tests/data/gnss/rtklib_gmsd7_msm7.rtcm3");
    CHECK(d.size() > 40000);
    Decoder dec; std::vector<Message> out;
    for (size_t i = 0; i < d.size(); i += 777) dec.feed(d.data() + i, std::min<size_t>(777, d.size() - i), out);   // arbitrary split
    CHECK(dec.stats().crcErrors == 0 && dec.stats().badPayload == 0);
    int epochs[5] = {0, 0, 0, 0, 0}, ant = 0, kep = 0, glo = 0, rxNamed = 0;
    size_t cells = 0, unmapped = 0;
    bool seenUnmapped[5][33] = {};
    size_t sats[5] = {0, 0, 0, 0, 0};
    for (const Message& m : out) {
        if (m.kind == MsgKind::Antenna) { ant++; if (!m.antenna.receiver.empty()) rxNamed++; }   // the antenna text may be empty on a real station
        if (m.kind == MsgKind::Kepler) kep++;
        if (m.kind == MsgKind::Glonass) glo++;
        if (m.kind != MsgKind::Obs) continue;
        const ObsEpoch& o = m.obs;
        const int si = (int)o.sys;
        epochs[si]++; sats[si] += o.sats.size();
        CHECK(o.msm == 7 && o.stationId >= 0 && !o.sats.empty());
        for (const ObsSat& s : o.sats) {
            CHECK(std::isnan(s.roughRangeM) || (s.roughRangeM > 1.8e7 && s.roughRangeM < 4.3e7));   // MEO to the BeiDou and QZSS geosynchronous satellites
            for (const ObsSignal& g : s.sig) {
                cells++;
                if (g.code[0] == 0) { unmapped++; seenUnmapped[si][g.sigId & 31] = true; }   // an id the table does not know
                if (!std::isnan(g.pseudorangeM)) CHECK(g.pseudorangeM > 1.8e7 && g.pseudorangeM < 4.3e7);
                CHECK(g.cn0 >= 0 && g.cn0 < 64);
            }
        }
    }
    CHECK(ant == 5 && kep == 3 && glo == 3 && rxNamed >= 1);
    for (int a = 0; a < 5; a++) for (int b = 0; b < 33; b++) if (seenUnmapped[a][b]) std::printf("note: system %d signal id %d has no code in the table\n", a, b);
    CHECK(cells > 1000 && unmapped * 20 < cells);   // nearly every cell maps to a code
    CHECK(epochs[(int)Sys::GPS] == 43 && epochs[(int)Sys::GLO] == 43 && epochs[(int)Sys::QZS] == 43 && epochs[(int)Sys::BDS] == 43);
    CHECK(sats[(int)Sys::GPS] >= 43 * 3 && sats[(int)Sys::GLO] >= 43 * 3 && sats[(int)Sys::BDS] >= 43 * 3);
    std::printf("real MSM7: %d GPS, %d GLO, %d QZS, %d BDS epochs, %zu GPS sats in total\n", epochs[0], epochs[1], epochs[3], epochs[4], sats[0]);
}

int main() {
    testCrc(); test1005(); test1019(); test1033(); test1230(); testMsm(); testSignalTables(); testStream(); testRealStation(); testRealMsm7();
    if (fails) { std::printf("%d failures\n", fails); return 1; }
    std::printf("gnss_rtcm ok\n");
    return 0;
}

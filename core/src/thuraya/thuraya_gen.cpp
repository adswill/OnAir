// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Thuraya (GMR-1) test signal. See thuraya_gen.h.
#include "dect2/thuraya/thuraya_gen.h"
#include "dect2/thuraya/gmr1_l1.h"
#include "dect2/thuraya/gmr1_phy.h"
#include "dect2/thuraya/nb_ntn.h"
#include "dect2/nr/nr_phy.h"
#include "dect2/dsp/exact_resampler.h"
#include "dect2/dsp/gen_util.h"
#include "dect2/dsp/rrc.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <deque>
#include <random>
#include <string>

namespace dect2 {

using namespace gmr1;

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr int kFrameSamples = kFrameSyms * kSps;
constexpr int kSlotSamples = kSlotSyms * kSps;
constexpr int64_t kFn0 = 123456;   // the frame number of frame 0 (a multiple of 64: frame F has SIRFN F mod 64)

struct Bw {   // MSB-first bit writer into octets
    uint8_t* o; int pos = 0;
    explicit Bw(uint8_t* p) : o(p) {}
    void u(unsigned v, int w) { for (int i = w - 1; i >= 0; i--, pos++) if ((v >> i) & 1) o[pos >> 3] |= (uint8_t)(0x80 >> (pos & 7)); }
    void s(int v, int w) { u((unsigned)v & ((1u << w) - 1), w); }
};

unsigned westTenths(double east) { double w = -east; while (w < 0) w += 360; return (unsigned)std::lround(w * 10) % 3600; }

void header(Bw& w, bool type1) { w.u(0, 4); w.u(type1 ? 1 : 0, 1); w.u(0, 2); w.u(0, 1); }

void seg1A(Bw& w, unsigned access = 0) {
    w.u(1, 3); w.u(2, 4);           // class 2 / 3 versions
    w.u(0, 5); w.s(0, 6); w.s(0, 8);
    w.u(3, 2); w.u(access, 16); w.u(0, 1);   // access classes (0: every class allowed; a set bit bars a class)
    w.u(4, 4); w.u(0, 1); w.u(0, 1); w.u(1, 1); w.u(0, 1); w.u(0, 11);   // GBCH present
}

// the GBCH message sent in the frame pair starting at even frame number fn (04.008 clause 10.1.46, table 4.4): 32 messages, 64 frames
void gbchMessage(int64_t fn, uint8_t o[14]) {
    std::memset(o, 0, 14);
    Bw w(o);
    const int msg = (int)((fn / 2) % 32);
    w.u(0, 1); w.u(1, 2); w.u((unsigned)msg, 5);
    const double tow = kThurayaGenGpsTow0 + (double)(fn - kFn0) * 0.04;
    auto t40 = [&](double t) { w.u((unsigned)t, 20); w.u((unsigned)std::lround((t - std::floor(t)) * 1048576) & 0xFFFFF, 20); };
    auto prn = [&](int slot) { w.u(slot < 8 ? (unsigned)kThurayaGenGpsPrn[slot] : 0u, 6); };   // slot 0 - 11
    auto vis = [&](int first, int n) { for (int i = 0; i < n; i++) prn((first + i - 1) % 12); };
    auto dop = [&](int first, int n) { for (int i = 0; i < n; i++) { const int k = (first + i - 1) % 12; w.s(k < 8 ? 7 * k - 20 : 0, 8); } };
    auto cph = [&](int first, int n) { for (int i = 0; i < n; i++) { const int k = (first + i - 1) % 12; w.s(k < 8 ? (k + 1) * 100000 - 400000 : 0, 22); } };
    if (msg >= 4 && (msg < 16 || msg >= 20)) {
        const int k = msg < 16 ? msg - 4 : msg - 20 + 12, sat = k / 2;
        const double r = 26560e3, la = (-50 + 14 * sat) * 3.14159265358979 / 180, lo = (20 + 40 * sat) * 3.14159265358979 / 180;
        const double x = sat < 8 ? r * std::cos(la) * std::cos(lo) : 0, y = sat < 8 ? r * std::cos(la) * std::sin(lo) : 0, z = sat < 8 ? r * std::sin(la) : 0;
        if (k % 2 == 0) {
            w.s((int)std::lround(x / 4), 24); w.s((1000 + 100 * sat) * 32, 18); w.s(3, 8);
            w.s((int)std::lround(y / 4), 24); w.s(-2000 * 32, 18); w.s(-2, 8);
        } else {
            w.s(40, 13); w.s(-25, 13); w.s((int)std::lround(z / 4), 24); w.s(2500 * 32, 18); w.s(12, 13); w.s(1, 8); w.s(5, 11);
        }
        o[13] >>= 4;
        return;
    }
    switch (msg) {
    case 0: case 16: t40(tow); t40(kThurayaGenGpsTow0); w.u(0, 1); w.u((unsigned)(fn & 0x7FFFF), 19); break;
    case 1: vis(1, 10); dop(1, 5); break;
    case 17: vis(7, 6); vis(1, 4); dop(7, 5); break;
    case 2: dop(6, 7); cph(1, 2); break;
    case 3: vis(11, 2); cph(3, 4); break;
    case 18: dop(12, 1); dop(1, 6); cph(7, 2); break;
    case 19: vis(5, 2); cph(9, 4); break;
    default: break;
    }
    o[13] >>= 4;   // 108 bits: the last four go in octet 14's low half, where layer 1 takes them
}

void neighbour(Bw& w, int arfcn, int stn, int rel) { w.u((unsigned)arfcn, 11); w.u((unsigned)stn, 5); w.u((unsigned)rel, 3); }

// one of the eight system information blocks of the rotation
void siBlock(int idx, int64_t fn, uint8_t out[24], int lac = kThurayaGenLac, int satLatTenths = 0, unsigned access = 0) {
    std::memset(out, 0, 24);
    Bw w(out);
    switch (idx % 8) {
    case 0: {   // type 1: 1A + 3A
        header(w, true); seg1A(w, access);
        w.u(0, 1); w.u(0, 4);
        const int mcc = kThurayaGenMcc, mnc = kThurayaGenMnc;
        w.u((unsigned)(((mcc / 10) % 10) << 4 | (mcc / 100)), 8);
        w.u((unsigned)(15 << 4 | (mcc % 10)), 8);
        w.u((unsigned)((mnc % 10) << 4 | (mnc / 10)), 8);
        w.u((unsigned)lac >> 8, 8); w.u((unsigned)lac & 255, 8);
        w.u(1, 2); w.u(0, 4);
        w.s(satLatTenths, 8); w.u(westTenths(kThurayaGenSatLonEast), 12); w.s(0, 16);
        w.s((int)std::lround(kThurayaGenBeamLat * 10), 11); w.u(westTenths(kThurayaGenBeamLonEast), 12);
        w.u(5, 6);
        break;
    }
    case 1: case 5: {   // type 2: 2A
        header(w, false);
        w.u(1, 1); w.u(0, 1);   // "10"
        w.u(0, 4);
        w.u(1, 3); w.u(0, 4); w.u(0, 5);
        w.u((unsigned)((fn / 64) % 8192), 13); w.u((unsigned)((fn / 16) % 4), 2); w.u((unsigned)((fn / 8) % 2), 1);
        w.u(10, 5); w.u(6, 4); w.u(1, 2); w.u(0x55, 8); w.u(3, 5); w.u(2, 2);
        w.u(1, 1); w.u(0, 1); w.u(0, 1);
        neighbour(w, 466, 0, 1); neighbour(w, 490, 0, 2); neighbour(w, 502, 0, 3);
        break;
    }
    case 2: {   // type 1: 1A + 3I
        header(w, true); seg1A(w, access);
        w.u(0, 1); w.u(9, 4);
        w.u(0, 2); w.u(1, 4); w.u((unsigned)kThurayaGenBcchArfcn, 11); w.u(0, 5);
        w.u(30, 8); w.u(50, 8); w.u(60, 8); w.u(20, 8); w.u(1, 1);   // almanac on the PCH
        w.u(10, 8); w.u(2, 3); w.u(40, 8); w.u(20, 8); w.u(50, 8); w.u(10, 8); w.u(10, 8); w.u(0, 1); w.u(1, 2);
        break;
    }
    case 3: {   // type 2: 2B
        header(w, false);
        w.u(1, 1); w.u(0, 1); w.u(1, 4);
        neighbour(w, 514, 0, 4); neighbour(w, 2047, 31, 7); neighbour(w, 442, 0, 5);
        break;
    }
    case 4: {   // type 1: 1A + 3J
        header(w, true); seg1A(w, access);
        w.u(0, 1); w.u(10, 4);
        const double off[6][2] = {{2.1, 0.0}, {1.0, 1.9}, {-1.0, 1.9}, {-2.1, 0.0}, {-1.0, -1.9}, {1.0, -1.9}};
        for (auto& o : off) { w.s((int)std::lround(o[0] * 10), 9); w.s((int)std::lround(-o[1] * 10), 9); }
        break;
    }
    case 6: {   // type 2: 4A
        header(w, false);
        w.u(1, 1); w.u(1, 1); w.u(0, 1); w.u(0, 4);
        w.u(36, 8);
        break;
    }
    case 7: {   // type 2: 4C
        header(w, false);
        w.u(1, 1); w.u(1, 1); w.u(0, 1); w.u(2, 4);
        for (int i = 0; i < 6; i++) w.u((unsigned)(40 + i), 7);
        for (int i = 0; i < 3; i++) w.u((unsigned)(10 + 10 * i), 6);
        for (int i = 0; i < 8; i++) w.u((unsigned)(3 + i), 5);
        for (int i = 0; i < 3; i++) w.u((unsigned)(4 + i), 4);
        break;
    }
    }
}

void ccchPaging(uint8_t o[24], std::mt19937& rng) {
    for (int i = 0; i < 24; i++) o[i] = 0x2B;
    o[0] = (uint8_t)((19 << 2) | 1); o[1] = 0x06; o[2] = 0x21; o[3] = 0;
    for (int i = 4; i < 20; i++) o[i] = (uint8_t)rng();   // two identities (random: nothing real)
}

// the GPS almanac sent in unused paging slots (ICD-GPS-200 almanac pages: subframe 5 pages 1 and 2 = PRN 1 and 2, page 25 = reference time)
uint32_t almanacWord(int idx) {   // idx 0 - 23: page (0, 1, 2 = subframe 5 pages 1, 2, 25), word 3 - 10
    const int pg = idx / 8, wd = idx % 8;
    uint8_t b[24] = {};
    Bw w(b);
    if (pg < 2) {
        const auto& a = kThurayaGenAlmanac[pg];
        w.u(1, 2); w.u((unsigned)(pg + 1), 6); w.u((unsigned)std::lround(a.e * 2097152), 16);
        w.u((unsigned)(a.toaSec >> 12), 8); w.s((int)std::lround((a.inclDeg / 180 - 0.3) * 524288), 16);
        w.s((int)std::lround(a.omegaDotSc * std::ldexp(1.0, 38)), 16); w.u(0, 8);
        w.u((unsigned)std::lround(a.sqrtA * 2048), 24);
        w.s((int)std::lround(a.omega0Sc * 8388608), 24); w.s((int)std::lround(a.argPerigeeSc * 8388608), 24); w.s((int)std::lround(a.m0Sc * 8388608), 24);
        const int af0 = (int)std::lround(a.af0 * 1048576) & 0x7FF;
        w.u((unsigned)(af0 >> 3), 8); w.s(3, 11); w.u((unsigned)(af0 & 7), 3); w.u(0, 2);
    } else {
        w.u(1, 2); w.u(51, 6); w.u((unsigned)(kThurayaGenAlmanac[0].toaSec >> 12), 8); w.u(kThurayaGenAlmanacWeek, 8);
    }
    return (uint32_t)b[3 * wd] << 16 | (uint32_t)b[3 * wd + 1] << 8 | b[3 * wd + 2];
}

// PAGING REQUEST TYPE 3: one terminal (random identity) and three GPS almanac words (TMSI availability mask 0001)
void ccchPaging3(uint8_t o[24], std::mt19937& rng, int& almIdx) {
    o[0] = (uint8_t)((23 << 2) | 1); o[1] = 0x06; o[2] = 0x24; o[3] = 0x10;
    for (int i = 4; i < 8; i++) o[i] = (uint8_t)rng();
    for (int k = 0; k < 3; k++) {
        const int idx = almIdx++ % 24, pg = idx / 8;
        const uint32_t v = almanacWord(idx);
        uint8_t* w = o + 8 + 5 * k;
        w[0] = (uint8_t)((pg < 2 ? pg + 1 : 25) << 3 | (idx % 8));
        w[1] = (uint8_t)(v >> 16); w[2] = (uint8_t)(v >> 8); w[3] = (uint8_t)v;
        w[4] = 0x80;   // subframe 5, cutover 0
    }
    o[23] = 0;   // paging information of the one terminal
}

void ccchAssignment(uint8_t o[24], int arfcn, int tn, int ct) {
    for (int i = 0; i < 24; i++) o[i] = 0x2B;
    o[0] = (uint8_t)((18 << 2) | 1); o[1] = 0x06; o[2] = 0x3F;
    o[3] = 0x00;                       // MES information flag: channel assigned
    o[4] = (uint8_t)(1 << 5 | 3); o[5] = 0x21;   // request reference
    o[6] = 0x12; o[7] = 0x34;          // GPS discriminator
    const int kab = 5, rxtn = tn, txtn = (tn + 8) % 24;
    o[8] = (uint8_t)(kab << 2 | (rxtn >> 3));
    o[9] = (uint8_t)((rxtn & 7) << 5 | (arfcn >> 6));
    o[10] = (uint8_t)((arfcn & 63) << 2 | (txtn >> 3));
    o[11] = (uint8_t)((txtn & 7) << 5 | ct);
    o[12] = 0x80; o[13] = 40;          // timing offset valid, 40
    o[14] = 0x80 | 0; o[15] = (uint8_t)(12 << 3);   // frequency offset valid, 12 Hz
}

// IMMEDIATE ASSIGNMENT REJECT TYPE 1 (04.008 10.1.20.1): request reference, GPS discriminator, reject cause (11.5.2.56), the wait only
// with "lack of resources", three more terminals' references and waits, idle mode position update information (11.5.2.54), and with a
// redirect a BCCH carrier (11.5.2.55) and an MSC id (11.5.2.100). kind 0: lack of resources, 1: invalid position for the spot beam,
// 2: redirect to another satellite's carrier
void ccchReject(uint8_t o[24], int kind) {
    for (int i = 0; i < 24; i++) o[i] = 0x2B;
    o[1] = 0x06; o[2] = 0x3A; o[3] = 0; o[4] = 0x23; o[5] = 0x11; o[6] = 0x5A;
    const int cause = kind == 0 ? 0x00 : kind == 1 ? 0x12 : 0x17;
    const bool bcch = kind == 2;
    o[7] = (uint8_t)((cause << 2) | (bcch ? 1 : 0));
    int p = 8;
    if (cause == 0) o[p++] = 15;
    for (int k = 0; k < 3; k++) { o[p++] = 0; o[p++] = 0x23; o[p++] = 0; }   // the other terminals' parts: the first one repeated
    o[p++] = (uint8_t)(10 << 1); o[p++] = 60;                                 // position updates: 10 km or 60 minutes
    if (bcch) { const int a = 480; o[p++] = (uint8_t)(a >> 3); o[p++] = (uint8_t)(((a & 7) << 5) | 0x10); }   // on another satellite
    if (cause == 0x17) o[p++] = (uint8_t)(5 << 2);                             // MSC 5
    o[0] = (uint8_t)(((p - 1) << 2) | 1);                                    // L2 pseudo length: everything after it
}

// POSITION VERIFICATION NOTIFY (10.1.20.4): reference, discriminator, position display (a made-up region name, flag 2 = 7-bit text)
void ccchPositionOk(uint8_t o[24]) {
    for (int i = 0; i < 24; i++) o[i] = 0x2B;
    o[1] = 0x06; o[2] = 0x39; o[3] = 0; o[4] = 0x31; o[5] = 0x22; o[6] = 0x6B;
    o[7] = 0x20;
    for (int i = 8; i < 18; i++) o[i] = 0x41;
    o[18] = 0x78; o[19] = (uint8_t)(10 << 1); o[20] = 60;
    o[0] = (uint8_t)((20 << 2) | 1);
}

// GSM 7-bit packing (the characters used are all in the basic set at their ASCII codes)
std::vector<uint8_t> pack7(const std::string& s, int nOct) {
    std::vector<uint8_t> o((size_t)nOct, 0);
    for (size_t i = 0; i < s.size(); i++) {
        const unsigned v = (unsigned)s[i] & 0x7F;
        const size_t bit = i * 7;
        const size_t byte = bit / 8, sh = bit % 8;
        if (byte < o.size()) o[byte] |= (uint8_t)(v << sh);
        if (sh > 1 && byte + 1 < o.size()) o[byte + 1] |= (uint8_t)(v >> (8 - sh));
    }
    return o;
}

std::vector<uint8_t> cbchPage(int page, int pages) {
    std::string text = page == 1 ? "OnAir SDR Thuraya test signal: cell broadcast page one. Nothing here is real."
                                 : "Page two of the test cell broadcast. Weather: clear skies, 31 C.";
    text.resize(93, '\r');
    std::vector<uint8_t> p(88, 0);
    p[0] = 0x40; p[1] = 0x01;                 // serial
    p[2] = 0x00; p[3] = 0x32;                 // message identifier 50
    p[4] = 0x0F;                              // GSM 7-bit, language unspecified
    p[5] = (uint8_t)(page << 4 | pages);
    const auto t = pack7(text, 82);
    std::copy(t.begin(), t.end(), p.begin() + 6);
    return p;
}

// LAPSat I frame (format type A) carrying one layer 3 message, padded to n octets
std::vector<uint8_t> lapsat(int sapi, int pd, int mt, const std::vector<uint8_t>& body, size_t n) {
    std::vector<uint8_t> o(n, 0x2B);
    o[0] = (uint8_t)(0x80 | (sapi << 2));     // LFI: length octet present
    o[1] = 0x00; o[2] = 0x00;                 // I frame, N(S) = N(R) = 0
    o[3] = (uint8_t)(2 + body.size());
    o[4] = (uint8_t)pd; o[5] = (uint8_t)mt;
    for (size_t i = 0; i < body.size() && 6 + i < n; i++) o[6 + i] = body[i];
    return o;
}

Bits randomBits(int n, std::mt19937& rng) { Bits b((size_t)n); for (auto& v : b) v = (uint8_t)(rng() & 1); return b; }

Bits nt3FacchBits(const Bits& e96) {
    Bits eb(104, 0);
    for (int j = 0, q = 0; j < 104; j++) { if (j >= 22 && j < 30) continue; eb[(size_t)j] = e96[(size_t)q++]; }
    return eb;
}

Bits ntnBits(const Bits& x, int ebits) {
    // e = y(0..51), status 4, y(52..); y = x(0..51), SACCH 10, x(52..)
    Bits y;
    for (size_t j = 0; j < x.size(); j++) { if (j == 52) for (int k = 0; k < 10; k++) y.push_back(0); y.push_back(x[j]); }
    Bits e;
    for (size_t j = 0; j < y.size(); j++) { if (j == 52) for (int k = 0; k < 4; k++) e.push_back(0); e.push_back(y[j]); }
    e.resize((size_t)ebits);
    return e;
}

struct Carrier {
    int arfcn = 0;
    double offHz = 0;
    std::vector<cf> frame;                 // the frame being built (93.6 kHz)
    std::vector<ExactResampler> stages;
    std::vector<cf32> outBuf;              // at the output rate
    size_t outPos = 0;
    cf32 rot{1.f, 0.f};
};

class ThurayaSynth : public ModeSynth {
public:
    ThurayaSynth(const SynthConfig& cfg, double rate) : rate_(rate), cfg_(cfg), noise_(7), rng_(12345) {
        scenario_ = std::clamp(cfg.modeOpt[0], 0, 3);
        inclined_ = cfg.modeOpt[2] != 0;
        access_ = (unsigned)cfg.modeOpt[3] & 0xFFFF;
        nbIot_ = std::clamp(cfg.modeOpt[4], 0, 2);
        nr_ = cfg.modeOpt[5] != 0;
        unk_ = cfg.modeOpt[6] != 0;
        bach_ = cfg.modeOpt[7] != 0;
        packet_ = cfg.modeOpt[8] != 0;
        const int bOff = cfg.modeOpt[1] ? cfg.modeOpt[1] : -2;
        const int base = 480;
        struct Plan { int off; int role; };
        std::vector<Plan> plan = {{bOff, 0}};
        if (scenario_ == 0) { plan.push_back({5, 1}); plan.push_back({12, 2}); plan.push_back({-9, 3}); }
        if (scenario_ == 3) plan.push_back({kThurayaGenBcchArfcn2 - base, 4});   // a second spot beam
        if (packet_) plan.push_back({kThurayaGenPacketArfcn - base, 5});        // a packet data carrier (16APSK bursts)
        const double lim = rate / 2 - 45e3;
        for (auto& p : plan) {
            const double off = p.off * kChanSpacing;
            if (std::fabs(off) > lim && p.role != 0) continue;
            Carrier c;
            c.arfcn = base + p.off;
            c.offHz = std::fabs(off) > lim ? 0.0 : off;
            if (p.role == 0 && c.offHz == 0) c.arfcn = base;
            // stages of at most 4x up to the output rate
            double r = kChanRate;
            while (r * 4 < rate) { ExactResampler s; s.configure(r, r * 4, 8); c.stages.push_back(s); r *= 4; }
            // sroPpm: the receiver's sample clock runs that much fast (its samples come closer together in time: more of them per symbol)
            ExactResampler s; s.configure(r, rate * (1 + cfg.sroPpm * 1e-6), 8); c.stages.push_back(s);
            if (p.role == 4) c.outBuf.assign((size_t)std::lround(0.0137 * rate), cf32());   // its frames start 13.7 ms later
            roles_.push_back(p.role);
            carriers_.push_back(std::move(c));
        }
        // per carrier Es/N0: the signal power per sample is amp^2, the symbol energy amp^2 / 23400, the noise density 2 sigma^2 / rate
        const double lin = std::pow(10.0, cfg.snrDb / 10);
        double amp = 0.12;
        double sigma = cfg.snrDb < -100 ? 0 : std::sqrt(amp * amp * rate / (kSymRate * lin) / 2);
        if (sigma > 0.2) { amp *= 0.2 / sigma; sigma = 0.2; }
        amp_ = (float)amp; sigma_ = (float)sigma;
    }
    double sampleRate() const override { return rate_; }
    void generate(cf32* out, size_t n) override {
        std::fill(out, out + n, cf32());
        if (scenario_ != 2) {
            for (size_t ci = 0; ci < carriers_.size(); ci++) {
                Carrier& c = carriers_[ci];
                while (c.outBuf.size() - c.outPos < n) nextFrame();
                const double w = 2 * kPi * (c.offHz + cfg_.cfoHz) / rate_;
                const cf32 step((float)std::cos(w), (float)std::sin(w));
                for (size_t i = 0; i < n; i++) { out[i] += c.outBuf[c.outPos + i] * c.rot * amp_; c.rot *= step; }
                c.rot /= std::abs(c.rot);
                c.outPos += n;
                if (c.outPos > 1 << 20) { c.outBuf.erase(c.outBuf.begin(), c.outBuf.begin() + (long)c.outPos); c.outPos = 0; }
            }
        }
        if (nbIot_) addNbIot(out, n);
        if (nr_) addNr(out, n);
        if (unk_) addUnknown(out, n);
        if (sigma_ > 0.f) {
            // the shared noise table, turned by a new random frequency every 4096 samples: read from a table alone, the averaged spectrum keeps
            // the table's own ripple (a few per cent per bin), which real noise does not have
            noiseBuf_.assign(n, cf(0.f, 0.f));
            noise_.add(noiseBuf_.data(), n, sigma_);
            for (size_t i = 0; i < n; i++) {
                if (noiseLeft_ == 0) {
                    const double th = std::uniform_real_distribution<double>(-3.14159265358979, 3.14159265358979)(noiseRng_);
                    noiseStep_ = cf((float)std::cos(th), (float)std::sin(th));
                    noiseRot_ /= std::abs(noiseRot_);
                    noiseLeft_ = 4096;
                }
                out[i] += noiseBuf_[i] * noiseRot_;
                noiseRot_ *= noiseStep_;
                noiseLeft_--;
            }
        }
    }
private:
    // an unknown carrier for the blind measurement: QPSK at kThurayaGenUnkRate, root raised cosine 0.35, made at sps samples per symbol
    // (enough for the resampler's at most 4 x up), then moved to kThurayaGenUnkHz; about 12 dB over the noise in its band
    void addUnknown(cf32* out, size_t n) {
        const int span = 8;
        if (!unkRs_) {
            unkSps_ = std::max(4, (int)std::ceil(rate_ / (kThurayaGenUnkRate * 3.5)));
            unkRs_ = std::make_unique<ExactResampler>();
            unkRs_->configure(unkSps_ * kThurayaGenUnkRate, rate_, 8);
            unkSym_.assign(2 * span + 1, cf32(0.f, 0.f));
        }
        const int sps = unkSps_;
        while (unkBuf_.size() - unkPos_ < n) {
            // one symbol at a time: the newest enters the history, and the sps samples of the pulse sum around the middle one come out
            std::vector<cf32> sh;
            sh.reserve((size_t)(256 * sps));
            for (int k = 0; k < 256; k++) {
                const int v = (int)(unkRng_() & 3);
                unkSym_.erase(unkSym_.begin());
                unkSym_.push_back(cf32(v & 1 ? -0.7071f : 0.7071f, v & 2 ? -0.7071f : 0.7071f));
                for (int j = 0; j < sps; j++) {
                    cf32 acc(0.f, 0.f);
                    for (int m = 0; m <= 2 * span; m++) acc += unkSym_[(size_t)m] * (float)dsp::rrc((double)j / sps + span - m, 0.35);
                    sh.push_back(acc);
                }
            }
            std::vector<cf32> o;
            unkRs_->process(sh.data(), sh.size(), o);
            unkBuf_.insert(unkBuf_.end(), o.begin(), o.end());
        }
        const double w = 2 * kPi * (kThurayaGenUnkHz - kThurayaGenDialHz + cfg_.cfoHz) / rate_;
        const cf32 step((float)std::cos(w), (float)std::sin(w));
        const float g = sigma_ * (float)std::sqrt(32.0 * 1.35 * kThurayaGenUnkRate / rate_);
        for (size_t i = 0; i < n; i++) { out[i] += unkBuf_[unkPos_ + i] * unkRot_ * g; unkRot_ *= step; }
        unkRot_ /= std::abs(unkRot_);
        unkPos_ += n;
        if (unkPos_ > 1 << 20) { unkBuf_.erase(unkBuf_.begin(), unkBuf_.begin() + (long)unkPos_); unkPos_ = 0; }
    }
    // a 5G NR cell (as an NR-NTN carrier would be): 15 kHz subcarriers, 4 SSBs every 20 ms, the rest of its 256 subcarriers loaded,
    // made at 3.84 Msps one frame at a time, moved to SS_REF kThurayaGenNrSsRefHz, about 8 dB over the noise per Hz
    void addNr(cf32* out, size_t n) {
        if (!nrRs_) {
            nrRs_ = std::make_unique<ExactResampler>();
            nrRs_->configure(256 * 15e3, rate_, 8);
        }
        while (nrBuf_.size() - nrPos_ < n) {
            nr::GenCell g;
            g.pci = kThurayaGenNrPci; g.scsKhz = 15; g.lmax = 4; g.ssbMask = 0xF; g.load = true; g.seed = (uint32_t)(nrFrame_ + 1);
            g.mib.sfn = (int)(nrFrame_ % 1024); g.mib.lmax = 4; g.mib.kSsb = 0; g.mib.coreset0 = 1; g.mib.ss0 = 0; g.mib.barred = false;
            const std::vector<cf32> f = nr::generate(g, 2);
            nrFrame_++;
            std::vector<cf32> o;
            nrRs_->process(f.data(), f.size(), o);
            nrBuf_.insert(nrBuf_.end(), o.begin(), o.end());
        }
        const double w = 2 * kPi * (kThurayaGenNrSsRefHz - kThurayaGenDialHz + cfg_.cfoHz) / rate_;
        const cf32 step((float)std::cos(w), (float)std::sin(w));
        const float g = sigma_ * 2.5f / 0.2f * (float)std::sqrt(3.84e6 / rate_);
        for (size_t i = 0; i < n; i++) { out[i] += nrBuf_[nrPos_ + i] * nrRot_ * g; nrRot_ *= step; }
        nrRot_ /= std::abs(nrRot_);
        nrPos_ += n;
        if (nrPos_ > 1 << 20) { nrBuf_.erase(nrBuf_.begin(), nrBuf_.begin() + (long)nrPos_); nrPos_ = 0; }
    }

    // 3GPP NB-IoT downlinks: cell kThurayaGenNbCellId 625 kHz above the dial frequency, with modeOpt[4] = 2 a second (cell ID + 1) 200 kHz
    // above it (36.211 clause 10.2.7: 12 subcarriers at (k + 1/2) x 15 kHz, 1.92 Msps symbol timing; NPBCH, SIB1, NPSS, NSSS, random
    // QPSK elsewhere), each about 3 times one GMR-1 carrier's power
    struct NbCell {
        int id = 0;
        double fOff = 0;
        int64_t fr0 = -1, fr4 = -1;
        std::array<std::complex<double>, 168> sf0{}, sf4{};
        std::vector<uint8_t> sib1Bits;
    };
    void addNbIot(cf32* out, size_t n) {
        static const int st[14] = {0, 138, 275, 412, 549, 686, 823, 960, 1098, 1235, 1372, 1509, 1646, 1783};
        static const int S[11] = {1, 1, 1, 1, -1, -1, 1, 1, 1, -1, 1};
        if (nbCells_.empty()) {
            for (int c = 0; c < nbIot_; c++) { NbCell cell; cell.id = kThurayaGenNbCellId + c; cell.fOff = 20 * kChanSpacing + 200e3 * c; nbCells_.push_back(cell); }
        }
        const double g = amp_ * 1.7 / std::sqrt(12.0);
        for (size_t i = 0; i < n; i++, nbK_++) {
            const double t = (double)nbK_ / rate_;
            const int64_t fr = (int64_t)(t / 0.01);
            const double tf = t - (double)fr * 0.01;
            const int sf = std::min(9, (int)(tf / 1e-3));
            const double u = (tf - sf * 1e-3) * 1.92e6;
            int l = 13;
            while (l > 0 && u < st[l]) l--;
            const double ul = u - st[l] - ((l == 0 || l == 7) ? 10 : 9);
            for (NbCell& cell : nbCells_) {
                std::complex<double> v = 0;
                const bool sib1 = sf == 4 && nbSib1(cell, fr);
                if (sf == 0 && fr != cell.fr0) nbSubframe0(cell, fr);
                for (int k = 0; k < 12; k++) {
                    std::complex<double> a;
                    if (sf == 0) a = cell.sf0[(size_t)(l * 12 + k)];   // NPBCH and port 2000's NRS (36.211 10.2.4, 10.2.6); CRS places empty
                    else if (sib1) a = cell.sf4[(size_t)(l * 12 + k)];   // SIB1-NB and port 2000's NRS
                    else if (sf == 5 && l >= 3) { if (k == 11) continue; a = (double)S[l - 3] * std::polar(1.0, -kPi * 5 * k * (k + 1) / 11.0); }
                    else if (sf == 9 && l >= 3 && fr % 2 == 0) {   // NSSS (36.211 clause 10.2.7.2)
                        static const int hrow[4] = {0, 31, 63, 127};
                        const int id = cell.id, uu = id % 126 + 3, q = id / 126, nn = 12 * (l - 3) + k, np = nn % 131, m = nn % 128;
                        const double th = 33.0 / 132.0 * (double)((fr / 2) % 4);
                        const int bq = (__builtin_popcount((unsigned)(hrow[q] & m)) & 1) ? -1 : 1;
                        a = (double)bq * std::polar(1.0, -2 * kPi * th * nn - kPi * uu * np * (np + 1) / 131.0);
                    } else {
                        uint32_t h = (uint32_t)(fr * 7919 + sf * 131 + l * 17 + k + cell.id * 104729);
                        h ^= h >> 16; h *= 0x7feb352du; h ^= h >> 15; h *= 0x846ca68bu; h ^= h >> 16;
                        a = std::complex<double>((h & 1) ? 0.707 : -0.707, (h & 2) ? 0.707 : -0.707);
                    }
                    v += a * std::polar(1.0, 2 * kPi * (k - 6 + 0.5) * 15e3 * ul / 1.92e6);
                }
                v *= std::polar(g, 2 * kPi * (cell.fOff + cfg_.cfoHz) * t);
                out[i] += cf32((float)v.real(), (float)v.imag());
            }
        }
    }

    // subframe 0 of frame fr: MIB-NB (standalone, SFN high bits from fr, value tag kThurayaGenNbValueTag), piece (fr mod 64) / 8 of the
    // 1600 scrambled bits, rotated by theta_f; NRS of port 2000
    void nbSubframe0(NbCell& cell, int64_t fr) {
        namespace nb = dect2::nbntn;
        const int id = cell.id;
        cell.fr0 = fr;
        cell.sf0.fill(0);
        nb::MibNb m;
        m.sfnMsb = (int)((fr >> 6) & 15); m.hsfnLsb = 1; m.sib1Sched = 4; m.valueTag = kThurayaGenNbValueTag; m.opMode = 3;
        const auto e = nb::npbchEncode(nb::buildMibNb(m), 1);
        const auto c = nb::gold((uint32_t)id, 1600);
        const auto th = nb::npbchTheta(id, (int)(fr % 8));
        const int j = (int)((fr % 64) / 8);
        int i = 0;
        for (int l = 3; l <= 13; l++)
            for (int k = 0; k < 12; k++) {
                if (nb::nrsRe(l, k, id)) { cell.sf0[(size_t)(l * 12 + k)] = nb::nrsValue(l, k, id, 0); continue; }
                if (!nb::npbchDataRe(l, k, id)) continue;
                const size_t q = (size_t)(200 * j + 2 * i);
                const double re = (e[q] ^ c[q]) ? -0.70710678 : 0.70710678, im = (e[q + 1] ^ c[q + 1]) ? -0.70710678 : 0.70710678;
                cell.sf0[(size_t)(l * 12 + k)] = std::complex<double>(th[(size_t)i]) * std::complex<double>(re, im);
                i++;
            }
    }

    // subframe 4 of frame fr, if it carries SIB1-NB (8 repetitions, TBS 328: schedulingInfoSIB1 4; standalone, one port: 160 REs from
    // symbol 0); the repetition is scrambled from its first frame (the Release 14 seed)
    bool nbSib1(NbCell& cell, int64_t fr) {
        namespace nb = dect2::nbntn;
        const int id = cell.id, nf = (int)(fr % 1024);
        int rep = 0, sfi = 0;
        if (!nb::sib1Frame(nf, 8, id, rep, sfi)) return false;
        if (cell.fr4 == fr) return true;
        cell.fr4 = fr;
        if (cell.sib1Bits.empty()) {
            nb::Sib1Nb sb;
            sb.plmns = {kThurayaGenNbPlmn}; sb.tac = kThurayaGenNbTac; sb.cellIdentity = 0x0ABCD00u + (uint32_t)id; sb.band = 255; sb.qRxLevMin = -64; sb.qQualMin = -20;
            cell.sib1Bits = nb::npdschEncode(nb::buildSib1Nb(sb, nb::sib1Tbs(4)), 8 * 2 * 160);
        }
        const auto c = nb::gold(nb::sib1ScramblingInit(id, nf - 2 * sfi), 8 * 2 * 160);
        cell.sf4.fill(0);
        int i = 0;
        for (int l = 0; l <= 13; l++)
            for (int k = 0; k < 12; k++) {
                if (nb::nrsRe(l, k, id)) { cell.sf4[(size_t)(l * 12 + k)] = nb::nrsValue(l, k, id, 4); continue; }
                if (!nb::sib1DataRe(l, k, id, 1, 0)) continue;
                const size_t q = (size_t)(sfi * 320 + 2 * i);
                cell.sf4[(size_t)(l * 12 + k)] = std::complex<double>((cell.sib1Bits[q] ^ c[q]) ? -0.70710678 : 0.70710678,
                                                                     (cell.sib1Bits[q + 1] ^ c[q + 1]) ? -0.70710678 : 0.70710678);
                i++;
            }
        return true;
    }

    // a GMR-1 3G packet normal burst PNB(1,6) as 16APSK (45.004 clause 5.3, table 5.1c: 4 points at 0.4182, 12 at 1.1292), random data,
    // symbols 3 .. 231 of the 6-slot window (2.5 symbols of guard at each end), RRC shaped
    std::vector<cf> packetBurst() {
        const int nOut = 6 * kSlotSamples;
        const auto& h = rrcTaps();
        const int half = (int)h.size() / 2;
        std::vector<cf> out((size_t)nOut);
        for (int k = 3; k <= 231; k++) {
            const int q = (int)(rng_() % 16);
            const cf a = q < 4 ? std::polar(0.4182f, (float)(q * kPi / 2 + kPi / 4)) : std::polar(1.1292f, (float)((q - 4) * kPi / 6 + kPi / 12));
            for (int j = 0; j < (int)h.size(); j++) {
                const int n = k * kSps + j - half;
                if (n >= 0 && n < nOut) out[(size_t)n] += a * (h[(size_t)j] * (float)std::sqrt((double)kSps));
            }
        }
        return out;
    }

    void put(Carrier& c, int tn, const std::vector<cf>& b) {
        const size_t at = (size_t)tn * kSlotSamples;
        for (size_t i = 0; i < b.size() && at + i < c.frame.size(); i++) c.frame[at + i] += b[i];
    }

    // one TDMA frame on every carrier, then resampled
    void nextFrame() {
        const int64_t F = frame_++;
        const int64_t fn = kFn0 + F;
        for (size_t ci = 0; ci < carriers_.size(); ci++) {
            Carrier& c = carriers_[ci];
            c.frame.assign((size_t)kFrameSamples, cf());
            switch (roles_[ci]) {
            case 0: broadcast(c, F, fn); break;
            case 4: broadcast(c, F, fn, kThurayaGenLac2); break;
            case 1: voice(c, F, 6, 0); voice(c, F, 15, 152); break;
            case 2: signalling(c, F); break;
            case 3: voice(c, F, 9, 76); break;
            case 5: put(c, 0, packetBurst()); put(c, 12, packetBurst()); break;
            }
            std::vector<cf32> a(c.frame.begin(), c.frame.end()), b;
            for (auto& s : c.stages) { b.clear(); s.process(a.data(), a.size(), b); a.swap(b); }
            c.outBuf.insert(c.outBuf.end(), a.begin(), a.end());
        }
    }

    void broadcast(Carrier& c, int64_t F, int64_t fn, int lac = kThurayaGenLac) {
        const int m8 = (int)(F % 8);
        const int64_t cycle = F / 8;
        uint8_t o[24];
        {   // the GBCH: a DC2 pair 8 timeslots after the BCCH, block 0 in an even frame
            uint8_t g[14];
            gbchMessage(fn & ~int64_t(1), g);
            put(c, 8, modulateBurst(BurstType::Dc2, encodeDc2(g)[(size_t)(fn & 1)]));
        }
        if (m8 == 0) { put(c, 0, fcchBurst()); return; }
        if (m8 == 2) { siBlock((int)(cycle % 8), fn, o, lac, inclined_ ? (int)std::min<int64_t>(F / 250, 120) : 0, access_); put(c, 0, modulateBurst(BurstType::Bcch, encodeBcch(o))); return; }
        if (bach_ && m8 == 7 && cycle % 16 < 5) {   // BACH: three 2-slot alert bursts (05.002 table 8.8 places them in odd frames)
            for (int j = 0; j < 3; j++) put(c, 2 * j, bachBurst((int)(rng_() % 16)));
            return;
        }
        bool have = false;
        if (m8 == 4) { if (cycle % 2) ccchPaging3(o, rng_, almIdx_); else ccchPaging(o, rng_); have = true; }
        else if (m8 == 6 && cycle % 4 == 1) { ccchAssignment(o, 485, 6, 1); have = true; }
        else if (m8 == 6 && cycle % 4 == 3) { ccchAssignment(o, 492, 2, 13); have = true; }
        else if (m8 == 5 && cycle % 8 == 7) { ccchReject(o, (int)((cycle / 8) % 3)); have = true; }
        else if (m8 == 5 && cycle % 8 == 3) { ccchPositionOk(o); have = true; }
        else if (m8 == 1 || m8 == 3) {
            // the cell broadcast: four blocks per page over two cycles, two pages, then a pause of four cycles
            const int64_t k = (cycle % 8) * 2 + (m8 == 3 ? 1 : 0);   // 0 .. 15
            if (k < 8) {
                const int page = (int)(k / 4) + 1, seq = (int)(k % 4);
                const auto p = cbchPage(page, 2);
                std::memset(o, 0, 24);
                o[0] = (uint8_t)(0x20 | (seq == 3 ? 0x10 : 0) | seq);
                std::copy(p.begin() + seq * 22, p.begin() + seq * 22 + 22, o + 1);
                o[23] = 0x2B;
                have = true;
            }
        }
        if (have) put(c, 0, modulateBurst(BurstType::Dc6, encodeDc6(o)));
    }

    // a call on (carrier, timeslot): a 400-frame cycle of setup in the clear, speech with a ciphered FACCH, release in the clear, silence
    // phase is a multiple of 4: a FACCH3 message starts where FN mod 4 = 0 (kFn0 is a multiple of 4)
    void voice(Carrier& c, int64_t F, int tn, int phase) {
        const int64_t k = (F + phase) % 400;
        if (k >= 380) return;
        const int group = (int)(k / 4), blk = (int)(k % 4);
        std::vector<uint8_t> msg;
        bool facch = true, clear = true;
        if (group == 0) msg = lapsat(0, 3, 0x02, {}, 10);                 // CALL PROCEEDING
        else if (group == 1) msg = lapsat(0, 3, 0x01, {}, 10);            // ALERTING
        else if (group == 2) msg = lapsat(0, 6, 0x35, {0x01}, 10);        // CIPHERING MODE COMMAND
        else if (group == 3) msg = lapsat(0, 3, 0x07, {}, 10);            // CONNECT
        else if (group == 50 || group == 70) clear = false;               // ciphered FACCH (handover or DTMF: unreadable)
        else if (group == 94) msg = lapsat(0, 3, 0x25, {0x02, 0xE0, 0x90}, 10);   // DISCONNECT, cause 16
        else facch = false;
        if (!facch) {
            put(c, tn, modulateBurst(BurstType::Nt3Speech, randomBits(burstFormat(BurstType::Nt3Speech).ebits, rng_)));
            return;
        }
        Bits e96;
        if (clear) {
            if (blk == 0) facchBlocks_[tn] = encodeFacch3(msg.data());
            e96 = facchBlocks_[tn][(size_t)blk];
        } else {
            e96 = randomBits(96, rng_);
        }
        put(c, tn, modulateBurst(BurstType::Nt3Facch0, nt3FacchBits(e96)));
    }

    void signalling(Carrier& c, int64_t F) {
        // SDCCH subchannel 0 on timeslot 0: authentication and ciphering in the clear, then ciphered blocks, a 160-frame cycle
        const int64_t k = F % 160;
        if (k < 32) {
            const int pair = (int)(k / 2), half = (int)(k % 2);
            if (half == 0) {
                if (pair == 0) sdcch_ = encodeSdcch(lapsat(0, 5, 0x12, {0x00}, 11).data());   // AUTHENTICATION REQUEST
                else if (pair == 1) sdcch_ = encodeSdcch(lapsat(0, 6, 0x35, {0x01}, 11).data());   // CIPHERING MODE COMMAND
                else sdcch_ = {randomBits(208, rng_), randomBits(208, rng_)};
            }
            put(c, 0, modulateBurst(BurstType::Sdcch0, sdcch_[(size_t)half]));
        }
        // NT6 data on timeslots 6 - 11 and NT9 data on 12 - 20 (a FACCH every 50 frames, ciphered)
        const int e6 = burstFormat(BurstType::Nt6Data).ebits, e9 = burstFormat(BurstType::Nt9Data).ebits;
        if (F % 50 == 10) put(c, 6, modulateBurst(BurstType::Nt6Facch, ntnBits(randomBits(420, rng_), e6)));
        else put(c, 6, modulateBurst(BurstType::Nt6Data, randomBits(e6, rng_)));
        if (F % 50 == 30) {
            uint8_t m[38];
            const auto l = lapsat(0, 3, 0x2D, {0x08, 0x02, 0xE0, 0x90}, 38);   // RELEASE, cause 16, in the clear
            std::copy(l.begin(), l.end(), m);
            put(c, 12, modulateBurst(BurstType::Nt9Facch, ntnBits(encodeFacch9(m), e9)));
        } else put(c, 12, modulateBurst(BurstType::Nt9Data, randomBits(e9, rng_)));
    }

    double rate_;
    SynthConfig cfg_;
    genutil::NoiseSource noise_;
    std::vector<cf> noiseBuf_;
    std::mt19937 noiseRng_{99};
    cf noiseRot_{1.f, 0.f}, noiseStep_{1.f, 0.f};
    size_t noiseLeft_ = 0;
    std::mt19937 rng_;
    int almIdx_ = 0;
    int scenario_ = 0;
    bool inclined_ = false;
    unsigned access_ = 0;
    int nbIot_ = 0;
    int64_t nbK_ = 0;
    std::vector<NbCell> nbCells_;
    bool nr_ = false;
    bool unk_ = false;
    bool bach_ = false;
    bool packet_ = false;
    std::unique_ptr<ExactResampler> unkRs_;
    std::vector<cf32> unkBuf_, unkSym_;
    int unkSps_ = 4;
    size_t unkPos_ = 0;
    cf32 unkRot_{1.f, 0.f};
    std::mt19937 unkRng_{99};
    std::unique_ptr<ExactResampler> nrRs_;
    std::vector<cf32> nrBuf_;
    size_t nrPos_ = 0;
    int64_t nrFrame_ = 0;
    cf32 nrRot_{1.f, 0.f};
    std::vector<Carrier> carriers_;
    std::vector<int> roles_;
    float amp_ = 0.12f, sigma_ = 0.f;
    int64_t frame_ = 0;
    std::vector<Bits> facchBlocks_[24];
    std::vector<Bits> sdcch_;
};

} // namespace

std::unique_ptr<ModeSynth> makeThurayaSynth(const SynthConfig& cfg, double sampleRate) {
    return std::make_unique<ThurayaSynth>(cfg, sampleRate);
}

} // namespace dect2

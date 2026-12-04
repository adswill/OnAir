// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// GMR-1 bursts, modulation and burst demodulation. See gmr1_phy.h for the sources.
#include "dect2/thuraya/gmr1_phy.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <mutex>

namespace dect2::gmr1 {

cf symbolPoint(int k, int b1, int b2, bool bpsk);

namespace {

constexpr double kPi = 3.14159265358979323846;

struct Field { int start, len; char kind; const char* uw; };   // kind D data, U unique word (uw: its bits, '-' ignored)

std::vector<uint8_t> uwBits(const char* s) {
    std::vector<uint8_t> b;
    for (; *s; s++) if (*s == '0' || *s == '1') b.push_back((uint8_t)(*s - '0'));
    return b;
}

BurstFormat build(BurstType t, const char* name, int N, bool bpsk, std::initializer_list<Field> fields) {
    BurstFormat f;
    f.type = t; f.name = name; f.slots = N; f.bpsk = bpsk;
    const int len = bpsk ? 39 * N : 78 * N;
    f.map.assign((size_t)len, -1);
    int e = 0;
    for (const Field& fd : fields) {
        if (fd.kind == 'D') {
            for (int i = 0; i < fd.len; i++) f.map[(size_t)(fd.start + i)] = e++;
        } else {
            const auto b = uwBits(fd.uw);
            for (int i = 0; i < fd.len; i++) { f.map[(size_t)(fd.start + i)] = -2; f.uw.push_back(b[(size_t)i]); }
        }
    }
    f.ebits = e;
    // symbols carrying only unique word bits
    const int nsym = 39 * N + 1;
    for (int k = 0; k < nsym; k++) {
        if (bpsk) { if (k < len && f.map[(size_t)k] == -2) f.uwSyms.push_back(k); continue; }
        const int h1 = 2 * k - 1, h2 = 2 * k;
        if (h1 >= 0 && h2 < len && f.map[(size_t)h1] == -2 && f.map[(size_t)h2] == -2) f.uwSyms.push_back(k);
    }
    std::vector<int> uwAt((size_t)len, -1);
    { int u = 0; for (int i = 0; i < len; i++) if (f.map[(size_t)i] == -2) uwAt[(size_t)i] = u++; }
    for (int k : f.uwSyms) {
        int b1, b2 = 0;
        if (bpsk) b1 = f.uw[(size_t)uwAt[(size_t)k]];
        else { b1 = f.uw[(size_t)uwAt[(size_t)(2 * k - 1)]]; b2 = f.uw[(size_t)uwAt[(size_t)(2 * k)]]; }
        f.uwRef.push_back(symbolPoint(k, b1, b2, bpsk));
        f.uwRef0.push_back(symbolPoint(0, b1, b2, bpsk));
    }
    return f;
}

std::array<BurstFormat, (size_t)BurstType::Count> makeFormats() {
    std::array<BurstFormat, (size_t)BurstType::Count> a;
    // 05.002 tables 7.2 - 7.19 (half-symbol numbers; BPSK bursts in bit numbers = (HSN + 1) / 2)
    a[(size_t)BurstType::Bcch] = build(BurstType::Bcch, "BCCH", 6, false,
        {{5, 52, 'D', ""}, {57, 22, 'U', "00-11-11-00-00-00-11-00-11-11-11"}, {79, 160, 'D', ""}, {239, 6, 'U', "11-11-00"},
         {245, 150, 'D', ""}, {395, 6, 'U', "11-11-00"}, {401, 62, 'D', ""}});
    a[(size_t)BurstType::Dc6] = build(BurstType::Dc6, "DC6", 6, false,
        {{5, 52, 'D', ""}, {57, 14, 'U', "00-00-00-11-11-00-11"}, {71, 168, 'D', ""}, {239, 6, 'U', "00-10-00"},
         {245, 150, 'D', ""}, {395, 6, 'U', "10-01-01"}, {401, 62, 'D', ""}});
    a[(size_t)BurstType::Dc2] = build(BurstType::Dc2, "DC2", 2, false,
        {{5, 52, 'D', ""}, {57, 14, 'U', "00-01-11-10-00-10-00"}, {71, 80, 'D', ""}});
    a[(size_t)BurstType::Nt3Speech] = build(BurstType::Nt3Speech, "NT3 speech", 3, false,
        {{5, 52, 'D', ""}, {57, 12, 'U', "00-10-10-01-11-10"}, {69, 160, 'D', ""}});
    a[(size_t)BurstType::Nt3Facch0] = build(BurstType::Nt3Facch0, "NT3 FACCH", 3, true,
        {{3, 26, 'D', ""}, {29, 8, 'U', "10101010"}, {37, 78, 'D', ""}});
    a[(size_t)BurstType::Nt3Facch1] = build(BurstType::Nt3Facch1, "NT3 FACCH", 3, true,
        {{3, 26, 'D', ""}, {29, 8, 'U', "11001001"}, {37, 78, 'D', ""}});
    a[(size_t)BurstType::Nt6Facch] = build(BurstType::Nt6Facch, "NT6 FACCH", 6, false,
        {{5, 52, 'D', ""}, {57, 12, 'U', "00-11-11-10-11-10"}, {69, 170, 'D', ""}, {239, 6, 'U', "00-01-00"},
         {245, 150, 'D', ""}, {395, 6, 'U', "11-10-00"}, {401, 62, 'D', ""}});
    a[(size_t)BurstType::Nt6Data] = build(BurstType::Nt6Data, "NT6 data", 6, false,
        {{5, 52, 'D', ""}, {57, 12, 'U', "00-00-00-11-11-00"}, {69, 170, 'D', ""}, {239, 6, 'U', "01-10-00"},
         {245, 150, 'D', ""}, {395, 6, 'U', "11-01-10"}, {401, 62, 'D', ""}});
    a[(size_t)BurstType::Nt9Facch] = build(BurstType::Nt9Facch, "NT9 FACCH", 9, false,
        {{5, 52, 'D', ""}, {57, 12, 'U', "00-11-11-10-11-10"}, {69, 170, 'D', ""}, {239, 6, 'U', "01-11-11"},
         {245, 150, 'D', ""}, {395, 6, 'U', "00-01-00"}, {401, 150, 'D', ""}, {551, 6, 'U', "11-10-00"}, {557, 140, 'D', ""}});
    a[(size_t)BurstType::Nt9Data] = build(BurstType::Nt9Data, "NT9 data", 9, false,
        {{5, 52, 'D', ""}, {57, 12, 'U', "00-00-00-11-11-00"}, {69, 170, 'D', ""}, {239, 6, 'U', "00-11-00"},
         {245, 150, 'D', ""}, {395, 6, 'U', "01-10-00"}, {401, 150, 'D', ""}, {551, 6, 'U', "11-01-10"}, {557, 140, 'D', ""}});
    const char* sd[4][3] = {{"0101010", "1010101", "0101011"}, {"0011001", "1001100", "1100111"},
                            {"0000111", "1000011", "1100001"}, {"0110100", "1011010", "0101101"}};
    for (int s = 0; s < 4; s++)
        a[(size_t)BurstType::Sdcch0 + (size_t)s] = build((BurstType)((int)BurstType::Sdcch0 + s), "SDCCH", 6, true,
            {{3, 26, 'D', ""}, {29, 7, 'U', sd[s][0]}, {36, 80, 'D', ""}, {116, 7, 'U', sd[s][1]}, {123, 75, 'D', ""},
             {198, 7, 'U', sd[s][2]}, {205, 27, 'D', ""}});
    return a;
}

std::vector<float> makeRrc() {
    const double a = 0.35;
    const int span = 8, n = 2 * span * kSps + 1;
    std::vector<float> h((size_t)n);
    double e = 0;
    for (int i = 0; i < n; i++) {
        const double t = (double)(i - span * kSps) / kSps;
        double v;
        if (std::fabs(t) < 1e-9) v = 1 - a + 4 * a / kPi;
        else if (std::fabs(std::fabs(t) - 1 / (4 * a)) < 1e-9)
            v = a / std::sqrt(2.0) * ((1 + 2 / kPi) * std::sin(kPi / (4 * a)) + (1 - 2 / kPi) * std::cos(kPi / (4 * a)));
        else v = (std::sin(kPi * t * (1 - a)) + 4 * a * t * std::cos(kPi * t * (1 + a))) / (kPi * t * (1 - 16 * a * a * t * t));
        h[(size_t)i] = (float)v; e += v * v;
    }
    const float g = (float)(1.0 / std::sqrt(e));
    for (auto& v : h) v *= g;
    return h;
}

// phase of the FCCH chirp at time t (symbols from the burst start): 2 pi 0.32 (t - 58.5)^2 / 117, sweeping -7.488 .. +7.488 kHz
inline double chirpPhase(double t) { const double u = t - 58.5; return 2 * kPi * 0.32 * u * u / 117.0; }
constexpr double kChirpRateHzPerSec = 0.64 / 117.0 * kSymRate * kSymRate;   // 2.9952 MHz/s
constexpr double kChirpOn0 = 2.5, kChirpOn1 = 114.5;                       // active part (half-symbol numbers 5 .. 228)

inline cf at(const std::vector<cf>& x, double pos) {
    if (pos < 0 || pos >= (double)x.size() - 1) return cf();
    const size_t i = (size_t)pos;
    const float f = (float)(pos - (double)i);
    return x[i] * (1 - f) + x[i + 1] * f;
}

} // namespace

namespace {
// 05.004 tables 7.1 and 7.2
constexpr uint8_t kBachSeq[16][18] = {
    {0,3,0,3,0,3,0,3,0,3,0,3,0,3,0,3,0,3}, {0,0,1,1,2,2,0,0,1,1,2,2,0,0,1,1,2,2}, {0,3,1,5,2,4,0,3,1,5,2,4,0,3,1,5,2,4},
    {0,0,2,2,1,1,0,0,2,2,1,1,0,0,2,2,1,1}, {0,3,2,4,1,5,0,3,2,4,1,5,0,3,2,4,1,5}, {0,0,0,0,0,0,1,1,1,1,1,1,2,2,2,2,2,2},
    {0,3,0,3,0,3,1,5,1,5,1,5,2,4,2,4,2,4}, {0,0,1,1,2,2,1,1,2,2,0,0,2,2,0,0,1,1}, {0,3,1,5,2,4,1,5,2,4,0,3,2,4,0,3,1,5},
    {0,0,2,2,1,1,1,1,0,0,2,2,2,2,1,1,0,0}, {0,3,2,4,1,5,1,5,0,3,2,4,2,4,1,5,0,3}, {0,0,0,0,0,0,2,2,2,2,2,2,1,1,1,1,1,1},
    {0,3,0,3,0,3,2,4,2,4,2,4,1,5,1,5,1,5}, {0,0,1,1,2,2,2,2,0,0,1,1,1,1,2,2,0,0}, {0,3,1,5,2,4,2,4,0,3,1,5,1,5,2,4,0,3},
    {0,0,2,2,1,1,2,2,1,1,0,0,1,1,0,0,2,2}};
cf hpsk(int v) {
    static const double ph[6] = {0, 2 * kPi / 3, -2 * kPi / 3, kPi, kPi / 3, -kPi / 3};
    return cf((float)std::cos(ph[v]), (float)std::sin(ph[v]));
}
} // namespace

std::vector<cf> bachBurst(int seq) {
    const int nsym = 79, nOut = 78 * kSps;
    const auto& h = rrcTaps();
    const int half = (int)h.size() / 2;
    std::vector<cf> out((size_t)nOut);
    for (int k = 0; k < nsym; k++) {
        const cf a = (k >= 3 && k <= 74) ? hpsk(kBachSeq[seq & 15][(k - 3) / 4]) : hpsk(0);
        for (int j = 0; j < (int)h.size(); j++) {
            const int n = k * kSps + j - half;
            if (n >= 0 && n < nOut) out[(size_t)n] += a * (h[(size_t)j] * (float)std::sqrt((double)kSps));
        }
    }
    return out;
}

float bachScore(const std::vector<cf>& x, double start, double cfoHintHz, int search, int* seq) {
    const double w = 2 * kPi * cfoHintHz / kSymRate;
    float best = 0;
    int bs = 0;
    for (int off = -search; off <= search; off++) {
        cf c[18];
        double e = 0;
        for (int i = 0; i < 18; i++) {
            cf acc;
            for (int q = 0; q < 4; q++) {
                const int k = 3 + 4 * i + q;
                acc += at(x, start + off + (double)k * kSps) * cf((float)std::cos(-w * k), (float)std::sin(-w * k));
            }
            c[i] = acc;
            e += std::norm(acc);
        }
        if (e <= 0) continue;
        for (int j = 0; j < 16; j++) {
            cf m;
            for (int i = 0; i < 18; i++) m += c[i] * std::conj(hpsk(kBachSeq[j][i]));
            const float sc = (float)(std::abs(m) / std::sqrt(18.0 * e));
            if (sc > best) { best = sc; bs = j; }
        }
    }
    if (seq) *seq = bs;
    return best;
}

const BurstFormat& burstFormat(BurstType t) {
    static const auto f = makeFormats();
    return f[(size_t)t];
}

const std::vector<float>& rrcTaps() {
    static const auto h = makeRrc();
    return h;
}

cf symbolPoint(int k, int b1, int b2, bool bpsk) {
    // 05.004 tables 5.1, 5.2 and 9.1: 00 -> 1, 01 -> j, 11 -> -1, 10 -> -j; BPSK 0 -> 1, 1 -> -1; times e^(j pi k / 4)
    cf s;
    if (bpsk) s = b1 ? cf(-1, 0) : cf(1, 0);
    else {
        static const cf q[4] = {cf(1, 0), cf(0, 1), cf(0, -1), cf(-1, 0)};   // index b1 * 2 + b2: 00, 01, 10, 11
        s = q[b1 * 2 + b2];
    }
    const double ph = kPi / 4 * (k & 7);
    return s * cf((float)std::cos(ph), (float)std::sin(ph));
}

std::vector<cf> modulateBurst(BurstType t, const std::vector<uint8_t>& ebits) {
    const BurstFormat& f = burstFormat(t);
    const int nsym = 39 * f.slots + 1;
    const int len = (int)f.map.size();
    // bit values per position
    std::vector<int> bit((size_t)len, -1);
    size_t u = 0;
    for (int i = 0; i < len; i++) {
        const int m = f.map[(size_t)i];
        if (m >= 0) bit[(size_t)i] = m < (int)ebits.size() ? (ebits[(size_t)m] & 1) : 0;
        else if (m == -2) bit[(size_t)i] = f.uw[u++];
    }
    std::vector<cf> sym((size_t)nsym);
    for (int k = 0; k < nsym; k++) {
        int b1, b2 = 0;
        if (f.bpsk) { b1 = k < len ? bit[(size_t)k] : -1; if (b1 < 0) continue; }
        else {
            const int h1 = 2 * k - 1, h2 = 2 * k;
            b1 = (h1 >= 0 && h1 < len) ? bit[(size_t)h1] : -1;
            b2 = (h2 < len) ? bit[(size_t)h2] : -1;
            if (b1 < 0 && b2 < 0) continue;   // guard symbol: zero (05.004 clause 5.1.2, second approach)
            b1 = std::max(b1, 0); b2 = std::max(b2, 0);
        }
        sym[(size_t)k] = symbolPoint(k, b1, b2, f.bpsk);
    }
    const auto& h = rrcTaps();
    const int half = (int)h.size() / 2;
    const int nOut = 39 * f.slots * kSps;
    std::vector<cf> out((size_t)nOut);
    for (int k = 0; k < nsym; k++) {
        if (sym[(size_t)k] == cf()) continue;
        const int c = k * kSps;
        for (int j = 0; j < (int)h.size(); j++) {
            const int n = c + j - half;
            if (n >= 0 && n < nOut) out[(size_t)n] += sym[(size_t)k] * (h[(size_t)j] * (float)std::sqrt((double)kSps));
        }
    }
    return out;
}

std::vector<cf> fcchBurst() {
    const int n = 3 * 39 * kSps;
    std::vector<cf> out((size_t)n);
    for (int i = 0; i < n; i++) {
        const double t = (double)i / kSps;
        if (t < kChirpOn0 || t > kChirpOn1) continue;
        // short raised-cosine ramps (one symbol) at both ends
        double g = 1;
        if (t < kChirpOn0 + 1) g = 0.5 - 0.5 * std::cos(kPi * (t - kChirpOn0));
        if (t > kChirpOn1 - 1) g = 0.5 - 0.5 * std::cos(kPi * (kChirpOn1 - t));
        out[(size_t)i] = cf((float)(std::sqrt(2.0) * g * std::cos(chirpPhase(t))), 0.f);
    }
    return out;
}

float uwScore(const std::vector<cf>& x, double start, BurstType t, int search, int* bestOff) {
    const BurstFormat& f = burstFormat(t);
    // unique word reference symbols, grouped into contiguous segments (correlated separately: robust to a residual frequency error)
    float best = 0; int bo = 0;
    for (int off = -search; off <= search; off++) {
        float num = 0, den = 0;
        cf acc; int prev = -10, cnt = 0;
        auto flush = [&]() { num += std::abs(acc); acc = cf(); };
        for (size_t q = 0; q < f.uwSyms.size(); q++) {
            const int k = f.uwSyms[q];
            if (k != prev + 1 && cnt) flush();
            prev = k; cnt++;
            const cf y = at(x, start + off + (double)k * kSps);
            acc += y * std::conj(f.uwRef[q]);
            den += std::norm(y);
        }
        flush();
        const float s = den > 0 ? num / std::sqrt(den * (float)f.uwSyms.size()) : 0;
        // ties (a periodic unique word shifted by whole symbols) go to the expected time
        if (s - 0.004f * (float)std::abs(off) > best - 0.004f * (float)std::abs(bo)) { best = s; bo = off; }
    }
    if (bestOff) *bestOff = bo;
    return best;
}

BurstResult demodBurst(const std::vector<cf>& x, double start, BurstType t, int search, float minCorr, double cfoHintHz, bool atStart) {
    BurstResult r;
    const BurstFormat& f = burstFormat(t);
    int off = 0;
    const float sc = uwScore(x, start, t, search, &off);   // (segments correlated separately: a hint error of 100 Hz costs little here)
    r.uwCorr = sc;
    if (sc < minCorr) return r;
    // fractional timing: parabola through the neighbours
    const float sm = uwScore(x, start + off - 1, t, 0), sp = uwScore(x, start + off + 1, t, 0);
    double frac = 0;
    const float den = sm - 2 * sc + sp;
    if (den < 0) frac = std::clamp(0.5 * (sm - sp) / den, -0.5, 0.5);
    const double s0 = atStart ? start : start + off + frac;
    r.timingSyms = (float)((off + frac) / kSps);
    const int nsym = 39 * f.slots + 1;
    const int len = (int)f.map.size();
    // symbols, pi/4 rotation removed
    std::vector<cf> z((size_t)nsym);
    std::vector<char> active((size_t)nsym, 0);
    for (int k = 0; k < nsym; k++) {
        const double ph = -kPi / 4 * (k & 7);
        z[(size_t)k] = at(x, s0 + (double)k * kSps) * cf((float)std::cos(ph), (float)std::sin(ph));
        if (f.bpsk) active[(size_t)k] = k < len && f.map[(size_t)k] != -1;
        else {
            const int h1 = 2 * k - 1, h2 = 2 * k;
            active[(size_t)k] = (h1 >= 0 && h1 < len && f.map[(size_t)h1] != -1) || (h2 < len && f.map[(size_t)h2] != -1);
        }
    }
    // frequency error: the hint (the carrier's tracked offset), then the phase slope between the unique word segments
    double w = 2 * kPi * cfoHintHz / kSymRate;   // rad per symbol
    for (int k = 0; k < nsym; k++) z[(size_t)k] *= cf((float)std::cos(-w * k), (float)std::sin(-w * k));
    {
        std::vector<double> kc, phs, wt;
        cf acc; double ks = 0; int cnt = 0, prev = -10;
        auto flush = [&]() { if (cnt) { kc.push_back(ks / cnt); phs.push_back(std::arg(acc)); wt.push_back(std::abs(acc)); } acc = cf(); ks = 0; cnt = 0; };
        for (size_t q = 0; q < f.uwSyms.size(); q++) {
            const int k = f.uwSyms[q];
            if (k != prev + 1) flush();
            prev = k;
            acc += z[(size_t)k] * std::conj(f.uwRef0[q]); ks += k; cnt++;
        }
        flush();
        if (kc.size() >= 2) {
            // unwrap along the burst, weighted least squares slope
            for (size_t i = 1; i < phs.size(); i++) {
                double d = phs[i] - phs[i - 1];
                while (d > kPi) d -= 2 * kPi;
                while (d < -kPi) d += 2 * kPi;
                phs[i] = phs[i - 1] + d;
            }
            double sw = 0, sk = 0, sp = 0;
            for (size_t i = 0; i < kc.size(); i++) { sw += wt[i]; sk += wt[i] * kc[i]; sp += wt[i] * phs[i]; }
            const double km = sk / sw, pm = sp / sw;
            double num = 0, den2 = 0;
            for (size_t i = 0; i < kc.size(); i++) { num += wt[i] * (kc[i] - km) * (phs[i] - pm); den2 += wt[i] * (kc[i] - km) * (kc[i] - km); }
            const double dw = den2 > 0 ? num / den2 : 0;
            for (int k = 0; k < nsym; k++) z[(size_t)k] *= cf((float)std::cos(-dw * k), (float)std::sin(-dw * k));
            w += dw;
        }
    }
    r.cfoHz = (float)(w * kSymRate / (2 * kPi));
    // phase from the unique word
    cf acc;
    for (size_t q = 0; q < f.uwSyms.size(); q++) acc += z[(size_t)f.uwSyms[q]] * std::conj(f.uwRef0[q]);
    float A = std::abs(acc) / (float)std::max<size_t>(1, f.uwSyms.size());
    if (A <= 0) return r;
    cf rot = std::conj(acc) / std::abs(acc);
    {
        // decision-directed refinement over the whole burst: the unique word segments are short (3 symbols at the ends of a 6-slot burst), so
        // their phase slope is noisy at low SNR. Every symbol against its decision (the unique word against its reference), in windows of
        // 24 symbols: a phase per window, a weighted straight line through them, twice.
        for (int k = 0; k < nsym; k++) z[(size_t)k] *= rot / A;
        rot = cf(1, 0);
        std::vector<int> uwAtSym((size_t)nsym, -1);
        for (size_t q = 0; q < f.uwSyms.size(); q++) uwAtSym[(size_t)f.uwSyms[q]] = (int)q;
        for (int it = 0; it < 2; it++) {
            std::vector<double> kc, phs, wt;
            const int W = 24;
            for (int k0 = 0; k0 < nsym; k0 += W) {
                cf a2; double ks = 0, n2 = 0;
                for (int k = k0; k < std::min(nsym, k0 + W); k++) {
                    if (!active[(size_t)k] && uwAtSym[(size_t)k] < 0) continue;
                    const cf v = z[(size_t)k];
                    cf d;
                    if (uwAtSym[(size_t)k] >= 0) d = f.uwRef0[(size_t)uwAtSym[(size_t)k]] * 2.f;   // known: counts double
                    else if (f.bpsk) d = cf(v.real() >= 0 ? 1.f : -1.f, 0);
                    else d = std::fabs(v.real()) >= std::fabs(v.imag()) ? cf(v.real() >= 0 ? 1.f : -1.f, 0) : cf(0, v.imag() >= 0 ? 1.f : -1.f);
                    a2 += v * std::conj(d); ks += k * std::abs(d); n2 += std::abs(d);
                }
                if (n2 > 0) { kc.push_back(ks / n2); phs.push_back(std::arg(a2)); wt.push_back(std::abs(a2)); }
            }
            if (kc.size() < 2) break;
            for (size_t i = 1; i < phs.size(); i++) {
                double d = phs[i] - phs[i - 1];
                while (d > kPi) d -= 2 * kPi;
                while (d < -kPi) d += 2 * kPi;
                phs[i] = phs[i - 1] + d;
            }
            double sw = 0, sk = 0, sp = 0;
            for (size_t i = 0; i < kc.size(); i++) { sw += wt[i]; sk += wt[i] * kc[i]; sp += wt[i] * phs[i]; }
            const double km = sk / sw, pm = sp / sw;
            double num = 0, den2 = 0;
            for (size_t i = 0; i < kc.size(); i++) { num += wt[i] * (kc[i] - km) * (phs[i] - pm); den2 += wt[i] * (kc[i] - km) * (kc[i] - km); }
            const double dw = den2 > 0 ? num / den2 : 0;
            for (int k = 0; k < nsym; k++) { const double p = pm + dw * (k - km); z[(size_t)k] *= cf((float)std::cos(-p), (float)std::sin(-p)); }
            w += dw;
        }
        A = 1;
    }
    // decision-directed phase tracking (first order), and the error vector. A light touch: the fit above has the phase already, and at low SNR
    // a faster loop follows wrong decisions (0.02 against 0.05: about 2% more blocks at Es/N0 0 - 2 dB over a range of frequency errors, with
    // and without oscillator phase noise)
    double ph = 0, err2 = 0; int nerr = 0;
    const double g = 0.02;
    for (int k = 0; k < nsym; k++) {
        cf v = z[(size_t)k] * rot * cf((float)std::cos(ph), (float)std::sin(ph)) / A;
        z[(size_t)k] = v;
        if (!active[(size_t)k]) continue;
        cf dec;
        if (f.bpsk) dec = cf(v.real() >= 0 ? 1.f : -1.f, 0);
        else dec = std::fabs(v.real()) >= std::fabs(v.imag()) ? cf(v.real() >= 0 ? 1.f : -1.f, 0) : cf(0, v.imag() >= 0 ? 1.f : -1.f);
        const double e = std::arg(v * std::conj(dec));
        ph -= g * e;
        err2 += std::norm(v - dec); nerr++;
    }
    const double evm2 = nerr ? err2 / nerr : 1;
    r.snrDb = (float)(10 * std::log10(1.0 / std::max(evm2, 1e-4)));
    const float sigma2 = (float)std::max(evm2 / 2, 1e-3);
    const float scale = 1.0f / sigma2;
    r.soft.assign((size_t)f.ebits, 0.f);
    const cf rot45((float)std::cos(-kPi / 4), (float)std::sin(-kPi / 4));
    for (int k = 0; k < nsym; k++) {
        if (!active[(size_t)k]) continue;
        const cf v = z[(size_t)k];
        if (f.bpsk) {
            const int m = f.map[(size_t)k];
            if (m >= 0) r.soft[(size_t)m] = v.real() * 2 * scale;
        } else {
            const cf wv = v * rot45;
            const int h1 = 2 * k - 1, h2 = 2 * k;
            if (h1 >= 0 && h1 < len && f.map[(size_t)h1] >= 0) r.soft[(size_t)f.map[(size_t)h1]] = wv.real() * 1.41421356f * scale;
            if (h2 < len && f.map[(size_t)h2] >= 0) r.soft[(size_t)f.map[(size_t)h2]] = -wv.imag() * 1.41421356f * scale;
        }
        r.syms.push_back(v);
    }
    r.found = true;
    return r;
}

FcchHit findFcch(const std::vector<cf>& x, size_t from, size_t to, float minPeak) {
    static std::vector<cf> up, dn;
    static std::once_flag once;
    static double refE = 0;
    std::call_once(once, [] {
        const int n0 = (int)std::ceil(kChirpOn0 * kSps), n1 = (int)std::floor(kChirpOn1 * kSps);
        for (int i = n0; i <= n1; i++) {
            const double p = chirpPhase((double)i / kSps);
            up.push_back(cf((float)std::cos(p), (float)std::sin(p)));
            dn.push_back(cf((float)std::cos(p), (float)-std::sin(p)));
        }
        refE = (double)up.size();
    });
    const size_t L = up.size();
    const int n0 = (int)std::ceil(kChirpOn0 * kSps);
    FcchHit h;
    if (x.size() < L + 2) return h;
    to = std::min(to, x.size() - L);
    if (from >= to) return h;
    const size_t n = to - from;
    std::vector<float> cu(n), cd(n), en(n);
    // running energy of the window
    double e = 0;
    for (size_t i = 0; i < L; i++) e += std::norm(x[from + i]);
    for (size_t s = 0; s < n; s++) {
        if (s) e += std::norm(x[from + s + L - 1]) - std::norm(x[from + s - 1]);
        cf a, b;
        const cf* p = x.data() + from + s;
        for (size_t i = 0; i < L; i++) { a += p[i] * std::conj(up[i]); b += p[i] * std::conj(dn[i]); }
        const float nrm = (float)std::sqrt(std::max(e, 1e-20) * refE);
        cu[s] = std::abs(a) / nrm * 1.41421356f; cd[s] = std::abs(b) / nrm * 1.41421356f;
        en[s] = (float)e;
    }
    // the burst: the best sum of an up peak and a down peak no more than +-120 samples apart (about +-3.8 kHz)
    const int maxSep = 120;
    size_t bu = 0; float best = 0; size_t bd = 0;
    for (size_t s = 0; s < n; s++) {
        if (cu[s] < minPeak * 0.6f) continue;
        for (int dlt = -maxSep; dlt <= maxSep; dlt++) {
            const long j = (long)s + dlt;
            if (j < 0 || j >= (long)n) continue;
            const float v = cu[s] + cd[(size_t)j];
            if (v > best) { best = v; bu = s; bd = (size_t)j; }
        }
    }
    auto refine = [&](const std::vector<float>& c, size_t i) {
        if (i == 0 || i + 1 >= c.size()) return (double)i;
        const double a = c[i - 1], b = c[i], d = c[i + 1], den = a - 2 * b + d;
        return den < 0 ? (double)i + std::clamp(0.5 * (a - d) / den, -0.5, 0.5) : (double)i;
    };
    h.peak = best / 2;
    if (h.peak < minPeak) return h;
    const double su = refine(cu, bu), sd = refine(cd, bd);
    // up peak at tau - df / r, down peak at tau + df / r (in seconds)
    const double tau = 0.5 * (su + sd);
    h.cfoHz = 0.5 * (sd - su) / kChanRate * kChirpRateHzPerSec;
    h.start = (double)from + tau - n0;
    h.found = true;
    return h;
}

} // namespace dect2::gmr1

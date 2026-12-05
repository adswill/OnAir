// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/fastscan/hunt.h"
#include "dect2/scan/comb.h"
#include "dect2/scan/learnwire.h"
#include "dect2/m17/m17_proto.h"
#include "dect2/fusion/fusion_proto.h"
#include "dect2/dstar/dstar_proto.h"
#include "dect2/pager/pager_proto.h"
#include "dect2/tetra/tetra_phy.h"
#include "dect2/dpmr/dpmr_proto.h"
#include "dect2/hfdl/hfdl_proto.h"
#include "dect2/vdl2/vdl2_proto.h"
#include "dect2/mesh/mesh_lora.h"
#include <mutex>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <map>

namespace dect2 {
namespace fastscan {

const std::vector<HuntTarget>& huntTargets() {
    static const std::vector<HuntTarget> v = {
        //  id        name              raster  bw      sym    confirm
        {"pocsag", "POCSAG pager",      12500,  12500,  1200,  0.70},
        {"dmr",    "DMR",               12500,  12500,  4800,  0.12},
        {"p25",    "P25 phase 1",       12500,  12500,  4800,  0.20},
        {"nxdn",   "NXDN",              12500,  12500,  4800,  0.20},
        {"am",     "AM airband",        25000,  25000,  0,     0.10, true},
        // every proof in turn: the confirm is the longest one (POCSAG's)
        {kHuntAnyId, "Any signal",      12500,  12500,  0,     0.70},
        {"aprs",   "APRS packet",       12500,  12500,  1200,  0.70},
        {"ais",    "AIS",               25000,  25000,  9600,  0.25},
        {"m17",    "M17",               12500,  12500,  4800,  0.12},
        {"ysf",    "YSF (C4FM)",        12500,  12500,  4800,  0.12},
        {"dstar",  "D-STAR",            12500,  12500,  4800,  0.45},   // its data sync comes every 420 ms
        {"flex",   "FLEX",              12500,  12500,  1600,  0.12},
        {"tetra",  "TETRA",             25000,  25000,  18000, 0.12},
        {"dpmr",   "dPMR",              6250,   6250,   2400,  0.12},
        {"ble",    "Bluetooth LE",      2000000, 2000000, 1000000, 0.30},   // advertising: 1 Mbit/s GFSK, one access address per event
        {"adsb",   "ADS-B",             2000000, 2000000, 2000000, 0.20},   // 1090 MHz pulse position: one 0.5 us chip per sample at 2 Msps
        {"acars",  "ACARS",             25000,  25000,  2400,  0.20},   // VHF AM, 2400 bit/s MSK audio: SYN SYN SOH
        {"vdl2",   "VDL2",              25000,  25000,  10500, 0.20},   // D8PSK training sequence
        {"hfdl",   "HFDL",              6000,   6000,   1800,  0.20},   // HF PSK: the 127-symbol A sequence
        {"lora",   "LoRa (chirp)",      250000, 250000, 0,     0.60},   // SF7 - SF12 at 125 or 250 kHz: the dechirped preamble symbol repeats
        {"meshtastic", "Meshtastic",    250000, 250000, 0,     0.60},   // LongFast (SF11, 250 kHz) with sync word 0x2B after the preamble
        {"nfm",    "FM voice",          12500,  12500,  0,     0.10, true},   // narrow FM: a constant envelope well above the floor
        {"wfm",    "FM broadcast",      100000, 200000, 0,     0.05, true},   // broadcast FM: a constant envelope 100-200 kHz wide
        {kHuntSweepId, "Sweep only",    12500,  12500,  0,     0.002},        // never stops: every signal above the floor goes to the list
    };
    return v;
}
const HuntTarget* huntTarget(const std::string& id) {
    for (const auto& t : huntTargets()) if (t.id == id) return &t;
    return nullptr;
}

HuntSetup huntSetup(const FreqRange& range, const HuntTarget& t, double userBwHz, const RadioProfile& r, double settleSec) {
    HuntSetup s;
    s.channelHz = t.rasterHz;
    if (userBwHz > s.channelHz) s.channelHz = userBwHz;
    s.stepHz = std::max(s.channelHz * 2, r.rateHz * r.usableFrac);
    s.dwellSec = std::max(r.minDwellSec, std::max(0.0015, 3072.0 / r.rateHz));
    s.settleSec = settleSec >= 0 ? settleSec : (r.nativeSweep ? r.nativeRetuneSec : r.retuneSec);
    s.confirmSec = t.confirmSec;
    const double w = std::max(0.0, range.hiHz - range.loHz);
    s.hops = std::max(1, (int)std::ceil(w / s.stepHz));
    const double hop = s.settleSec + s.dwellSec;
    s.sweepSec = s.hops * hop;
    s.hopsPerSec = 1.0 / hop;
    return s;
}

double fastHopSec(const RadioProfile& r, double settleSec, double blockBytes, double lookSec) {
    return settleSec + blockBytes / (r.rateHz * 2.0) + lookSec;
}

// ---------------- DSP helpers ----------------
namespace {
using cd = std::complex<double>;

void fft(std::vector<cd>& a) {
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; i++) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        const double ang = -2 * M_PI / (double)len;
        const cd wl(std::cos(ang), std::sin(ang));
        for (size_t i = 0; i < n; i += len) {
            cd w(1, 0);
            for (size_t k = 0; k < len / 2; k++) {
                const cd u = a[i + k], v = a[i + k + len / 2] * w;
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
                w *= wl;
            }
        }
    }
}

// Mix offHz to zero, two cascaded boxcars of length d (a CIC of order 2) and decimate by d.
std::vector<cd> channel(const cf32* x, size_t n, double rate, double offHz, int d) {
    std::vector<cd> m(n);
    const double w = -2 * M_PI * offHz / rate;
    for (size_t i = 0; i < n; i++) m[i] = cd(x[i].real(), x[i].imag()) * std::polar(1.0, w * (double)i);
    auto box = [&](std::vector<cd>& v) {
        std::vector<cd> o(v.size());
        cd acc(0, 0);
        for (size_t i = 0; i < v.size(); i++) {
            acc += v[i];
            if (i >= (size_t)d) acc -= v[i - d];
            o[i] = acc / (double)d;
        }
        v.swap(o);
    };
    box(m); box(m);
    std::vector<cd> out;
    for (size_t i = (size_t)d; i < n; i += d) out.push_back(m[i]);
    return out;
}

std::vector<double> discriminator(const std::vector<cd>& z) {
    std::vector<double> d;
    if (z.size() < 2) return d;
    d.resize(z.size() - 1);
    for (size_t i = 1; i < z.size(); i++) d[i - 1] = std::arg(z[i] * std::conj(z[i - 1]));
    return d;
}

std::vector<double> levels(uint64_t bits, int nSym) {   // dibit 01 +3, 00 +1, 10 -1, 11 -3
    std::vector<double> p(nSym);
    for (int i = 0; i < nSym; i++) {
        const int db = (int)((bits >> (2 * (nSym - 1 - i))) & 3);
        p[i] = db == 1 ? 3 : db == 0 ? 1 : db == 2 ? -1 : -3;
    }
    return p;
}

struct SyncSpec { std::vector<std::vector<double>> pats; double minR; int period, minHits; };

SyncSpec syncSpec(const std::string& id) {
    SyncSpec s;
    if (id == "dmr") {
        for (uint64_t b : {0x755FD7DF75F7ULL, 0xDFF57D75DF5DULL, 0x7F7D5DD57DFDULL, 0xD5D7F77FD757ULL}) s.pats.push_back(levels(b, 24));
        s.minR = 0.88; s.period = 144; s.minHits = 2;
    } else if (id == "p25") {
        s.pats.push_back(levels(0x5575F5FF77FFULL, 24));
        s.minR = 0.93; s.period = 0; s.minHits = 1;
    } else if (id == "m17") {   // the three 16-bit sync bursts (LSF, stream, packet), 4FSK: 8 symbols each, one per 40 ms frame
        for (uint16_t w : {m17::kSyncLsf, m17::kSyncStream, m17::kSyncPacket}) {
            int8_t p[8];
            m17::syncSymbols(w, p);
            s.pats.push_back(std::vector<double>(p, p + 8));
        }
        s.minR = 0.97; s.period = 192; s.minHits = 2;
    } else if (id == "ysf") {   // C4FM frame sync: 20 symbols, one per 100 ms frame
        int8_t p[fusion::kSyncDibits];
        fusion::syncLevels(p);
        s.pats.push_back(std::vector<double>(p, p + fusion::kSyncDibits));
        s.minR = 0.9; s.period = 480; s.minHits = 2;
    } else if (id == "dstar") {   // 24-bit data sync (0x55 0x2D 0x16), one per 21-frame superframe
        std::vector<double> p;
        for (int i = 0; i < 24; i++) p.push_back(dstar::kDataSync[i] ? 1 : -1);
        s.pats.push_back(p);
        s.minR = 0.9; s.period = 0; s.minHits = 1;
    } else if (id == "flex") {   // sync 1 marker 0xA6C6AAAA: 16 symbols of 4FSK, or 32 bits of 2FSK, at 1600 symbol/s
        s.pats.push_back(levels(pager::kFlexMarker, 16));
        std::vector<double> p2;
        for (int i = 31; i >= 0; i--) p2.push_back(((pager::kFlexMarker >> i) & 1) ? 1 : -1);
        s.pats.push_back(p2);
        s.minR = 0.9; s.period = 0; s.minHits = 1;
    } else if (id == "tetra") {   // training sequence 1 (22 bits, 11 pi/4-DQPSK symbols) in each normal burst, one per 255-symbol slot
        uint64_t b = 0;
        for (int i = 0; i < 22; i++) b = (b << 1) | tetra::kTrainN[i];
        s.pats.push_back(levels(b, 11));
        s.minR = 0.9; s.period = 255; s.minHits = 2;
    } else if (id == "dpmr") {   // frame sync 1 (24 symbols) at every 192-symbol frame
        std::vector<double> p;
        for (int i = 0; i < dpmr::kFsLong; i++) p.push_back(dpmr::kFs1[i]);
        s.pats.push_back(p);
        s.minR = 0.93; s.period = 192; s.minHits = 2;
    } else if (id == "ble") {   // advertising access address 0x8E89BED6, sent least significant bit first, 1 Mbit/s
        std::vector<double> p;
        for (unsigned byte : {0xD6u, 0xBEu, 0x89u, 0x8Eu})
            for (int b = 0; b < 8; b++) p.push_back(((byte >> b) & 1) ? 1 : -1);
        s.pats.push_back(p);
        s.minR = 0.9; s.period = 0; s.minHits = 1;
    } else {   // nxdn: the 20-bit frame sync word 0xCDF59
        s.pats.push_back(levels(0xCDF59ULL, 10));
        s.minR = 0.95; s.period = 192; s.minHits = 2;
    }
    return s;
}

Proof proveSync(const HuntTarget& t, const cf32* iq, size_t n, double rate, double offHz) {
    Proof pr;
    const SyncSpec sp = syncSpec(t.id);
    const int d = std::max(1, (int)(rate / (t.symRate * 8)));
    const double rOut = rate / d, sps = rOut / t.symRate;
    const auto z = channel(iq, n, rate, offHz, d);
    const auto fm = discriminator(z);
    if (fm.size() < (size_t)(sps * 40)) { pr.what = "too few samples"; return pr; }
    // the shortest sync pattern decides how much a proof needs: noise through the discriminator correlates with short sync words far too
    // often, so they need a carrier (envelope spread) first; a 32-symbol pattern (the BLE access address) cannot be matched by noise
    size_t minLen = sp.pats.empty() ? 0 : sp.pats[0].size();
    for (const auto& p : sp.pats) minLen = std::min(minLen, p.size());
    double em = 0, es = 0;
    for (const auto& v : z) em += std::abs(v);
    em /= (double)z.size();
    for (const auto& v : z) { const double e = std::abs(v) - em; es += e * e; }
    const double envCv = em > 0 ? std::sqrt(es / (double)z.size()) / em : 1;
    if (minLen < 32 && envCv > 0.42) { char b[96]; snprintf(b, sizeof b, "%s: no carrier (envelope spread %.2f)", t.name.c_str(), envCv); pr.what = b; return pr; }
    double best = 0;
    int bestHits = 0;
    for (int k = 0; k < 8; k++) {
        std::vector<double> s;
        for (double pos = sps * k / 8.0; pos < (double)fm.size() - 1; pos += sps) s.push_back(fm[(size_t)pos]);
        std::vector<size_t> hits;   // symbol positions of the best pattern's hits
        for (const auto& p : sp.pats) {
            const size_t L = p.size();
            double pm = 0, pp = 0;
            for (double v : p) pm += v;
            pm /= L;
            for (double v : p) pp += (v - pm) * (v - pm);
            for (size_t i = 0; i + L <= s.size(); i++) {
                double sm = 0, ss = 0, sc = 0;
                for (size_t j = 0; j < L; j++) sm += s[i + j];
                sm /= L;
                for (size_t j = 0; j < L; j++) { const double a = s[i + j] - sm; ss += a * a; sc += a * (p[j] - pm); }
                if (ss < 1e-9 || pp < 1e-9) continue;
                const double r = sc / std::sqrt(ss * pp);
                best = std::max(best, r);
                if (r >= sp.minR) hits.push_back(i);
            }
        }
        std::sort(hits.begin(), hits.end());
        // hits that belong together: one frame period apart (or any when the mode has one sync per frame)
        int h = hits.empty() ? 0 : 1;
        if (sp.period > 0) {
            h = hits.empty() ? 0 : 1;
            for (size_t a = 0; a < hits.size(); a++)
                for (size_t b = a + 1; b < hits.size(); b++) {
                    const long dist = (long)hits[b] - (long)hits[a];
                    if (dist > 2 && (dist + 1) % sp.period <= 2) { h = std::max(h, 2); }
                    else if (dist > 2 && dist % sp.period <= 1) { h = std::max(h, 2); }
                }
            // one very clean sync proves the mode, but only for a long pattern: a 10- or 11-symbol pattern (NXDN, TETRA) matches random
            // data at 0.95 in about one position per capture, so it needs its hits one frame apart as well
            if (minLen >= 16 && !hits.empty() && best >= 0.95) h = std::max(h, sp.minHits);
        }
        bestHits = std::max(bestHits, h);
    }
    pr.score = best;
    pr.hits = bestHits;
    pr.ok = bestHits >= sp.minHits;
    char b[96];
    snprintf(b, sizeof b, "%s sync r=%.2f hits=%d", t.name.c_str(), best, bestHits);
    pr.what = b;
    return pr;
}

// Bluetooth LE advertising: the 32-bit access address as one coherent matched filter over the whole pattern (1 Mbit/s GFSK, +-250 kHz).
// A single discriminator sample per symbol has too little SNR at a weak capture; the complex sum over all 32 symbols does not.
Proof proveBle(const HuntTarget& t, const cf32* iq, size_t n, double rate, double offHz) {
    Proof pr;
    const SyncSpec sp = syncSpec(t.id);
    if (sp.pats.empty()) { pr.what = t.name + ": no pattern"; return pr; }
    const int d = std::max(1, (int)(rate / (t.symRate * 8)));
    const double rOut = rate / d;
    const auto z = channel(iq, n, rate, offHz, d);
    const std::vector<double>& p = sp.pats[0];
    const size_t L = (size_t)std::floor((double)p.size() * rOut / t.symRate);
    if (L < 8 || z.size() < L) { pr.what = t.name + ": too few samples"; return pr; }
    const double kDev = 250e3;   // modulation index 0.5 at 1 Mbit/s
    std::vector<cd> T(L);
    double ph = 0;
    for (size_t m = 0; m < L; m++) {
        const size_t j = std::min((size_t)((double)m * t.symRate / rOut), p.size() - 1);
        T[m] = cd(std::cos(ph), std::sin(ph));
        ph += 2 * M_PI * p[j] * kDev / rOut;
    }
    std::vector<double> pw(z.size() + 1, 0.0);   // running energy of the capture
    for (size_t i = 0; i < z.size(); i++) pw[i + 1] = pw[i] + std::norm(z[i]);
    const double tn = std::sqrt((double)L), kThr = 0.6;   // normalised correlation: 1 for a clean copy, about 0.1 for noise
    double best = 0;
    int hits = 0;
    bool inRun = false;
    for (size_t s = 0; s + L <= z.size(); s++) {
        cd c(0, 0);
        for (size_t m = 0; m < L; m++) c += z[s + m] * std::conj(T[m]);
        const double e = pw[s + L] - pw[s];
        const double r = e > 1e-12 ? std::abs(c) / (tn * std::sqrt(e)) : 0;
        best = std::max(best, r);
        if (r >= kThr) { if (!inRun) hits++; inRun = true; }
        else inRun = false;
    }
    pr.score = best;
    pr.ok = hits >= sp.minHits;
    char b[96];
    snprintf(b, sizeof b, "%s sync r=%.2f hits=%d", t.name.c_str(), best, hits);
    pr.what = b;
    return pr;
}

Proof provePocsag(const HuntTarget& t, const cf32* iq, size_t n, double rate, double offHz) {
    Proof pr;
    const uint32_t kSync = 0x7CD215D8u;
    int bestErr = 99, bestBaud = 0;
    for (int baud : {1200, 512, 2400}) {
        const int d = std::max(1, (int)(rate / std::max(baud * 8.0, 24000.0)));
        const double sps = rate / d / baud;
        const auto fm = discriminator(channel(iq, n, rate, offHz, d));
        if (fm.size() < (size_t)(sps * 64)) continue;
        double mean = 0;
        for (double v : fm) mean += v;
        mean /= (double)fm.size();
        for (int k = 0; k < 8; k++) {
            std::vector<uint8_t> bits;
            for (double pos = sps * k / 8.0; pos < (double)fm.size() - 1; pos += sps) bits.push_back(fm[(size_t)pos] > mean ? 1 : 0);
            for (int pol = 0; pol < 2; pol++) {
                uint32_t w = 0;
                for (size_t i = 0; i < bits.size(); i++) {
                    w = (w << 1) | (uint32_t)(bits[i] ^ pol);
                    if (i >= 31) {
                        const int e = __builtin_popcount(w ^ kSync);
                        if (e < bestErr) { bestErr = e; bestBaud = baud; }
                    }
                }
            }
        }
    }
    pr.ok = bestErr == 0;   // an exact 32-bit sync word: weaker matches are noise (a 1-bit slack gave a false lock on a DMR signal)
    pr.score = 1.0 - bestErr / 32.0;
    char b[96];
    snprintf(b, sizeof b, "%s sync word errors=%d baud=%d", t.name.c_str(), bestErr, bestBaud);
    pr.what = b;
    return pr;
}

static const double kNoiseShare = 0.8;   // the channel filter rolls the noise off toward the edge: less of it is in the envelope than the 5..9 kHz bins show
static const size_t kAmMinSamples = 4096;
static const double kAmDepthMin = 0.08;    // modulation depth (envelope spread over mean, noise share taken off) that makes a carrier speech
Proof proveAm(const HuntTarget& t, const cf32* iq, size_t n, double rate, double offHz) {
    Proof pr;
    const int d = std::max(1, (int)(rate / 48000.0));
    const double rOut = rate / d;
    auto z = channel(iq, n, rate, offHz, d);
    if (z.size() < 1024) { pr.what = "too few samples"; return pr; }
    size_t N = 1;
    while (N * 2 <= z.size() && N < 8192) N *= 2;
    std::vector<cd> a(N);
    for (size_t i = 0; i < N; i++) a[i] = z[i] * (0.5 - 0.5 * std::cos(2 * M_PI * (double)i / (double)N));
    fft(a);
    const double binHz = rOut / (double)N;
    std::vector<double> p(N);
    double tot = 0;
    for (size_t i = 0; i < N; i++) {
        double f = (double)i * binHz;
        if (f > rOut / 2) f -= rOut;
        p[i] = std::norm(a[i]);
        if (std::fabs(f) < 10000) tot += p[i];
    }
    double pk = 0;
    size_t pi = 0;
    for (size_t i = 0; i < N; i++) {
        double f = (double)i * binHz;
        if (f > rOut / 2) f -= rOut;
        if (std::fabs(f) < 3500 && p[i] > pk) { pk = p[i]; pi = i; }
    }
    double line = 0;
    for (int k = -3; k <= 3; k++) line += p[(pi + N + (size_t)(k + (int)N)) % N];
    const double carrier = tot > 0 ? line / tot : 0;
    double m = 0, s = 0;
    for (size_t i = 0; i < z.size(); i++) m += std::abs(z[i]);
    m /= (double)z.size();
    for (size_t i = 0; i < z.size(); i++) { const double e = std::abs(z[i]) - m; s += e * e; }
    const double depth = m > 0 ? std::sqrt(s / (double)z.size()) / m : 0;
    // The envelope of a weak carrier moves with the noise alone. The noise level is read from the bins 5..9 kHz off the carrier (above the voice
    // sidebands, below the channel edge; the median of exponential bins is ln2 of their mean) and its share of the envelope spread is taken off,
    // so an unmodulated carrier is not mistaken for speech, and speech keeps its own depth.
    std::vector<double> nb;
    for (size_t i = 0; i < N; i++) {
        double f = (double)i * binHz;
        if (f > rOut / 2) f -= rOut;
        if (std::fabs(f) >= 5000 && std::fabs(f) <= 9000) nb.push_back(p[i]);
    }
    double noiseDepth = 0;
    if (nb.size() >= 8) {
        std::nth_element(nb.begin(), nb.begin() + nb.size() / 2, nb.end());
        const double pn = nb[nb.size() / 2] / std::log(2.0);                       // mean noise power per bin
        const double lineEx = line - 7.0 * pn;                                      // carrier power in the seven bins around the peak
        if (lineEx > 0) noiseDepth = std::sqrt(std::min(1.0, kNoiseShare * pn * (double)N / (2.0 * lineEx)));
    }
    const double mod = std::sqrt(std::max(0.0, depth * depth - noiseDepth * noiseDepth));
    // The depth of a short window is a noisy estimate (the proof is retried after every chunk, so a short window that is high by chance would
    // lock on a birdie): under kAmMinSamples (about 85 ms of audio) a carrier is only pending, never proven.
    const bool enough = z.size() >= kAmMinSamples;
    pr.ok = enough && carrier >= 0.45 && mod >= kAmDepthMin;
    pr.pending = carrier >= 0.45 && !pr.ok;   // a carrier with no modulation (yet): a keyed-up transmitter between words, or a birdie
    pr.score = std::min(carrier, 1.0);
    char b[96];
    snprintf(b, sizeof b, "%s carrier %.2f modulation %.2f", t.name.c_str(), carrier, mod);
    pr.what = b;
    return pr;
}
// Stage 2 for the two HDLC packet modes: APRS (1200 Bd AFSK, the tone decides each symbol) and AIS (9600 Bd GMSK, the sign of the FM
// discriminator). Both are NRZI coded HDLC: a 0 bit is a level change, and the flag 0x7E reads the same in either bit order. The symbol
// clock phase is searched in eight steps. A proof is three flags back to back (one flag length apart): the flags a packet or an AIS slot starts with.
Proof proveHdlc(const HuntTarget& t, const cf32* iq, size_t n, double rate, double offHz) {
    Proof pr;
    const bool afsk = t.id == "aprs";
    const int d = std::max(1, (int)(rate / std::max(t.symRate * 8.0, 24000.0)));
    const double rOut = rate / d, sps = rOut / t.symRate;
    const auto zc = channel(iq, n, rate, offHz, d);
    const auto fm = discriminator(zc);
    if (fm.size() < (size_t)(sps * 64)) { pr.what = "too few samples"; return pr; }
    double mean = 0;
    for (double v : fm) mean += v;
    mean /= (double)fm.size();
    const double wMark = 2 * M_PI * 1200.0 / rOut, wSpace = 2 * M_PI * 2200.0 / rOut;
    int bestRun = 0;
    for (int k = 0; k < 8; k++) {
        std::vector<int> lev;   // one level per symbol: AFSK 1 = mark tone, GMSK 1 = positive deviation
        for (double s0 = sps * k / 8.0; s0 + sps <= (double)fm.size(); s0 += sps) {
            const size_t a = (size_t)std::ceil(s0), b = std::min(fm.size(), (size_t)(s0 + sps));
            if (afsk) {
                std::complex<double> cm(0, 0), cs(0, 0);
                for (size_t j = a; j < b; j++) {
                    const double v = fm[j] - mean;
                    cm += v * std::polar(1.0, -wMark * (double)j);
                    cs += v * std::polar(1.0, -wSpace * (double)j);
                }
                lev.push_back(std::norm(cm) > std::norm(cs) ? 1 : 0);
            } else {
                double acc = 0;
                for (size_t j = a; j < b; j++) acc += fm[j] - mean;
                lev.push_back(acc > 0 ? 1 : 0);
            }
        }
        uint32_t w = 0;
        size_t nb = 0;
        long lastEnd = -100;
        int run = 0;
        for (size_t i = 1; i < lev.size(); i++) {
            w = (w << 1) | (uint32_t)(lev[i] == lev[i - 1] ? 1 : 0);   // NRZI: no change is a 1 bit
            nb++;
            if (nb >= 8 && (w & 0xFF) == 0x7E) {
                run = ((long)nb - lastEnd == 8) ? run + 1 : 1;
                lastEnd = (long)nb;
                bestRun = std::max(bestRun, run);
            }
        }
    }
    // four flags in a row: noise and other modes give three in a row about once in 16 captures (a flag is 1 in 256 random bytes),
    // four in a row is far rarer, and a real APRS or AIS frame starts with many flags
    pr.ok = bestRun >= 4;
    pr.score = std::min(bestRun, 8) / 8.0;
    char b[96];
    snprintf(b, sizeof b, "%s flags in a row=%d", t.name.c_str(), bestRun);
    pr.what = b;
    return pr;
}

// ADS-B (1090 MHz, pulse position): the 8 us preamble 1010000101000000 in 0.5 us chips. The chip power is summed over each chip's samples
// and each 16-chip window scores P / (P + Q): the power in the four pulse chips over the whole window. Noise alone gives about 0.25 (a
// Beta(4,12)), so a hit needs 0.8. Two hits in one sample phase prove the mode; one hit at 0.95 (a strong preamble) proves it alone.
Proof proveAdsb(const HuntTarget& t, const cf32* iq, size_t n, double rate, double offHz) {
    Proof pr;
    static const int kPre[16] = {1, 0, 1, 0, 0, 0, 0, 1, 0, 1, 0, 0, 0, 0, 0, 0};
    const int d = std::max(1, (int)(rate / t.symRate));
    const double rOut = rate / d, sps = rOut / t.symRate;   // sps: samples per chip
    const auto z = channel(iq, n, rate, offHz, d);
    if (z.size() < (size_t)(sps * 64)) { pr.what = "too few samples"; return pr; }
    std::vector<double> pw(z.size());
    for (size_t i = 0; i < z.size(); i++) pw[i] = std::norm(z[i]);
    int bestHits = 0;
    bool strong = false;
    double best = 0;
    for (int k = 0; k < 8; k++) {
        std::vector<double> ch;   // chip powers at this sample phase
        for (double s0 = sps * k / 8.0; s0 + sps <= (double)pw.size(); s0 += sps) {
            const size_t a = (size_t)s0, b = std::max(a + 1, std::min(pw.size(), (size_t)(s0 + sps)));
            double acc = 0;
            for (size_t j = a; j < b; j++) acc += pw[j];
            ch.push_back(acc / (double)(b - a));
        }
        int hits = 0;
        for (size_t i = 0; i + 16 <= ch.size(); i++) {
            double P = 0, Q = 0;
            for (int c = 0; c < 16; c++) (kPre[c] ? P : Q) += ch[i + c];
            const double sc = P + Q > 0 ? P / (P + Q) : 0;
            best = std::max(best, sc);
            if (sc >= 0.8) {
                hits++;
                if (sc >= 0.95) strong = true;
                i += 15;   // the rest of this preamble
            }
        }
        bestHits = std::max(bestHits, hits);
    }
    pr.ok = bestHits >= 2 || strong;
    pr.score = std::min(best, 1.0);
    char b[96];
    snprintf(b, sizeof b, "%s preamble hits=%d score=%.2f", t.name.c_str(), bestHits, best);
    pr.what = b;
    return pr;
}

// ACARS (VHF AM, 2400 bit/s MSK audio): the envelope carries 1200 Hz where a bit differs from the one before it and 2400 Hz where it repeats.
// The tones decide each bit (NRZI, bit 0 at the start is arbitrary), and the SYN SYN SOH header (0x16 0x16 0x01, least significant bit first,
// either polarity) must match all 24 bits at one sample phase. Noise matches 24 bits with probability 2^-24, so a full header proves the mode.
Proof proveAcars(const HuntTarget& t, const cf32* iq, size_t n, double rate, double offHz) {
    Proof pr;
    const int d = std::max(1, (int)(rate / std::max(t.symRate * 8.0, 24000.0)));
    const double rOut = rate / d, sps = rOut / t.symRate;
    const auto z = channel(iq, n, rate, offHz, d);
    if (z.size() < (size_t)(sps * 64)) { pr.what = "too few samples"; return pr; }
    std::vector<double> a(z.size());
    double mean = 0;
    for (size_t i = 0; i < z.size(); i++) { a[i] = std::abs(z[i]); mean += a[i]; }
    mean /= (double)a.size();
    for (double& v : a) v -= mean;
    const double w1 = 2 * M_PI * 1200.0 / rOut, w2 = 2 * M_PI * 2400.0 / rOut;
    std::vector<int> hdr;
    for (unsigned byte : {0x16u, 0x16u, 0x01u}) for (int b = 0; b < 8; b++) hdr.push_back((byte >> b) & 1);
    bool ok = false;
    double best = 0;
    for (int k = 0; k < 8; k++) {
        std::vector<int> bits;
        int cur = 0;
        for (double s0 = sps * k / 8.0; s0 + sps <= (double)a.size(); s0 += sps) {
            const size_t lo = (size_t)std::ceil(s0), hi = std::min(a.size(), (size_t)(s0 + sps));
            std::complex<double> cm(0, 0), cs(0, 0);
            for (size_t j = lo; j < hi; j++) { cm += a[j] * std::polar(1.0, -w1 * (double)j); cs += a[j] * std::polar(1.0, -w2 * (double)j); }
            cur ^= std::norm(cm) > std::norm(cs) ? 1 : 0;   // 1200 Hz: the bit differs from the one before
            bits.push_back(cur);
        }
        for (size_t i = 0; i + 24 <= bits.size(); i++)
            for (int inv = 0; inv < 2; inv++) {
                int m = 0;
                for (int q = 0; q < 24; q++) m += ((bits[i + q] ^ inv) == hdr[(size_t)q]);
                best = std::max(best, m / 24.0);
                if (m == 24) ok = true;
            }
    }
    pr.ok = ok;
    pr.score = best;
    char b[96];
    snprintf(b, sizeof b, "%s SYN SYN SOH match=%.2f", t.name.c_str(), best);
    pr.what = b;
    return pr;
}

// VDL2 (D8PSK, 10.5 ksym/s): the 16 training symbols that open each burst, with the decoder's phase pattern. The differential phases of
// the training are correlated with the reference's: a constant carrier offset leaves the magnitude unchanged. A hit scores 0.8 or more;
// two hits at one sample phase prove the mode, and a single hit at 0.95 (a clean preamble) proves it alone. Noise scores about 0.26.
Proof proveVdl2(const HuntTarget& t, const cf32* iq, size_t n, double rate, double offHz) {
    Proof pr;
    const int d = std::max(1, (int)(rate / std::max(t.symRate * 8.0, 24000.0)));
    const double rOut = rate / d, sps = rOut / t.symRate;
    const auto z = channel(iq, n, rate, offHz, d);
    if (z.size() < (size_t)(sps * 64)) { pr.what = "too few samples"; return pr; }
    const int L = kVdl2PreambleSyms;
    int bestHits = 0;
    bool strong = false;
    double best = 0;
    for (int k = 0; k < 8; k++) {
        std::vector<cd> y;   // one averaged symbol per window at this sample phase
        for (double s0 = sps * k / 8.0; s0 + sps <= (double)z.size(); s0 += sps) {
            const size_t a = (size_t)s0, b = std::max(a + 1, std::min(z.size(), (size_t)(s0 + sps)));
            cd acc(0, 0);
            for (size_t j = a; j < b; j++) acc += z[j];
            y.push_back(acc / (double)(b - a));
        }
        int hits = 0;
        for (size_t i = 0; i + (size_t)L <= y.size(); i++) {
            double e = 0;
            for (int q = 0; q < L; q++) e += std::norm(y[i + q]);
            e /= L;
            cd D(0, 0);
            for (int q = 0; q + 1 < L; q++) {
                const double dp = (kVdl2PreamblePhase[q + 1] - kVdl2PreamblePhase[q]) * M_PI / 4;
                D += y[i + q + 1] * std::conj(y[i + q]) * std::polar(1.0, -dp);
            }
            const double sc = e > 0 ? std::abs(D) / (e * (L - 1)) : 0;
            best = std::max(best, sc);
            if (sc >= 0.8) {
                hits++;
                if (sc >= 0.95) strong = true;
                i += (size_t)L - 1;   // the rest of this training sequence
            }
        }
        bestHits = std::max(bestHits, hits);
    }
    pr.ok = bestHits >= 2 || strong;
    pr.score = std::min(best, 1.0);
    char b[96];
    snprintf(b, sizeof b, "%s training hits=%d score=%.2f", t.name.c_str(), bestHits, best);
    pr.what = b;
    return pr;
}

// HFDL (HF, 1800 baud PSK, carrier 1440 Hz above the dial frequency): every burst opens with the 127-symbol A sequence (BPSK, bit 0 = +1),
// which the reference holds as its first 127 entries. The carrier is not known to better than a few hundred hertz, so the symbols are correlated
// in 8-symbol chunks (coherent within about 60 Hz) at nine trial offsets 100 Hz apart, the chunk magnitudes are summed and divided by the total
// magnitude. Noise scores about 0.36; a proof needs 0.7.
Proof proveHfdl(const HuntTarget& t, const cf32* iq, size_t n, double rate, double offHz) {
    Proof pr;
    const int d = std::max(1, (int)(rate / (kHfdlBaud * 4.0)));
    const double rOut = rate / d, sps = rOut / kHfdlBaud;
    const auto z = channel(iq, n, rate, offHz + kHfdlCarrierHz, d);
    constexpr int kA = 127, kChunk = 8;
    if (z.size() < (size_t)(sps * (kA + 8))) { pr.what = "too few samples"; return pr; }
    const auto& ref = hfdlPreambleRef(0);
    double best = 0;
    for (int k = 0; k < 8; k++) {
        std::vector<cd> y;
        for (double s0 = sps * k / 8.0; s0 + sps <= (double)z.size(); s0 += sps) {
            const size_t a = (size_t)s0, b = std::max(a + 1, std::min(z.size(), (size_t)(s0 + sps)));
            cd acc(0, 0);
            for (size_t j = a; j < b; j++) acc += z[j];
            y.push_back(acc / (double)(b - a));
        }
        for (size_t i = 0; i + kA <= y.size(); i++) {
            double tot = 0;
            for (int q = 0; q < kA; q++) tot += std::abs(y[i + q]);
            if (tot <= 0) continue;
            for (int h = -4; h <= 4; h++) {
                double sum = 0;
                for (int c = 0; c < kA / kChunk; c++) {
                    cd acc(0, 0);
                    for (int q = c * kChunk; q < (c + 1) * kChunk; q++)
                        acc += y[i + q] * (double)ref[(size_t)q] * std::polar(1.0, -2 * M_PI * h * 100.0 * q / kHfdlBaud);
                    sum += std::abs(acc);
                }
                best = std::max(best, sum / tot);
            }
        }
    }
    pr.ok = best >= 0.7;
    pr.score = std::min(best, 1.0);
    char b[96];
    snprintf(b, sizeof b, "%s A-sequence score=%.2f", t.name.c_str(), best);
    pr.what = b;
    return pr;
}
// LoRa (chirp spread spectrum), dechirped: a symbol is an up-chirp that starts at -BW/2 + m BW / 2^SF and wraps inside the band. Multiplied by the
// conjugate of the plain up-chirp, its dominant part is a tone at the signed value of m times BW / 2^SF, so the strongest bin of the FFT of one
// dechirped symbol gives m. The channel is mixed to 0 Hz and decimated to at least 2 x BW. A proof needs the same value (+-1) in each of six
// preamble windows, each holding at least a fifth of its window's power. Meshtastic (SF11, 250 kHz) also needs the two sync symbols of 0x2B
// (lora::syncSymbol) right after its 16 preamble up-chirps, which are symbol 0.
std::vector<cd> loraUpChirp(size_t L, int sf, double bw, double outRate) {
    const double T = std::ldexp(1.0, sf) / bw;
    std::vector<cd> u(L);
    double ph = 0;
    for (size_t k = 0; k < L; k++) {
        double f = -bw / 2 + (bw / T) * ((double)k / outRate);
        f = std::fmod(f + bw / 2, bw); if (f < 0) f += bw;
        u[k] = cd(std::cos(ph), std::sin(ph));
        ph += 2 * M_PI * (f - bw / 2) / outRate;
    }
    return u;
}

// The symbol value of the window at z[at ..] (one symbol long) and its share of the window's power (the peak bin and its neighbours)
int loraSymbol(const std::vector<cd>& z, size_t at, const std::vector<cd>& u, int sf, double bw, double outRate, double& share) {
    const size_t L = u.size();
    size_t N = 1;
    while (N < L) N <<= 1;
    std::vector<cd> b(N, cd(0, 0));
    for (size_t k = 0; k < L; k++) b[k] = z[at + k] * std::conj(u[k]);
    fft(b);
    double tot = 0;
    for (const auto& v : b) tot += std::norm(v);
    size_t best = 0;
    for (size_t k = 1; k < N; k++) if (std::norm(b[k]) > std::norm(b[best])) best = k;
    double pk = 0;
    for (long d = -1; d <= 1; d++) pk += std::norm(b[(size_t)((long)best + d + (long)N) % N]);
    share = tot > 0 ? pk / tot : 0;
    const double signedBin = best < N / 2 ? (double)best : (double)best - (double)N;
    const long M = 1L << sf;
    long m = std::lround(signedBin * outRate / (double)N * M / bw);
    return (int)(((m % M) + M) % M);
}

Proof proveLoraChirp(const HuntTarget& t, const cf32* iq, size_t n, double rate, double offHz, bool meshtastic) {
    Proof pr;
    constexpr int K = 6, kPhases = 16;
    constexpr double kMinShare = 0.2;
    constexpr uint8_t kMeshtasticSync = 0x2B;
    struct Cfg { int sf; double bw; };
    std::vector<Cfg> cfgs;
    if (meshtastic) cfgs.push_back({11, 250e3});
    else for (int sf = 7; sf <= 12; sf++) for (double bw : {125e3, 250e3}) cfgs.push_back({sf, bw});
    const int need = meshtastic ? 18 : K;
    std::map<int, std::vector<cd>> chans;   // decimation -> channel samples (shared by the spreading factors of one bandwidth)
    bool fits = false;
    double best = 0;
    for (const auto& c : cfgs) {
        const int d = std::max(1, (int)(rate / (2 * c.bw)));
        const double outRate = rate / d;
        if (outRate < 2 * c.bw) continue;
        const size_t L = (size_t)std::lround(std::ldexp(1.0, c.sf) * outRate / c.bw);
        if (!chans.count(d)) chans[d] = channel(iq, n, rate, offHz, d);
        const auto& z = chans[d];
        if (z.size() < L * (size_t)(need + 1)) continue;
        fits = true;
        const auto u = loraUpChirp(L, c.sf, c.bw, outRate);
        for (int p = 0; p < kPhases; p++) {
            const size_t s = L * (size_t)p / kPhases;
            if (s + L * (size_t)need > z.size()) break;
            double share = 0;
            const int m0 = loraSymbol(z, s, u, c.sf, c.bw, outRate, share);
            double worst = share;
            bool ok = true;
            const long M = 1L << c.sf;
            auto near = [&](int got, long want) { long df = (long)got - want; if (df < 0) df = -df; df %= M; return std::min(df, M - df) <= 1; };
            for (int w = 1; w < K && ok; w++) {
                const int m = loraSymbol(z, s + L * (size_t)w, u, c.sf, c.bw, outRate, share);
                ok = near(m, m0) && share >= kMinShare;
                worst = std::min(worst, share);
            }
            if (ok && meshtastic) {
                ok = near(m0, 0) && worst >= kMinShare;
                for (int i = 0; i < 2 && ok; i++) {
                    const int m = loraSymbol(z, s + L * (size_t)(16 + i), u, c.sf, c.bw, outRate, share);
                    ok = near(m, lora::syncSymbol(kMeshtasticSync, i, c.sf)) && share >= kMinShare;
                    worst = std::min(worst, share);
                }
            }
            if (ok && worst > best) best = worst;
            if (ok) {
                pr.ok = true;
                pr.score = std::min(worst, 1.0);
                char b[128];
                snprintf(b, sizeof b, "%s SF%d %.0f kHz preamble%s score=%.2f", t.name.c_str(), c.sf, c.bw / 1e3,
                         meshtastic ? " and sync 0x2B" : "", worst);
                pr.what = b;
                return pr;
            }
        }
    }
    if (!fits) { pr.what = "too few samples"; return pr; }
    pr.score = std::min(best, 1.0);
    char b[96];
    snprintf(b, sizeof b, "%s no chirp preamble, best share=%.2f", t.name.c_str(), best);
    pr.what = b;
    return pr;
}
}  // namespace

// "any": every registered proof in registry order (the learned order is not wired yet); the first that proves holds, else the best score
// Sweep only: the signals of one hop's power spectrum (DC in the middle). The floor is a low percentile of the usable middle (a crowded band
// has more signal than noise, so the median would sit on the signals); runs of bins above floor + thr, with gaps of up to two bins
// bridged, are one signal each: its frequency is the strongest bin, its width the run.
std::vector<SweepSignal> sweepSignals(const std::vector<double>& sp, double rate, double thrDb) {
    std::vector<SweepSignal> out;
    const size_t N = sp.size();
    if (N < 256) return out;
    const size_t lo = N / 8, hi = N - N / 8;
    // a local floor: the radio's filter makes the hop's edges quieter than its middle, so one floor for the hop would sit low.
    // Per segment: the noise mean from the 20th percentile (a noise power bin is exponential: its 20th percentile is 0.223 of the
    // mean); a bin's floor is the lowest of its segment and the two beside it, so a segment full of signals takes its neighbour's.
    const size_t S = 16, seg = (hi - lo) / S;
    std::vector<double> sf(S);
    for (size_t k = 0; k < S; k++) {
        std::vector<double> v(sp.begin() + (long)(lo + k * seg), sp.begin() + (long)(lo + (k + 1) * seg));
        std::nth_element(v.begin(), v.begin() + v.size() / 5, v.end());
        sf[k] = std::max(v[v.size() / 5] / 0.223, 1e-30);
    }
    auto floorAt = [&](size_t i) {
        const size_t k = std::min(S - 1, (i - lo) / seg);
        double f = sf[k];
        if (k > 0) f = std::min(f, sf[k - 1]);
        if (k + 1 < S) f = std::min(f, sf[k + 1]);
        return f;
    };
    const double gain = std::pow(10.0, thrDb / 10.0);
    const double binHz = rate / (double)N;
    const size_t end = lo + S * seg;
    size_t i = lo;
    while (i < end) {
        if (sp[i] < floorAt(i) * gain) { i++; continue; }
        size_t a = i, b = i, pk = i, gap = 0;
        for (size_t k = i + 1; k < end; k++) {
            if (sp[k] >= floorAt(k) * gain) { b = k; gap = 0; if (sp[k] > sp[pk]) pk = k; }
            else if (++gap > 2) break;
        }
        i = b + 1;
        if (b - a + 1 < 2) continue;   // one bin alone: a spike, not a signal
        SweepSignal g;
        g.offHz = (0.5 * (double)(a + b) - (double)(N / 2)) * binHz;   // the middle of the run: steady while the modulation moves the peak
        g.bwHz = (double)(b - a + 1) * binHz;
        g.snrDb = 10 * std::log10(sp[pk] / floorAt(pk));
        out.push_back(g);
    }
    return out;
}

// FM (voice or broadcast): the envelope of an FM carrier is flat, noise is not (Rayleigh: spread / mean about 0.52)
Proof proveFm(const HuntTarget& t, const cf32* iq, size_t n, double rate, double offHz, bool wide) {
    Proof pr;
    const double want = wide ? 240000.0 : 24000.0;
    const int d = std::max(1, (int)(rate / want));
    auto z = channel(iq, n, rate, offHz, d);
    if (z.size() < 256) { pr.what = "too few samples"; return pr; }
    double m = 0, s2 = 0;
    for (const auto& v : z) m += std::abs(v);
    m /= (double)z.size();
    for (const auto& v : z) { const double e = std::abs(v) - m; s2 += e * e; }
    const double cv = m > 0 ? std::sqrt(s2 / (double)z.size()) / m : 1;
    const double lim = wide ? 0.25 : 0.20;
    pr.ok = cv < lim;
    pr.score = std::max(0.0, 1.0 - cv / 0.52);
    char b[96];
    snprintf(b, sizeof b, "%s envelope spread %.2f (FM below %.2f)", t.name.c_str(), cv, lim);
    pr.what = b;
    return pr;
}

static Proof proveAny(const cf32* iq, size_t n, double rate, double offHz) {
    Proof best;
    for (const auto& u : huntTargets()) {
        if (u.id == kHuntAnyId || u.id == kHuntSweepId || u.id == "tetra" || u.id == "hfdl" || u.id == "ble" || u.id == "aprs" || u.id == "ais") continue;   // not proven reliable yet
        Proof p = proveTarget(u, iq, n, rate, offHz);
        if (p.ok) return p;
        if (best.what.empty() || p.score > best.score) best = p;
    }
    return best;
}

Proof proveTarget(const HuntTarget& t, const cf32* iq, size_t n, double rate, double offHz) {
    if (t.id == kHuntAnyId) return proveAny(iq, n, rate, offHz);
    Proof pr;
    if (t.id == "pocsag") pr = provePocsag(t, iq, n, rate, offHz);
    else if (t.id == kHuntSweepId) { pr.what = "sweep only"; return pr; }
    else if (t.id == "am") pr = proveAm(t, iq, n, rate, offHz);
    else if (t.id == "nfm" || t.id == "wfm") pr = proveFm(t, iq, n, rate, offHz, t.id == "wfm");
    else if (t.id == "aprs" || t.id == "ais") pr = proveHdlc(t, iq, n, rate, offHz);
    else if (t.id == "ble") pr = proveBle(t, iq, n, rate, offHz);
    else if (t.id == "adsb") pr = proveAdsb(t, iq, n, rate, offHz);
    else if (t.id == "acars") pr = proveAcars(t, iq, n, rate, offHz);
    else if (t.id == "vdl2") pr = proveVdl2(t, iq, n, rate, offHz);
    else if (t.id == "hfdl") pr = proveHfdl(t, iq, n, rate, offHz);
    else if (t.id == "lora" || t.id == "meshtastic") pr = proveLoraChirp(t, iq, n, rate, offHz, t.id == "meshtastic");
    else pr = proveSync(t, iq, n, rate, offHz);
    if (pr.ok) pr.mode = t.id;
    return pr;
}

HuntUnknown describeUnknown(const cf32* iq, size_t n, double rate, double offHz, double freqHz, const HuntCandidate& c) {
    HuntUnknown u;
    u.freqHz = freqHz; u.snrDb = c.snrDb; u.bwHz = c.bwHz;
    Proof best, guessProof;
    std::string bestId, guessId;
    for (const auto& t : huntTargets()) {
        if (t.id == kHuntAnyId || t.id == kHuntSweepId) continue;
        const Proof p = proveTarget(t, iq, n, rate, offHz);
        if (p.ok) continue;   // a confirmed proof is not a partial guess; a constant-envelope FM proof passes on any steady carrier, speech included
        if (bestId.empty() || p.score > best.score) { best = p; bestId = t.id; }
        // a guess needs hits over several windows (two or more, under the proof's own threshold), never one best-window statistic
        if (p.hits >= 2 && (guessId.empty() || p.score > guessProof.score)) { guessProof = p; guessId = t.id; }
    }
    u.guess = !guessId.empty() && guessProof.score >= kHuntGuessMin ? guessId : std::string();
    char b[160];
    std::snprintf(b, sizeof b, "%s, snr %.1f dB, width %.1f kHz", best.what.c_str(), c.snrDb, c.bwHz / 1e3);
    u.evidence = b;
    return u;
}

// ---------------- stage 1 ----------------
// The averaged power spectrum of a hop: kLookBins linear bins, DC in the middle; empty when the capture is shorter than one frame.
std::vector<double> hopPower(const cf32* iq, size_t n) {
    const size_t N = kLookBins;
    std::vector<double> sp;
    if (n < N) return sp;
    std::vector<double> pw(N, 0.0);
    int avg = 0;
    for (size_t s = 0; s + N <= n; s += N / 2, avg++) {
        std::vector<cd> a(N);
        for (size_t i = 0; i < N; i++) a[i] = cd(iq[s + i].real(), iq[s + i].imag()) * (0.5 - 0.5 * std::cos(2 * M_PI * (double)i / (double)N));
        fft(a);
        for (size_t i = 0; i < N; i++) pw[i] += std::norm(a[i]);
    }
    if (avg == 0) return sp;
    sp.assign(N, 0.0);
    for (size_t i = 0; i < N; i++) sp[(i + N / 2) % N] = pw[i] / avg;
    return sp;
}

std::vector<HuntCandidate> huntLook(const cf32* iq, size_t n, double rate, const HuntTarget& t, double bwHz, double thr, const LookLearn* ll, LookOut* lookOut) {
    return huntLookPower(hopPower(iq, n), rate, t, bwHz, thr, ll, lookOut);
}

std::vector<HuntCandidate> huntLookPower(const std::vector<double>& sp, double rate, const HuntTarget& t, double bwHz, double thr, const LookLearn* ll, LookOut* lookOut) {
    std::vector<HuntCandidate> out;
    const size_t N = sp.size();
    if (N < 64) return out;
    // the usable middle 75 %
    const size_t lo = N / 8, hi = N - N / 8;
    std::vector<double> sorted(sp.begin() + lo, sp.begin() + hi);
    std::nth_element(sorted.begin(), sorted.begin() + sorted.size() / 2, sorted.end());
    const double floorBin = std::max(sorted[sorted.size() / 2], 1e-30);
    if (lookOut) {
        lookOut->floorDb = 10 * std::log10(floorBin);
        lookOut->specDb.resize(N);
        for (size_t i = 0; i < N; i++) lookOut->specDb[i] = (float)(10 * std::log10(std::max(sp[i], 1e-30)));
    }
    const double binHz = rate / (double)N;
    const double chW = std::max(bwHz > 0 ? bwHz : t.bwHz, 1.0);
    const int half = std::max(1, (int)std::lround(chW / binHz / 2));
    const double maxBw = chW * 2.4;
    // channel power by a sliding sum; peaks are local maxima of it
    std::vector<double> cp(N, 0.0);
    for (size_t i = lo + half; i + half < hi; i++) {
        double s = 0;
        for (int k = -half; k <= half; k++) s += sp[i + k];
        cp[i] = s;
    }
    const double need = std::pow(10.0, thr / 10.0) * floorBin * (2 * half + 1);
    // the learned threshold of the bin (once the noise model has a sweep), else the global one
    const bool learned = ll && ll->L && ll->L->learn.sweeps() > 0;
    auto cleared = [&](size_t i, double cpi) {
        if (!learned || ll->binBase + i >= ll->L->learn.bins()) return cpi >= need;
        const double meanDb = 10 * std::log10(std::max(cpi, 1e-30) / (2 * half + 1));
        return meanDb > ll->L->learn.thresholdDb(ll->binBase + i) + ll->raiseDb;
    };
    for (size_t i = lo + half; i + half < hi; i++) {
        if (!cleared(i, cp[i])) continue;
        bool pk = true;
        for (int k = -half; k <= half && pk; k++) if (k != 0 && cp[i + k] > cp[i]) pk = false;
        if (!pk) continue;
        // width: the contiguous bins within 20 dB of the strongest bin around the peak
        size_t pb = i;
        for (int k = -half; k <= half; k++) if (sp[i + k] > sp[pb]) pb = i + k;
        const double edge = sp[pb] * 0.01;
        size_t a = pb, b = pb;
        while (a > lo && sp[a - 1] >= edge) a--;
        while (b + 1 < hi && sp[b + 1] >= edge) b++;
        const double bw = (double)(b - a + 1) * binHz;
        if (bw > maxBw && t.id != kHuntSweepId) continue;   // sweep only lists signals of any width
        HuntCandidate c;
        c.offHz = ((double)i - (double)(N / 2)) * binHz;
        c.peakOffHz = ((double)pb - (double)(N / 2)) * binHz;
        c.snrDb = 10 * std::log10(cp[i] / (floorBin * (2 * half + 1)));
        c.bwHz = bw;
        out.push_back(c);
        if (lookOut) lookOut->peaks.push_back(scan::SweepPeak{(ll ? ll->centreHz : 0.0) + c.peakOffHz,
            (float)(10 * std::log10(std::max(cp[i], 1e-30) / (2 * half + 1))), (float)(b - a + 1)});
        // the noise model learns the floor here, not the carrier: a steady carrier would otherwise pull its bins' median up to its own level,
        // and the learned gate would then block that carrier at its own bin
        if (lookOut && lookOut->specDb.size() == N)
            for (int k = -half; k <= half; k++) lookOut->specDb[i + k] = (float)lookOut->floorDb;
        i += (size_t)half;
    }
    std::sort(out.begin(), out.end(), [](const HuntCandidate& x, const HuntCandidate& y) { return x.snrDb > y.snrDb; });
    return out;
}

// The power inside a channel of widthHz around offHz (the lock picks the strongest of three neighbouring rasters: a signal spills into them)
static double channelEnergy(const cf32* x, size_t n, double rate, double offHz, double widthHz) {
    const auto z = channel(x, n, rate, offHz, std::max(1, (int)(rate / (widthHz * 1.5))));
    double e = 0;
    for (const auto& v : z) e += std::norm(v);
    return e;
}

// ---------------- the hunt ----------------
bool Hunter::run(sweep::SweepSource& src, const std::atomic<bool>* cancel, HuntLock& lock, std::string& err) {
    const HuntTarget* t = huntTarget(cfg_.target);
    if (!t) { err = "unknown target mode"; return false; }
    RadioProfile rp = prof_;
    rp.rateHz = src.sampleRate();
    su_ = huntSetup(cfg_.range, *t, cfg_.bwHz, rp, cfg_.settleSec);
    if (cfg_.calibrate) {
        const double s = sweep::calibrateSettle(src, cfg_.range.loHz, std::min(cfg_.range.hiHz, cfg_.range.loHz + su_.stepHz), err);
        if (s < 0) return false;
        su_.settleSec = s;
    }
    st_ = HuntStats();
    st_.settleSec = su_.settleSec;
    const double rate = src.sampleRate();
    const double hopSpan = rp.rateHz * rp.usableFrac;
    const size_t nLook = (size_t)std::max(3072.0, su_.dwellSec * rate);
    const size_t nProof = (size_t)(su_.confirmSec * rate);
    scan::ScanLearn* L = cfg_.learn;
    const double binHz = rate / (double)kLookBins;
    // a comb's lines are equal in level; a carrier that sits on the same grid at a clearly different level is not one of them
    scan::CombParams combParams;
    combParams.binHz = binHz;
    combParams.levelTolDb = 2.0f;
    auto lockLearn = [this]() { return cfg_.learnMu ? std::unique_lock<std::mutex>(*cfg_.learnMu) : std::unique_lock<std::mutex>(); };
    std::map<long, int> fails;
    std::map<long, HuntUnknown> unknown;   // the guess is worked out once per frequency
    // AM: a carrier with no modulation yet (the transmitter keyed up, or a speech pause of a long broadcast such as a Volmet) is no failed proof:
    // it is looked at again after a growing delay (a steady birdie costs one short look every half minute), and it is never learned as a spur
    struct Pend { double next = 0, step = 0.25; };
    std::map<long, Pend> pend;
    const bool amTarget = t->id == "am";
    std::vector<int> order(su_.hops > 0 ? su_.hops : 0);
    for (int h = 0; h < su_.hops; h++) order[h] = h;
    double clock = 0;
    for (;;) {
        st_.passes++;
        if (L) {   // revisit order: hops over channels this location was active on come first, the rest keep the sweep order
            auto g = lockLearn();
            std::vector<double> chF;
            for (const auto& c : L->learn.channels()) chF.push_back(c.freqHz);
            if (!chF.empty() && su_.hops > 0) {
                const std::vector<double> w = L->learn.weights(chF, cfg_.epochS + clock);
                std::vector<double> hopW(su_.hops, 0.0);
                for (size_t i = 0; i < chF.size(); i++) {
                    const long h = std::clamp(std::lround((chF[i] - cfg_.range.loHz - hopSpan / 2) / su_.stepHz), 0L, (long)su_.hops - 1);
                    hopW[h] = std::max(hopW[h], w[i]);
                }
                std::stable_sort(order.begin(), order.end(), [&](int x, int y) { return hopW[x] > hopW[y]; });
            }
        }
        std::vector<float> passDb;                  // the pass as one sweep for the noise model: kLookBins per hop, hop order by index
        std::vector<scan::SweepPeak> passPeaks;     // the peaks of the pass for the spur database
        if (L) passDb.assign((size_t)su_.hops * kLookBins, -200.0f);
        for (int oi = 0; oi < su_.hops; oi++) {
            const int h = order[oi];
            if (cancel && cancel->load()) { err.clear(); return false; }
            if (clock >= cfg_.maxSec) { st_.elapsedSec = clock; return false; }
            const double centre = std::min(cfg_.range.loHz + hopSpan / 2 + h * su_.stepHz, std::max(cfg_.range.loHz + hopSpan / 2, cfg_.range.hiHz - hopSpan / 2));
            if (!src.retune(centre, err)) return false;
            src.discard(su_.settleSec);
            clock += su_.settleSec;
            std::vector<cf32> look(nLook);
            if (src.capture(look.data(), nLook) < nLook) { err = "the source ended"; return false; }
            clock += (double)nLook / rate;
            st_.hops++;
            const std::vector<double> sp = hopPower(look.data(), look.size());
            if (trace_) trace_->addHop(centre, rate, hopSpan, sp.data(), sp.size(), clock);
            std::vector<HuntCandidate> cands;
            if (L) {   // stage 1 with the learned gate: per-bin thresholds, then comb lines, spurs and lockouts drop out
                const int band = (int)std::floor(centre / 1e6);
                const double now = cfg_.epochS + clock;
                LookLearn ll;
                ll.L = cfg_.learnedGate ? L : nullptr; ll.binBase = (size_t)h * kLookBins; ll.centreHz = centre; ll.raiseDb = 0;
                LookOut lo;
                auto g = lockLearn();
                ll.raiseDb = L->guard.raiseDb(band);
                cands = huntLookPower(sp, rate, *t, cfg_.bwHz, cfg_.thresholdDb, &ll, &lo);
                L->guard.update(band, lo.floorDb, now);
                if (lo.specDb.size() == kLookBins) std::copy(lo.specDb.begin(), lo.specDb.end(), passDb.begin() + (long)(h * kLookBins));
                if (!amTarget) passPeaks.insert(passPeaks.end(), lo.peaks.begin(), lo.peaks.end());   // AM: a steady carrier may start to speak
                const std::vector<double> comb = scan::findComb(lo.peaks, combParams);
                cands.erase(std::remove_if(cands.begin(), cands.end(), [&](const HuntCandidate& c) {
                    const double f = centre + c.peakOffHz;
                    for (double cf : comb) if (std::fabs(cf - f) <= binHz) return true;
                    const double fs = std::round(f / su_.channelHz) * su_.channelHz;   // lockouts are kept on the raster
                    return (!amTarget && L->spurs.isSpur(f)) || L->locks.isLockedNear((int64_t)std::lround(fs), su_.channelHz * 0.5, now) || L->locks.isLockedNear((int64_t)std::lround(f), su_.channelHz * 0.5, now);
                }), cands.end());
            } else {
                cands = huntLookPower(sp, rate, *t, cfg_.bwHz, cfg_.thresholdDb);
            }
            if (t->id == kHuntSweepId) {   // sweep only: one row per signal of this hop (any width), nothing is captured or proven
                for (const SweepSignal& g : sweepSignals(sp, rate, cfg_.thresholdDb)) {
                    const double f = centre + g.offHz;
                    if (f < cfg_.range.loHz || f > cfg_.range.hiHz) continue;
                    st_.candidates++;
                    if (!cfg_.onUnknown) continue;
                    HuntUnknown u; u.freqHz = f; u.snrDb = g.snrDb; u.bwHz = g.bwHz;
                    char b[64]; std::snprintf(b, sizeof b, "signal, snr %.1f dB, width %.1f kHz", g.snrDb, g.bwHz / 1e3); u.evidence = b;
                    cfg_.onUnknown(u);
                }
                continue;
            }
            // snap to the raster, drop learned spurs, keep the best few
            std::vector<HuntCandidate> keep;
            for (auto c : cands) {
                const double f = centre + c.offHz;
                const double fs = std::round(f / su_.channelHz) * su_.channelHz;
                if (fs < cfg_.range.loHz - su_.channelHz || fs > cfg_.range.hiHz + su_.channelHz) continue;
                const auto it = fails.find((long)std::lround(fs / su_.channelHz));
                if (it != fails.end() && it->second >= cfg_.learnAfter) continue;
                const auto pd = pend.find((long)std::lround(fs / su_.channelHz));
                if (pd != pend.end() && clock < pd->second.next) continue;
                c.offHz = fs - centre;
                keep.push_back(c);
                if (keep.size() >= 4) break;
            }
            if (keep.empty()) continue;
            // stage 2 runs on what is already captured (the look counts) and is retried after every short chunk: lock at the first chunk that proves
            std::vector<cf32> proof = look;
            const size_t nChunk = std::max<size_t>((size_t)(0.025 * rate), 4096);
            const size_t nMax = nLook + nProof;
            bool locked = false;
            std::vector<char> isPend(keep.size(), 0);
            while (!locked) {
                const size_t take = std::min(nChunk, nMax > proof.size() ? nMax - proof.size() : (size_t)0);
                if (take == 0) break;
                const size_t at = proof.size();
                proof.resize(at + take);
                if (src.capture(proof.data() + at, take) < take) { err = "the source ended"; return false; }
                clock += (double)take / rate;
                for (size_t ci = 0; ci < keep.size() && !locked; ci++) {
                    const auto& c = keep[ci];
                    const Proof pr = proveTarget(*t, proof.data(), proof.size(), rate, c.offHz);
                    isPend[ci] = pr.pending ? 1 : 0;
                    if (!pr.ok) continue;
                    double off = c.offHz, bestE = channelEnergy(proof.data(), proof.size(), rate, off, su_.channelHz);
                    for (double dOff : {-su_.channelHz, su_.channelHz}) {
                        const double e = channelEnergy(proof.data(), proof.size(), rate, c.offHz + dOff, su_.channelHz);
                        if (e > bestE) { bestE = e; off = c.offHz + dOff; }
                    }
                    PreRoll ring(proof.size());
                    ring.push(proof.data(), proof.size());
                    st_.candidates++;
                    lock.locked = true;
                    lock.freqHz = centre + off;
                    lock.mode = pr.mode;
                    lock.proof = pr.what;
                    lock.preroll = ring.take();
                    lock.rateHz = rate;
                    lock.offHz = off;
                    lock.snrDb = c.snrDb;
                    st_.elapsedSec = st_.lockLatencySec = clock;
                    locked = true;
                    if (L) {   // a proven hit: the lockout clears and the channel's activity is recorded
                        auto g = lockLearn();
                        L->locks.reportOpen((int64_t)std::lround(lock.freqHz), true, cfg_.epochS + clock);
                        L->learn.recordHit(lock.freqHz, cfg_.epochS + clock, (double)proof.size() / rate, t->id, pr.what);
                    }
                }
            }
            if (locked) return true;
            for (size_t ci = 0; ci < keep.size(); ci++) {
                const auto& c = keep[ci];
                if (isPend[ci]) {   // carrier without modulation: wait, then look again (the delay doubles up to 30 s)
                    Pend& pd = pend[(long)std::lround((centre + c.offHz) / su_.channelHz)];
                    pd.next = clock + pd.step;
                    pd.step = std::min(pd.step * 2, 30.0);
                    continue;
                }
                st_.candidates++;
                st_.falseCandidates++;
                const long key = (long)std::lround((centre + c.offHz) / su_.channelHz);
                if (++fails[key] == cfg_.learnAfter) st_.learned++;
                if (L) {   // an open with no proof: counts toward the frequency's lockout (also when no callback is set)
                    auto g = lockLearn();
                    L->locks.reportOpen((int64_t)std::lround(centre + c.offHz), false, cfg_.epochS + clock);
                }
                if (!cfg_.onUnknown) continue;
                auto it = unknown.find(key);
                if (it == unknown.end()) {
                    if (t->id == kHuntSweepId) {   // sweep only: the row is the signal's level and width, no proofs are tried
                        HuntUnknown u; u.freqHz = centre + c.offHz; u.snrDb = c.snrDb; u.bwHz = c.bwHz;
                        char b[64]; std::snprintf(b, sizeof b, "signal, snr %.1f dB, width %.1f kHz", c.snrDb, c.bwHz / 1e3); u.evidence = b;
                        it = unknown.emplace(key, u).first;
                    } else it = unknown.emplace(key, describeUnknown(proof.data(), proof.size(), rate, c.offHz, centre + c.offHz, c)).first;
                }
                cfg_.onUnknown(it->second);
            }
        }
        if (L) {   // one full pass is one sweep of the learning: the noise model and the steady carriers
            auto g = lockLearn();
            L->learn.observe(passDb, cfg_.epochS + clock);
            L->spurs.observe(passPeaks, cfg_.epochS + clock);
            L->spurs.age(cfg_.epochS + clock);
        }
    }
}

}  // namespace fastscan
}  // namespace dect2

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// LR-FHSS receiver (see lrfhss_rx.h). The packet format is in lrfhss.h.
//
// Front end: the input is shifted by the signal offset and resampled to Np x 488.28125 Hz (Np = 1024, 2048 or 4096), so one symbol is Np samples
// and one FFT bin is one symbol rate. A ring keeps the last 0.8 s. Every Np samples (one symbol) an FFT updates a smoothed power per bin.
// A bin group that stays above a per-bin noise floor is a carrier candidate. After 144 symbols the window of the candidate is mixed to its
// carrier and cut into 1/16-symbol sums: sliding sums over one symbol are the integrate-and-dump values, and the phase step between two of them,
// half a symbol apart from the symbol edges, is the GMSK bit (+-pi/2 times 0.89). The squared steps have a spectral line at the symbol rate
// whose phase is the carrier error (a multiple of 244 Hz is a polarity flip, which the sync word settles) and whose position is the timing.
// The 32-bit sync word is correlated in both polarities and the header is decoded (CRC-8). The header names the hop sequence, so every payload
// fragment's carrier is known; its time is found by fitting one inter-hop gap to the energy edges of all fragments. Fragments are cut from the
// ring as soon as they are complete (short 1/16-symbol sum arrays, nothing else is kept), and the soft symbols go to the payload decoder.
#include "dect2/lrfhss/lrfhss_rx.h"
#include "dect2/lrfhss/lrfhss.h"
#include "dect2/dsp/fftutil.h"
#include "dect2/lorawan/lorawan_plan.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <functional>
#include <mutex>
#include <random>
#include <vector>

namespace dect2 {

namespace {
using lrfhss::kSymRate;
typedef std::complex<float> cf;
typedef std::complex<double> cd;
constexpr int kCh = 16;                 // sums per symbol
constexpr int kPre = 26, kWinSyms = 170, kTrigger = 144;   // header window: from 26 symbols before the first detection, 170 symbols long
constexpr double kDet = 1.6;            // detection: three-bin power over 1.6 x the floor
constexpr int kWarm = 48;
constexpr double kAlpha = 1.0 / 16.0;
constexpr double kOdd = 244.140625;
constexpr size_t kMaxPkts = 16;

double nowUtc() { return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count(); }

struct Trk { int k = 0; int64_t b0 = 0, bLast = 0; int missed = 0; bool evaluated = false, matched = false; float best = 0; double f0 = 0; };
struct HdrFound { lrfhss::Header h; double t = 0, f = 0; float snr = 0, level = 0; };
struct Rep { int idx; double t; double f; };
struct Frag {
    bool ok = false;
    int64_t r0 = 0;
    int L = 0;
    std::vector<cf> Z;          // integrate-and-dump sums every 1/16 symbol
    std::vector<double> Pe;     // prefix sums of |Z|^2
    float Pt = 0;               // plateau power
    double mu = 0, cmin = 0, cmax = 0;
    int Smin = 0, Smax = -1, Sbest = 0;
};
struct Pkt {
    lrfhss::Header h;
    int bw = 0, nGrid = 0, nf = 0, headersMax = 1;
    std::vector<int> pos;
    std::vector<Rep> reps;
    double anchorT = 0, anchorF = 0; int anchorIdx = 0;
    double fCentre = 0, tEnd = 0;
    double gap = lrfhss::kGapSyms, gapSig = 2.5;
    int nextFrag = 0;
    std::vector<Frag> frags;
    float snr = 0, level = 0;
};

void makeZ(const std::vector<cf>& W, std::vector<cf>& Z) {
    const int N = (int)W.size();
    Z.clear();
    if (N < kCh) return;
    const int nZ = N - kCh + 1;
    Z.resize((size_t)nZ);
    cd s(0, 0);
    for (int i = 0; i < kCh; i++) s += cd(W[i].real(), W[i].imag());
    Z[0] = cf((float)s.real(), (float)s.imag());
    for (int m = 1; m < nZ; m++) {
        s += cd(W[m + kCh - 1].real(), W[m + kCh - 1].imag()) - cd(W[m - 1].real(), W[m - 1].imag());
        Z[m] = cf((float)s.real(), (float)s.imag());
    }
}
inline cf stepOf(const cf* Z, int m) { return Z[m] * std::conj(Z[m - kCh]); }
}

struct LrfhssReceiver::Impl {
    std::mutex mu;
    std::function<void(const std::string&)> log;
    double rate = 0, offsetHz = 0;
    int ocwKhz = 0, ocwCur = 0;   // ocwKhz: the setting (under mu); ocwCur: the copy the sample thread uses
    LrfhssTelemetry pub;
    std::atomic<bool> resetReq{true}, offsetReq{false}, clearReq{false};
    double curRate = 0;
    bool running = false;

    // front end
    int Np = 0, D = 0;
    double fsO = 0;
    cd rot{1, 0}, rotStep{1, 0};
    bool direct = true;
    std::vector<cf> rin;
    double rpos = 8;
    std::vector<float> taps;
    static constexpr int kPh = 64;
    std::vector<cf> ring;
    int64_t ringLen = 0, nOut = 0, nIn = 0;
    size_t wr = 0;
    double nextReport = 0, secPow = 0;
    int secN = 0;
    std::vector<float> levelHist;
    double t0 = 0;
    // detector
    std::unique_ptr<Fft> fft;
    std::vector<cf> fbuf;
    std::vector<float> S, Nb, Ev, Tv, tmp;
    double noise = 1;
    std::vector<Trk> trks;
    std::vector<Pkt> pkts;
    struct Seen { std::vector<uint8_t> phy; double fc, t; };
    std::vector<Seen> recent;
    std::vector<LrfhssPacketRow> rows;
    uint64_t okTotal = 0, badTotal = 0;
    float lastSnr = 0, lastLevel = -200;
    double lastCfo = 0;
    bool changed = true;

    void resetState() {
        double off; int ocw;
        std::function<void(const std::string&)> cb;
        { std::lock_guard<std::mutex> lk(mu); curRate = rate; off = offsetHz; ocw = ocwKhz; cb = log; }
        (void)ocw;
        running = curRate >= lrfhssTuning().minSampleRate - 1;
        trks.clear(); pkts.clear(); recent.clear();
        rot = cd(1, 0);
        nOut = 0; nIn = 0; nextReport = 0; secPow = 0; secN = 0; wr = 0;
        if (running) {
            Np = 1024;
            if (curRate >= 2048.0 * kSymRate * 0.9999) Np = 2048;
            if (curRate >= 4096.0 * kSymRate * 0.9999) Np = 4096;
            D = Np / kCh;
            fsO = Np * kSymRate;
            direct = std::fabs(curRate - fsO) < 1e-6 * fsO;
            const int nBlk = (int)std::ceil(0.8 * fsO / Np);
            ringLen = (int64_t)nBlk * Np;
            ring.assign((size_t)ringLen, cf(0, 0));
            fft = std::make_unique<Fft>(Np);
            fbuf.assign((size_t)Np, cf(0, 0));
            S.assign((size_t)Np, 0.f); Nb.assign((size_t)Np, 0.f); Ev.assign((size_t)Np, 0.f); Tv.assign((size_t)Np, 0.f); tmp.assign((size_t)Np, 0.f);
            noise = 1;
            rin.assign(16, cf(0, 0)); rpos = 8;
            if (!direct) {
                const double c = std::min(1.0, fsO / curRate);
                taps.assign((size_t)(kPh + 1) * 16, 0.f);
                for (int ph = 0; ph <= kPh; ph++) {
                    const double fr = (double)ph / kPh;
                    double sum = 0;
                    double hh[16];
                    for (int i = 0; i < 16; i++) {
                        const double t = (i - 7) - fr;
                        const double a = M_PI * c * t;
                        const double sinc = std::fabs(a) < 1e-9 ? 1.0 : std::sin(a) / a;
                        const double w = std::fabs(t) < 8.0 ? 0.5 * (1.0 + std::cos(M_PI * t / 8.0)) : 0.0;
                        hh[i] = c * sinc * w; sum += hh[i];
                    }
                    for (int i = 0; i < 16; i++) taps[(size_t)ph * 16 + i] = (float)(hh[i] / sum);
                }
            }
            setOffset(off);
        }
        levelHist.clear();
        rows.clear(); okTotal = badTotal = 0; changed = true;
        t0 = nowUtc();
        { std::lock_guard<std::mutex> lk(mu); pub.inputRate = curRate; }
        if (cb && curRate > 0) cb(running ? "LR-FHSS: GMSK 488 bit/s, hopping 137 / 336 / 1523 kHz channels; headers, hop sequence and payload fragments" : "LR-FHSS: the sample rate is too low (500 kHz or more)");
    }
    void setOffset(double hz) { rotStep = std::polar(1.0, -2.0 * M_PI * hz / curRate); }

    // ------------------------------------------------------------ front end
    void pushOut(cf v) {
        ring[wr] = v;
        if (++wr == (size_t)ringLen) wr = 0;
        nOut++;
        secPow += (double)std::norm(v); secN++;
        if (secN >= (int)fsO) {
            levelHist.push_back((float)(10 * std::log10(secPow / secN + 1e-12)));
            if (levelHist.size() > kLrfhssHist) levelHist.erase(levelHist.begin());
            secPow = 0; secN = 0; changed = true;
        }
        if (nOut % Np == 0) block(nOut / Np - 1);
    }
    void resampleRun() {
        const double inc = curRate / fsO;
        for (;;) {
            const int n0 = (int)rpos;
            if (n0 + 9 > (int)rin.size()) break;
            const int ph = (int)std::lround((rpos - n0) * kPh);
            const float* h = &taps[(size_t)ph * 16];
            float re = 0, im = 0;
            for (int i = 0; i < 16; i++) { const cf& s = rin[(size_t)(n0 - 7 + i)]; re += h[i] * s.real(); im += h[i] * s.imag(); }
            pushOut(cf(re, im));
            rpos += inc;
        }
        const int drop = (int)rpos - 8;
        if (drop > 0 && drop <= (int)rin.size()) { rin.erase(rin.begin(), rin.begin() + drop); rpos -= drop; }
    }

    // ------------------------------------------------------------ blocks
    void block(int64_t b) {
        const size_t base = (size_t)((b * Np) % ringLen);
        for (int i = 0; i < Np; i++) fbuf[(size_t)i] = ring[base + (size_t)i];
        fft->forward(fbuf.data());
        const bool first = (b == 0);
        for (int k = 0; k < Np; k++) {
            const float P = std::norm(fbuf[(size_t)k]);
            S[(size_t)k] = first ? P : S[(size_t)k] + (float)kAlpha * (P - S[(size_t)k]);
        }
        if (b < kWarm) {
            for (int k = 0; k < Np; k++) Nb[(size_t)k] = S[(size_t)k];
        } else {
            for (int k = 0; k < Np; k++) {
                float& n = Nb[(size_t)k]; const float s = S[(size_t)k];
                n += 0.0003f * (s - n);
                if (s < 1.5f * n) n += 0.004f * (s - n);
            }
        }
        if (b % 16 == 0 || b == kWarm) {
            tmp = Nb;
            std::nth_element(tmp.begin(), tmp.begin() + Np / 2, tmp.end());
            noise = std::max((double)tmp[(size_t)Np / 2], (double)Np * 1e-10);
        }
        if (b >= kWarm) detect(b);
        servicePackets();
    }
    double binFreq(int k) const { return (k < Np / 2 ? k : k - Np) * kSymRate; }
    double centroid(int k) const {
        const int mask = Np - 1;
        double w[3], sw = 0, sj = 0;
        for (int j = -1; j <= 1; j++) {
            const int q = (k + j) & mask;
            w[j + 1] = std::max(0.0, (double)S[(size_t)q] - (double)Nb[(size_t)q]);
            sw += w[j + 1]; sj += j * w[j + 1];
        }
        return binFreq(k) + (sw > 0 ? sj / sw : 0.0) * kSymRate;
    }
    void detect(int64_t b) {
        const int mask = Np - 1;
        for (int k = 0; k < Np; k++) {
            Ev[(size_t)k] = S[(size_t)((k - 1) & mask)] + S[(size_t)k] + S[(size_t)((k + 1) & mask)];
            Tv[(size_t)k] = (float)kDet * (Nb[(size_t)((k - 1) & mask)] + Nb[(size_t)k] + Nb[(size_t)((k + 1) & mask)]);
        }
        std::vector<std::pair<float, int>> peaks;
        for (int k = 0; k < Np; k++) {
            const float e = Ev[(size_t)k];
            if (!(e > Tv[(size_t)k])) continue;
            if (e < Ev[(size_t)((k - 1) & mask)] || e < Ev[(size_t)((k + 1) & mask)] || e < Ev[(size_t)((k - 2) & mask)] || e < Ev[(size_t)((k + 2) & mask)]) continue;
            peaks.push_back({e / Tv[(size_t)k], k});
        }
        std::sort(peaks.begin(), peaks.end(), [](const std::pair<float, int>& a, const std::pair<float, int>& c) { return a.first > c.first; });
        if (peaks.size() > 24) peaks.resize(24);
        for (Trk& t : trks) t.matched = false;
        for (const auto& pk : peaks) {
            const int k = pk.second;
            int best = -1, bd = 99;
            for (size_t i = 0; i < trks.size(); i++) {
                if (trks[i].matched) continue;
                int d = std::abs(k - trks[i].k); d = std::min(d, Np - d);
                if (d <= 1 && d < bd) { best = (int)i; bd = d; }
            }
            if (best >= 0) {
                Trk& t = trks[(size_t)best];
                t.matched = true; t.k = k; t.bLast = b; t.missed = 0;
                if (pk.first > t.best) { t.best = pk.first; t.f0 = centroid(k); }
            } else if (trks.size() < 64) {
                Trk t; t.k = k; t.b0 = t.bLast = b; t.matched = true; t.best = pk.first; t.f0 = centroid(k);
                trks.push_back(t);
            }
        }
        for (size_t i = 0; i < trks.size();) {
            Trk& t = trks[i];
            if (!t.matched) t.missed++;
            const int dur = (int)(t.bLast - t.b0);
            if (!t.evaluated && b >= t.b0 + kTrigger && dur >= 60) {
                t.evaluated = true;
                const Trk copy = t;
                if (!expectedFragment(copy)) {
                    HdrFound hf;
                    if (tryHeader(copy, hf)) onHeader(hf);
                }
            }
            if (trks[i].missed >= 8 && (trks[i].evaluated || dur < 60)) trks.erase(trks.begin() + (long)i);
            else i++;
        }
    }

    // ------------------------------------------------------------ mixing
    void mixChunks(double f, int64_t r0, int n, std::vector<cf>& W) const {
        W.assign((size_t)n, cf(0, 0));
        const double w = -2.0 * M_PI * f / fsO;
        const float sr = (float)std::cos(w), si = (float)std::sin(w);
        for (int m = 0; m < n; m++) {
            double turns = f * (double)((int64_t)m * D) / fsO;
            turns -= std::floor(turns);
            const double ph = -2.0 * M_PI * turns;
            float pr = (float)std::cos(ph), pi = (float)std::sin(ph);
            float ar = 0, ai = 0;
            size_t idx = (size_t)(((r0 + (int64_t)m * D) % ringLen + ringLen) % ringLen);
            for (int i = 0; i < D; i++) {
                const cf& x = ring[idx];
                ar += x.real() * pr - x.imag() * pi;
                ai += x.real() * pi + x.imag() * pr;
                const float nr = pr * sr - pi * si, ni = pr * si + pi * sr;
                pr = nr; pi = ni;
                if (++idx == (size_t)ringLen) idx = 0;
            }
            W[(size_t)m] = cf(ar, ai);
        }
    }

    // ------------------------------------------------------------ header search
    bool tryHeader(const Trk& t, HdrFound& out) {
        int64_t r0 = (t.b0 - kPre) * Np;
        if (r0 < 0) r0 = 0;
        if (r0 < nOut - ringLen) return false;
        const int64_t rEnd = std::min<int64_t>(r0 + (int64_t)kWinSyms * Np, nOut);
        const int N = (int)((rEnd - r0) / D);
        if (N < 100 * kCh) return false;
        std::vector<cf> W, Z;
        mixChunks(t.f0, r0, N, W);
        makeZ(W, Z);
        const int nZ = (int)Z.size();
        std::vector<cf> c((size_t)nZ, cf(0, 0));
        cd U[kCh];
        for (int p = 0; p < kCh; p++) U[p] = cd(0, 0);
        for (int m = kCh; m < nZ; m++) {
            c[(size_t)m] = stepOf(Z.data(), m);
            const cf q = c[(size_t)m] * c[(size_t)m];
            U[m & (kCh - 1)] += cd(q.real(), q.imag());
        }
        int ps = 0; double um = 0;
        for (int p = 0; p < kCh; p++) if (std::abs(U[p]) > um) { um = std::abs(U[p]); ps = p; }
        if (um <= 0) return false;
        const double bhat = 0.5 * std::arg(-U[ps]);
        // plateau power of the burst: mean of the strongest 45 % of the sums
        std::vector<float> ev((size_t)nZ);
        for (int m = 0; m < nZ; m++) ev[(size_t)m] = std::norm(Z[(size_t)m]);
        const size_t q = (size_t)(0.45 * nZ);
        std::nth_element(ev.begin(), ev.begin() + (long)q, ev.end(), std::greater<float>());
        double Pe = 0;
        for (size_t i = 0; i < q; i++) Pe += ev[i];
        Pe /= (double)q;
        if (Pe < 1.5 * noise) return false;
        const double snr = std::max(0.05, (Pe - noise) / noise);
        const double kappa = std::min(300.0, snr / (1.0 + 0.5 / snr));
        const float cb = (float)std::cos(bhat), sb = (float)std::sin(bhat);
        std::vector<float> x((size_t)nZ, 0.f);
        for (int m = kCh; m < nZ; m++) x[(size_t)m] = (float)((c[(size_t)m].imag() * cb - c[(size_t)m].real() * sb) / Pe);
        float sgn[32];
        for (int i = 0; i < 32; i++) sgn[i] = ((lrfhss::kSyncWord >> (31 - i)) & 1) ? 1.f : -1.f;
        std::vector<float> corr((size_t)nZ, 0.f);
        for (int m0 = kCh; m0 + kCh * 31 < nZ; m0++) {
            int ph = ((m0 - ps) % kCh + kCh) % kCh;
            if (ph > 2 && ph < kCh - 2) continue;
            float s = 0;
            for (int i = 0; i < 32; i++) s += sgn[i] * x[(size_t)(m0 + kCh * i)];
            corr[(size_t)m0] = s;
        }
        for (int attempt = 0; attempt < 6; attempt++) {
            int m0 = -1; float bv = 0;
            for (int m = 0; m < nZ; m++) if (std::fabs(corr[(size_t)m]) > bv) { bv = std::fabs(corr[(size_t)m]); m0 = m; }
            if (m0 < 0 || bv < 7.0f) break;
            const float pol = corr[(size_t)m0] >= 0 ? 1.f : -1.f;
            for (int m = std::max(0, m0 - 24); m <= std::min(nZ - 1, m0 + 24); m++) corr[(size_t)m] = 0.f;
            float llr[114];
            for (int j = 0; j < 114; j++) {
                const int ci = m0 + kCh * (j - 42);
                llr[j] = (ci >= kCh && ci < nZ) ? (float)(-pol * x[(size_t)ci] * kappa) : 0.f;
            }
            lrfhss::Header h;
            if (!lrfhss::decodeHeader(llr, h)) continue;
            if (h.len < 1 || h.bw > 9 || !h.hop || (h.grid && h.bw < 6) || h.seqId >= lrfhss::hopSequenceCount(h.bw, h.grid)) continue;
            if (ocwCur > 0 && lrfhss::ocwToBw(ocwCur) != h.bw) continue;
            double dh = bhat * kSymRate / (2.0 * M_PI);
            if (pol < 0) dh -= (dh >= 0 ? 1.0 : -1.0) * kOdd;
            out.h = h;
            out.f = t.f0 + dh;
            out.t = (double)r0 + (double)(m0 - 8 - kCh * 42) * D;
            out.snr = (float)snr;
            out.level = (float)(10 * std::log10(std::max(1e-20, (Pe - noise)) / ((double)Np * Np)));
            return true;
        }
        return false;
    }

    // a carrier that starts where a known packet's payload fragment is expected is not a header: skip the search
    bool expectedFragment(const Trk& t) const {
        for (const Pkt& p : pkts) {
            const int H = p.anchorIdx + 1;
            for (int f = std::max(0, p.nextFrag - 2); f < p.nf; f++) {
                const double ts = p.anchorT + Np * (H * (lrfhss::kHdrSyms + p.gap) + f * (lrfhss::kPayHopSyms + p.gap));
                if (std::fabs((double)t.b0 * Np - ts) > 40.0 * Np) { if ((double)t.b0 * Np < ts) break; continue; }
                if (std::fabs(t.f0 - fragFreq(p, f)) < 2.5 * kSymRate) return true;
            }
        }
        return false;
    }

    double fragFreq(const Pkt& p, int f) const {
        const double hH = lrfhss::hopOffsetHz(p.bw, p.h.grid, p.nGrid, p.pos[(size_t)(3 - p.anchorIdx)], 0);
        const double hF = lrfhss::hopOffsetHz(p.bw, p.h.grid, p.nGrid, p.pos[(size_t)(4 + f)], 0);
        return p.anchorF - ((p.anchorIdx & 1) ? kOdd : 0.0) + (hF - hH);
    }

    void onHeader(const HdrFound& hf) {
        const lrfhss::Header& h = hf.h;
        const int nGrid = lrfhss::channelCount(h.bw, h.grid), nf = lrfhss::fragmentCount(h.len, h.cr);
        if (nf > 400 || nGrid < 2) return;
        const std::vector<int> pos = lrfhss::hopChannels(h.bw, h.grid, h.seqId, 4 + nf);
        const double hH = lrfhss::hopOffsetHz(h.bw, h.grid, nGrid, pos[(size_t)(3 - h.idx)], 0);
        const double fCentre = hf.f - ((h.idx & 1) ? kOdd : 0.0) - hH;
        const double tEnd = hf.t + Np * (double)(h.idx + 1) * (lrfhss::kHdrSyms + lrfhss::kGapSyms);
        for (Pkt& p : pkts) {
            if (p.h.len != h.len || p.h.cr != h.cr || p.h.grid != h.grid || p.h.bw != h.bw || p.h.seqId != h.seqId) continue;
            if (std::fabs(p.fCentre - fCentre) > 250.0 || std::fabs(p.tEnd - tEnd) > 24.0 * Np) continue;
            bool dup = false;
            for (const Rep& r : p.reps) if (r.idx == h.idx) dup = true;
            if (dup) return;
            p.reps.push_back({h.idx, hf.t, hf.f});
            p.headersMax = std::max(p.headersMax, h.idx + 1);
            if (h.idx < p.anchorIdx) { p.anchorIdx = h.idx; p.anchorT = hf.t; p.anchorF = hf.f; p.h = h; }
            if (p.reps.size() >= 2) {
                const Rep* a = &p.reps[0]; const Rep* z = &p.reps[0];
                for (const Rep& r : p.reps) { if (r.idx > a->idx) a = &r; if (r.idx < z->idx) z = &r; }
                if (a->idx > z->idx) {
                    const double g = (z->t - a->t) / ((double)Np * (a->idx - z->idx)) - lrfhss::kHdrSyms;
                    if (g > 0.2 && g < 14.0) { p.gap = g; p.gapSig = 0.25; }
                }
            }
            return;
        }
        if (pkts.size() >= kMaxPkts) pkts.erase(pkts.begin());
        Pkt p;
        p.h = h; p.bw = h.bw; p.nGrid = nGrid; p.nf = nf; p.pos = pos;
        p.headersMax = h.idx + 1;
        p.reps.push_back({h.idx, hf.t, hf.f});
        p.anchorT = hf.t; p.anchorF = hf.f; p.anchorIdx = h.idx;
        p.fCentre = fCentre; p.tEnd = tEnd;
        p.snr = hf.snr; p.level = hf.level;
        p.frags.assign((size_t)nf, Frag());
        pkts.push_back(std::move(p));
    }

    // ------------------------------------------------------------ payload fragments
    void planFrag(const Pkt& p, int f, int64_t& r0, int& N) const {
        const int H = p.anchorIdx + 1;
        const int L = lrfhss::fragmentSymbols(f, p.h.len, p.h.cr);
        const double pred = p.anchorT + Np * (H * (lrfhss::kHdrSyms + p.gap) + f * (lrfhss::kPayHopSyms + p.gap));
        const int M = (int)std::ceil(std::clamp(4.0 + (H + f) * p.gapSig, 4.0, 24.0));
        r0 = (int64_t)std::floor(pred - (M + 1) * (double)Np);
        N = (L + 2 * M + 2) * kCh;
    }
    static double crit(const Frag& fr, int s0) {
        const int m1 = s0 + kCh * (fr.L - 1);
        return fr.Pe[(size_t)m1 + 1] - fr.Pe[(size_t)s0] - fr.mu * (double)(m1 - s0 + 1);
    }
    void captureFrag(Pkt& p, int f, int64_t r0, int N) {
        Frag& fr = p.frags[(size_t)f];
        fr.L = lrfhss::fragmentSymbols(f, p.h.len, p.h.cr);
        fr.ok = false; fr.r0 = r0;
        const double fp = fragFreq(p, f);
        if (std::fabs(fp) > fsO * 0.5 - 400.0) return;
        if (r0 < 0 || r0 < nOut - ringLen) return;
        std::vector<cf> W;
        mixChunks(fp, r0, N, W);
        makeZ(W, fr.Z);
        const int nZ = (int)fr.Z.size();
        fr.Pe.assign((size_t)nZ + 1, 0.0);
        std::vector<float> ev((size_t)nZ);
        for (int m = 0; m < nZ; m++) { ev[(size_t)m] = std::norm(fr.Z[(size_t)m]); fr.Pe[(size_t)m + 1] = fr.Pe[(size_t)m] + ev[(size_t)m]; }
        const double frac = 0.6 * fr.L / std::max(1.0, (double)nZ / kCh);
        const size_t q = std::max<size_t>(8, std::min<size_t>((size_t)nZ - 1, (size_t)(frac * nZ)));
        std::nth_element(ev.begin(), ev.begin() + (long)q, ev.end(), std::greater<float>());
        double Pt = 0;
        for (size_t i = 0; i < q; i++) Pt += ev[i];
        Pt /= (double)q;
        fr.Pt = (float)Pt;
        fr.Smin = 8; fr.Smax = nZ - 1 - kCh * (fr.L - 1) - 8;
        if (fr.Smax < fr.Smin || Pt < 1.7 * noise) return;
        fr.mu = 0.5 * (noise + Pt);
        fr.cmin = 1e300; fr.cmax = -1e300; fr.Sbest = fr.Smin;
        for (int s0 = fr.Smin; s0 <= fr.Smax; s0++) {
            const double v = crit(fr, s0);
            if (v < fr.cmin) fr.cmin = v;
            if (v > fr.cmax) { fr.cmax = v; fr.Sbest = s0; }
        }
        fr.ok = true;
        const int H = p.anchorIdx + 1;
        const double st = (double)r0 + (double)fr.Sbest * D;
        const double g = ((st - p.anchorT) / Np - H * (double)lrfhss::kHdrSyms - f * (double)lrfhss::kPayHopSyms) / (H + f);
        if (g > 0.2 && g < 14.0) { p.gap = g; p.gapSig = std::clamp(0.8 / (H + f), 0.05, 2.5); }
    }
    void servicePackets() {
        for (size_t i = 0; i < pkts.size();) {
            Pkt& p = pkts[i];
            while (p.nextFrag < p.nf) {
                int64_t r0; int N;
                planFrag(p, p.nextFrag, r0, N);
                if (r0 + (int64_t)N * D > nOut) break;
                captureFrag(p, p.nextFrag, r0, N);
                p.nextFrag++;
            }
            if (p.nextFrag >= p.nf) {
                Pkt done = std::move(p);
                pkts.erase(pkts.begin() + (long)i);
                finalize(done);
            } else i++;
        }
    }
    // soft symbols of one fragment starting at chunk S0 (timing refined by +-3 chunks); out has L values (llr > 0 favours 0)
    void fragLlr(const Frag& fr, int S0, float* out) const {
        const int L = fr.L, nZ = (int)fr.Z.size();
        for (int j = 0; j < L; j++) out[j] = 0.f;
        int bestS = S0; double bestU = -1; cd bestC(0, 0);
        for (int dS = -3; dS <= 3; dS++) {
            const int sv = S0 + dS;
            cd U(0, 0);
            for (int j = 1; j < L; j++) {
                const int ci = sv + kCh * j + 8;
                if (ci < kCh || ci >= nZ) continue;
                const cf cc = stepOf(fr.Z.data(), ci);
                const cf qq = cc * cc;
                U += cd(qq.real(), qq.imag());
            }
            if (std::abs(U) > bestU) { bestU = std::abs(U); bestC = U; bestS = sv; }
        }
        if (bestU <= 0) return;
        const double bh = 0.5 * std::arg(-bestC);
        double Pe = 0; int cnt = 0;
        for (int j = 1; j < L - 1; j++) { const int m = bestS + kCh * j; if (m >= 0 && m < nZ) { Pe += std::norm(fr.Z[(size_t)m]); cnt++; } }
        if (cnt == 0) return;
        Pe /= cnt;
        if (Pe < 1.2 * noise) return;
        const double snr = std::max(0.05, (Pe - noise) / noise);
        const double kappa = std::min(300.0, snr / (1.0 + 0.5 / snr));
        const float cb = (float)std::cos(bh), sb = (float)std::sin(bh);
        for (int j = 0; j < L; j++) {
            const int ci = bestS + kCh * j + 8;
            if (ci < kCh || ci >= nZ) continue;
            const cf cc = stepOf(fr.Z.data(), ci);
            out[j] = (float)(-(cc.imag() * cb - cc.real() * sb) / Pe * kappa);
        }
    }
    void finalize(Pkt& p) {
        const int H = p.anchorIdx + 1, nf = p.nf;
        // one inter-hop gap for the whole packet: the value that puts every fragment on its energy edges
        double bestG = p.gap, bestSc = -1e300;
        const double step = 1.0 / (16.0 * (H + nf));
        bool any = false;
        for (const Frag& fr : p.frags) if (fr.ok) any = true;
        if (any) {
            for (double g = 0.2; g <= 14.0; g += step) {
                double sc = 0;
                for (int f = 0; f < nf; f++) {
                    const Frag& fr = p.frags[(size_t)f];
                    if (!fr.ok) continue;
                    const double st = p.anchorT + Np * (H * (lrfhss::kHdrSyms + g) + f * (lrfhss::kPayHopSyms + g));
                    const int s0 = (int)std::lround((st - (double)fr.r0) / D);
                    const double scale = 1.0 / std::max(1e-9, (double)fr.Pt - noise);
                    sc += ((s0 < fr.Smin || s0 > fr.Smax) ? fr.cmin : crit(fr, s0)) * scale;
                }
                if (sc > bestSc) { bestSc = sc; bestG = g; }
            }
        }
        std::vector<float> llr;
        for (int f = 0; f < nf; f++) {
            const Frag& fr = p.frags[(size_t)f];
            const int L = lrfhss::fragmentSymbols(f, p.h.len, p.h.cr);
            const size_t at = llr.size();
            llr.resize(at + (size_t)L, 0.f);
            if (!fr.ok) continue;
            const double st = p.anchorT + Np * (H * (lrfhss::kHdrSyms + bestG) + f * (lrfhss::kPayHopSyms + bestG));
            int s0 = (int)std::lround((st - (double)fr.r0) / D);
            s0 = std::clamp(s0, fr.Smin, std::max(fr.Smin, fr.Smax));
            fragLlr(fr, s0, &llr[at]);
        }
        std::vector<uint8_t> phy;
        bool ok = lrfhss::decodePayload(llr, p.h.len, p.h.cr, phy);
        if (!ok) {
            for (float& v : llr) v = -v;
            ok = lrfhss::decodePayload(llr, p.h.len, p.h.cr, phy);
        }
        if (!ok) { badTotal++; changed = true; return; }
        emit(p, phy);
    }
    void emit(const Pkt& p, const std::vector<uint8_t>& phy) {
        const double sec = p.anchorT / fsO;
        for (auto it = recent.begin(); it != recent.end();) {
            if (sec - it->t > 6.0) { it = recent.erase(it); continue; }
            if (it->phy == phy && std::fabs(it->fc - p.fCentre) < 600.0) return;
            ++it;
        }
        recent.push_back({phy, p.fCentre, sec});
        LrfhssPacketRow r;
        r.utc = (int64_t)(t0 + sec); r.timeSec = sec;
        r.freqHz = p.anchorF; r.levelDb = p.level;
        r.seqId = p.h.seqId; r.cr = p.h.cr; r.grid = p.h.grid; r.headers = p.headersMax; r.len = p.h.len;
        r.ocwKhz = lrfhss::bwToOcwKhz(p.bw);
        r.hopCount = p.headersMax + p.nf;
        for (int f = 0; f < p.nf && f < 40; f++) { char b[16]; snprintf(b, sizeof b, f ? " %d" : "%d", p.pos[(size_t)(4 + f)]); r.hops += b; }
        if (p.nf > 40) r.hops += " ...";
        const lorawan::Frame fr = lorawan::parse(phy.data(), phy.size());
        r.lorawan = fr.ok;
        std::string label;
        if (p.bw == 2 && p.h.cr == 0) label = "EU868 DR8";
        else if (p.bw == 2 && p.h.cr == 1) label = "EU868 DR9";
        else if (p.bw == 4 && p.h.cr == 0) label = "EU868 DR10";
        else if (p.bw == 4 && p.h.cr == 1) label = "EU868 DR11";
        else if (p.bw == 8 && p.h.cr == 0) label = "US915 DR5";
        else if (p.bw == 8 && p.h.cr == 1) label = "US915 DR6";
        char b[96];
        snprintf(b, sizeof b, "%d bytes, %d kHz, CR %s", p.h.len, r.ocwKhz, p.h.cr == 0 ? "1/3" : p.h.cr == 1 ? "2/3" : p.h.cr == 2 ? "1/2" : "5/6");
        std::string s = label.empty() ? std::string(b) : label;
        if (fr.ok) {
            r.mtype = fr.mtype; r.fport = fr.fport; r.devAddr = fr.devAddr; r.fcnt = fr.fcnt;
            s += ": " + fr.summary;
        } else if (!label.empty()) s += ", " + std::string(b);
        r.summary = s;
        r.hex = lorawan::hex(phy.data(), phy.size());
        rows.insert(rows.begin(), r);
        if (rows.size() > kLrfhssPacketsMax) rows.pop_back();
        okTotal++;
        lastSnr = 10.f * std::log10(std::max(0.05f, p.snr) );
        lastLevel = p.level; lastCfo = p.fCentre;
        changed = true;
        std::function<void(const std::string&)> cb;
        { std::lock_guard<std::mutex> lk(mu); cb = log; }
        if (cb) cb("packet: " + s);
    }

    void report() {
        std::lock_guard<std::mutex> lk(mu);
        if (!changed && pub.seq > 0) return;
        LrfhssTelemetry& p = pub;
        p.seq++;
        p.timeSec = fsO > 0 ? (double)nOut / fsO : 0;
        p.inputRate = curRate;
        p.levelDb = levelHist.empty() ? -200.f : levelHist.back();
        p.levelHist = levelHist;
        p.packets = rows;
        p.blocksOk = okTotal; p.blocksBad = badTotal;
        p.state = okTotal ? 1 : 0;
        p.dataValid = okTotal > 0;
        p.snrDb = lastSnr; p.cfoHz = lastCfo;
        p.ocwKhz = ocwCur;
        changed = false;
    }
};

LrfhssReceiver::LrfhssReceiver() : p_(std::make_unique<Impl>()) {}
LrfhssReceiver::~LrfhssReceiver() = default;

void LrfhssReceiver::configure(double r) { std::lock_guard<std::mutex> lk(p_->mu); p_->rate = r; p_->resetReq = true; }
void LrfhssReceiver::setSignalOffset(double hz) { std::lock_guard<std::mutex> lk(p_->mu); p_->offsetHz = hz; p_->offsetReq = true; }
void LrfhssReceiver::setOcwKhz(int khz) { std::lock_guard<std::mutex> lk(p_->mu); p_->ocwKhz = khz; }
bool LrfhssReceiver::ready() const { std::lock_guard<std::mutex> lk(p_->mu); return p_->rate >= lrfhssTuning().minSampleRate - 1; }
void LrfhssReceiver::reset() { p_->resetReq = true; }

void LrfhssReceiver::feed(const cf32* x, size_t n) {
    Impl& m = *p_;
    if (m.resetReq.exchange(false)) { m.offsetReq = false; m.resetState(); }
    if (m.offsetReq.exchange(false) && m.running) { double o; { std::lock_guard<std::mutex> lk(m.mu); o = m.offsetHz; } m.setOffset(o); }
    if (m.clearReq.exchange(false)) { m.rows.clear(); m.recent.clear(); m.okTotal = m.badTotal = 0; m.changed = true; }
    if (m.curRate <= 0) return;
    int ocw;
    { std::lock_guard<std::mutex> lk(m.mu); ocw = m.ocwKhz; }
    m.ocwCur = ocw;
    m.nIn += (int64_t)n;
    if (m.running) {
        for (size_t i = 0; i < n; i++) {
            std::complex<float> v(x[i].real(), x[i].imag());
            if (!std::isfinite(v.real()) || !std::isfinite(v.imag())) v = {0, 0};
            v *= std::complex<float>((float)m.rot.real(), (float)m.rot.imag());
            m.rot *= m.rotStep;
            if ((i & 1023) == 0) m.rot /= std::abs(m.rot);
            if (m.direct) m.pushOut(v); else m.rin.push_back(v);
        }
        if (!m.direct) m.resampleRun();
    }
    while ((double)m.nIn >= m.nextReport) { m.nextReport += 0.25 * m.curRate; m.report(); }
}

bool LrfhssReceiver::telemetry(LrfhssTelemetry& out, uint64_t lastSeq) {
    std::lock_guard<std::mutex> lk(p_->mu);
    if (p_->pub.seq <= lastSeq) return false;
    out = p_->pub;
    return true;
}
void LrfhssReceiver::setLogCallback(std::function<void(const std::string&)> cb) { std::lock_guard<std::mutex> lk(p_->mu); p_->log = std::move(cb); }
void LrfhssReceiver::clearResults() {
    p_->clearReq = true;
    std::lock_guard<std::mutex> lk(p_->mu);
    p_->pub.packets.clear(); p_->pub.blocksOk = p_->pub.blocksBad = 0; p_->pub.state = 0; p_->pub.dataValid = false; p_->pub.seq++;
}

ModeTuning lrfhssTuning() {
    ModeTuning t;
    t.stdMode = 905;
    t.id = "lrfhss";
    t.name = "LR-FHSS";
    t.minMhz = 400; t.maxMhz = 1000; t.defMhz = 868.3;   // LoRaWAN EU868 / US915 sub-GHz bands; the user sets the channel (868.3 MHz is only a start)
    t.sampleRate = 2000000;
    t.basebandHz = 1750000;
    t.bandwidthMhz = 1.6;
    t.minSampleRate = 500000;
    t.tuneOffsetHz = 0;
    return t;
}

// ---------------------------------------------------------------- test signal
namespace {
class LrfhssSynth : public ModeSynth {
public:
    LrfhssSynth(const SynthConfig& s, double rate) : rate_(rate), rng_(11) {
        lrfhss::Params p;
        p.cr = std::clamp(s.modeOpt[0], 0, 3);
        p.ocwKhz = s.modeOpt[1] > 0 ? s.modeOpt[1] : 137;
        p.headers = 3;
        const double sigma2 = 0.2 * 0.2 * rate / (lrfhss::kSymRate * std::pow(10.0, s.snrDb / 10.0));
        noiseSigma_ = s.snrDb >= 99 ? 0.0 : std::sqrt(sigma2 / 2.0);
        for (int k = 0; k < 4; k++) {
            lorawan::Build b;
            b.mtype = 2; b.devAddr = 0x26010100u + (uint32_t)k; b.fcnt = (uint16_t)(100 + k); b.fport = 1;
            for (int i = 0; i < 10; i++) b.frm.push_back((uint8_t)(0x30 + k * 16 + i));
            b.mic = 0xA5C30000u + (uint32_t)k;
            const std::vector<uint8_t> phy = lorawan::build(b);
            p.seqId = 17 + 41 * k;
            const size_t n = (size_t)((lrfhss::packetSeconds(p, (int)phy.size()) + 0.8) * rate);
            std::vector<std::complex<float>> buf(n, std::complex<float>(0, 0));
            lrfhss::addPacket(buf, rate, 0.2 * rate, p, phy, s.cfoHz, 0.2f);
            cycles_.push_back(std::move(buf));
        }
    }
    double sampleRate() const override { return rate_; }
    void generate(cf32* out, size_t n) override {
        std::normal_distribution<float> g(0.f, 1.f);
        for (size_t i = 0; i < n; i++) {
            const auto& c = cycles_[cur_];
            std::complex<float> v = c[pos_];
            if (noiseSigma_ > 0) v += std::complex<float>(g(rng_), g(rng_)) * (float)noiseSigma_;
            out[i] = cf32(v.real(), v.imag());
            if (++pos_ >= c.size()) { pos_ = 0; cur_ = (cur_ + 1) % cycles_.size(); }
        }
    }
private:
    double rate_, noiseSigma_ = 0;
    std::mt19937 rng_;
    std::vector<std::vector<std::complex<float>>> cycles_;
    size_t cur_ = 0, pos_ = 0;
};
} // namespace

std::unique_ptr<ModeSynth> makeLrfhssSynth(const SynthConfig& cfg, double sampleRate) {
    if (sampleRate < 500000) return nullptr;
    return std::make_unique<LrfhssSynth>(cfg, sampleRate);
}

} // namespace dect2

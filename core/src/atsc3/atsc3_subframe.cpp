// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/common/diag.h"
#include "dect2/atsc3/atsc3_subframe.h"
#include "atsc3_tables.h"
#include "dect2/dsp/fftutil.h"
#include <algorithm>
#include <cmath>
#include <complex>

namespace dect2 {
namespace atsc3 {

namespace {

const float kFadeErase = 0.1f;
const int kDx[16] = {3, 3, 4, 4, 6, 6, 8, 8, 12, 12, 16, 16, 24, 24, 32, 32};
const int kDy[16] = {2, 4, 2, 4, 2, 4, 2, 4, 2, 4, 2, 4, 2, 4, 2, 4};

// Table 9.14: pilot power in dB for boost 0..4, per pattern
const double kBoostDb[16][5] = {
    {0, 0, 1.4, 2.2, 2.9}, {0, 1.4, 2.9, 3.8, 4.4}, {0, 0.6, 2.1, 3.0, 3.6}, {0, 2.1, 3.6, 4.4, 5.1},
    {0, 1.6, 3.1, 4.0, 4.6}, {0, 3.0, 4.5, 5.4, 6.0}, {0, 2.2, 3.8, 4.6, 5.3}, {0, 3.6, 5.1, 6.0, 6.6},
    {0, 3.2, 4.7, 5.6, 6.2}, {0, 4.5, 6.0, 6.9, 7.5}, {0, 3.8, 5.3, 6.2, 6.8}, {0, 5.2, 6.7, 7.6, 8.2},
    {0, 4.7, 6.2, 7.1, 7.7}, {0, 6.1, 7.6, 8.5, 9.1}, {0, 5.4, 6.9, 7.7, 8.4}, {0, 6.7, 8.2, 9.1, 9.7}};

// Table D.1.4: additional continual pilots that may be scattered pilot positions; `paren` entries are not used for odd Cred_coeff
struct Acp { int idx; bool paren; };
struct AcpSet { std::vector<Acp> k8, k16, k32; };

const AcpSet& acpFor(int pattern) {
    static const AcpSet sets[16] = {
        /* SP3_2  */ {{{1731, false}}, {{3471, false}}, {{6939, false}}},
        /* SP3_4  */ {{{1731, false}, {2886, false}, {5733, false}}, {{3471, false}, {5778, false}, {11469, false}}, {}},
        /* SP4_2  */ {{{1732, false}}, {{3460, false}}, {}},
        /* SP4_4  */ {{{1732, false}, {2888, false}, {5724, false}}, {{3460, false}, {5768, false}, {11452, false}}, {}},
        /* SP6_2  */ {{{1734, false}}, {{3462, false}}, {{6942, false}}},
        /* SP6_4  */ {{{1734, false}, {2892, false}, {5730, false}}, {{3462, false}, {5772, false}, {11466, false}}, {}},
        /* SP8_2  */ {{{1736, false}}, {{3464, false}}, {{6920, false}}},
        /* SP8_4  */ {{{1736, false}, {2896, false}, {5720, false}}, {{3464, false}, {5776, false}, {11448, false}}, {}},
        /* SP12_2 */ {{{1740, false}}, {{3468, false}}, {{6924, false}}},
        /* SP12_4 */ {{{1740, false}, {2904, false}, {5748, false}}, {{3468, false}, {5784, false}, {11460, false}}, {}},
        /* SP16_2 */ {{{1744, false}}, {{3472, false}}, {{6928, false}}},
        /* SP16_4 */ {{{1744, false}, {2912, true}, {5744, true}}, {{3472, false}, {5792, false}, {11440, false}}, {}},
        /* SP24_2 */ {{}, {{3480, false}}, {{6936, false}}},
        /* SP24_4 */ {{}, {{3480, false}, {5808, false}, {11496, false}}, {}},
        /* SP32_2 */ {{{1696, true}}, {{3488, false}}, {{6944, false}}},
        /* SP32_4 */ {{}, {{3488, false}, {5824, true}, {11488, true}}, {}},
    };
    return sets[pattern];
}

std::vector<int> additionalCps(const SubframeParams& s) {
    std::vector<int> v;
    const AcpSet& a = acpFor(s.spPattern);
    const auto& list = s.fftSize == 8192 ? a.k8 : s.fftSize == 16384 ? a.k16 : a.k32;
    for (auto& e : list) if (!(e.paren && (s.cred & 1))) v.push_back(e.idx);
    if (s.fftSize == 8192 && s.spPattern == 15) {   // Table D.1.5, 8K with SP32_4
        static const int c0[] = {1696, 2880, 5728}, c2[] = {1696, 2880}, c3[] = {1696, 2880, 5728}, c4[] = {1696, 2880, 5728};
        if (s.cred == 0) v.assign(c0, c0 + 3);
        else if (s.cred == 1) v.clear();
        else if (s.cred == 2) v.assign(c2, c2 + 2);
        else if (s.cred == 3) v.assign(c3, c3 + 3);
        else v.assign(c4, c4 + 3);
    }
    return v;
}

int cunitOf(int fft) { return fft == 8192 ? 96 : fft == 16384 ? 192 : 384; }

} // namespace

int spDx(int p) { return kDx[p & 15]; }
int spDy(int p) { return kDy[p & 15]; }

double spAmplitude(const SubframeParams& s) { return std::pow(10.0, kBoostDb[s.spPattern & 15][std::min(std::max(s.spBoost, 0), 4)] / 20.0); }

int guardFromCode(int c) {
    static const int g[16] = {0, 192, 384, 512, 768, 1024, 1536, 2048, 2432, 3072, 3648, 4096, 4864, 0, 0, 0};
    return g[c & 15];
}

int fftFromCode(int c) { return c == 0 ? 8192 : c == 1 ? 16384 : c == 2 ? 32768 : 0; }

bool isBoundarySymbol(const SubframeParams& s, int l) { return (l == 0 && s.sbsFirst) || (l == s.numSymbols - 1 && s.sbsLast); }

std::vector<uint8_t> subframeCarrierKinds(const SubframeParams& s, int l) {
    const int noc = numCarriers(s.fftSize, s.cred);
    std::vector<uint8_t> kind(noc, 0);
    const int dx = spDx(s.spPattern), dy = spDy(s.spPattern);
    if (isBoundarySymbol(s, l)) {
        for (int k = 0; k < noc; k += dx) kind[k] = 1;
    } else {
        const int ph = dx * (l % dy), per = dx * dy;
        for (int k = 0; k < noc; k++) if (k % per == ph) kind[k] = 1;
    }
    for (int k : continualPilots(s.fftSize, s.cred)) kind[k] = 2;
    if (!isBoundarySymbol(s, l))
        for (int k : additionalCps(s)) if (k < noc && kind[k] == 0) kind[k] = 3;
    kind[0] = 4;
    kind[noc - 1] = 4;
    return kind;
}

int subframeDataCells(const SubframeParams& s, int l) {
    auto k = subframeCarrierKinds(s, l);
    int n = 0;
    for (auto v : k) n += v == 0;
    return n;
}

int subframeActiveCells(const SubframeParams& s, int l) {
    int n = subframeDataCells(s, l);
    return isBoundarySymbol(s, l) ? n - s.sbsNullCells : n;
}

std::vector<cf32> modulateSubframeSymbol(const SubframeParams& s, int l, const std::vector<cf32>& cells) {
    const int noc = numCarriers(s.fftSize, s.cred);
    auto kind = subframeCarrierKinds(s, l);
    auto r = referenceSequence(noc);
    const double asp = spAmplitude(s), acp = continualPilotAmplitude();
    std::vector<int> dk;
    for (int k = 0; k < noc; k++) if (kind[k] == 0) dk.push_back(k);
    const int nd = (int)dk.size();
    // frequency interleaver on all data cells of the symbol
    std::vector<cf32> inter(nd, cf32(0, 0));
    auto cell = [&](int i) { return i < (int)cells.size() ? cells[i] : cf32(0, 0); };
    if (s.freqInterleaver) {
        const int fl = l + s.fiOffset;
        auto h = frequencyInterleaverSequence(s.fftSize, nd, fl);
        if (s.fftSize == 32768 && (fl % 2) == 0) { for (int q = 0; q < nd; q++) inter[h[q]] = cell(q); }
        else { for (int q = 0; q < nd; q++) inter[q] = cell(h[q]); }
    } else {
        for (int q = 0; q < nd; q++) inter[q] = cell(q);
    }
    std::vector<cf32> c(noc, cf32(0, 0));
    for (int q = 0; q < nd; q++) c[dk[q]] = inter[q];
    for (int k = 0; k < noc; k++) {
        if (kind[k] == 0) continue;
        double a = kind[k] == 2 ? acp : asp;
        c[k] = cf32((float)(2 * a * (0.5 - r[k])), 0);
    }
    double power = 0;
    for (auto& v : c) power += std::norm(v);
    const float scale = (float)(1.0 / std::sqrt(power));
    const int N = s.fftSize, G = s.guard;
    std::vector<cf32> bins(N, cf32(0, 0));
    const int mid = (noc - 1) / 2;
    for (int k = 0; k < noc; k++) bins[((k - mid) % N + N) % N] = c[k] * scale;
    Fft fft(N);
    fft.inverse(bins.data());
    std::vector<cf32> out(G + N);
    for (int i = 0; i < G; i++) out[i] = bins[N - G + i];
    for (int i = 0; i < N; i++) out[G + i] = bins[i];
    return out;
}

bool receiveSymbol(const SubframeParams& s, int l, const cf32* x, SymbolRx& rx) {
    const int noc = numCarriers(s.fftSize, s.cred);
    auto kind = subframeCarrierKinds(s, l);
    auto r = referenceSequence(noc);
    const double asp = spAmplitude(s), acp = continualPilotAmplitude();
    const int N = s.fftSize, G = s.guard;
    std::vector<cf32> bins(N);
    for (int i = 0; i < N; i++) bins[i] = x[G + i];
    Fft fft(N);
    fft.forward(bins.data());
    const int mid = (noc - 1) / 2;
    std::vector<cf32>& y = rx.y;
    y.resize(noc);
    for (int k = 0; k < noc; k++) y[k] = bins[((k - mid) % N + N) % N];
    std::vector<int> pk;
    std::vector<cf32> ph;
    for (int k = 0; k < noc; k++) {
        if (kind[k] == 0) continue;
        if (std::abs(k - mid) <= 1 && noc > 64) continue;   // the receiver's DC offset lands on the middle carrier: a pilot there would give a wild channel estimate
        double a = kind[k] == 2 ? acp : asp;
        pk.push_back(k);
        ph.push_back(y[k] / (float)(2 * a * (0.5 - r[k])));
    }
    if (pk.size() < 2) {
        DIAG_DEBUG_EVERY(712577, 10.0, "An ATSC 3.0 data symbol has %zu usable scattered pilots (at least 2 needed), so the frame cannot be equalised.", pk.size());
        return false;
    }
    std::vector<cf32>& hch = rx.hch;
    hch.resize(noc);
    size_t seg = 0;
    for (int k = 0; k < noc; k++) {
        while (seg + 2 < pk.size() && pk[seg + 1] < k) seg++;
        float t = (float)(k - pk[seg]) / (float)(pk[seg + 1] - pk[seg]);
        hch[k] = ph[seg] * (1 - t) + ph[seg + 1] * t;
    }
    double nv = 0; int nn = 0;
    for (size_t i = 0; i + 1 < pk.size(); i++) if (pk[i + 1] - pk[i] <= 2 * spDx(s.spPattern)) { nv += std::norm(ph[i + 1] - ph[i]) / 2.0; nn++; }
    double hm = 0;
    for (auto& c : hch) hm += std::norm(c);
    hm /= noc;
    rx.nv = (nn && hm > 0) ? (float)(nv / nn * asp * asp / hm) : 0.f;
    // below about 25 dB the pilot noise of the interpolation is the larger part of the loss: take the response from the pilot comb and drop its noise taps
    if (rx.nv > 3e-3f) {
        const int dx = spDx(s.spPattern), dy = spDy(s.spPattern);
        const bool bnd = isBoundarySymbol(s, l);
        const int D = bnd ? dx : dx * dy, k0 = bnd ? 0 : dx * (l % dy);
        std::vector<cf32> est((size_t)noc);
        std::vector<uint8_t> okp((size_t)noc, 0);
        for (int k = k0; k < noc; k += D) {
            if (kind[k] != 1 && kind[k] != 2) continue;
            if (std::abs(k - mid) <= 1 && noc > 64) continue;
            const double a = kind[k] == 2 ? acp : asp;
            est[(size_t)k] = y[k] / (float)(2 * a * (0.5 - r[k]));
            okp[(size_t)k] = 1;
        }
        std::vector<cf32> hc;
        if (cirDenoiseChannel(N, noc, D, k0, est, okp, hc)) hch = hc;
    }
    // The noise for the SNR shown, on every 4th symbol (an N-point transform each). The neighbour differences above (rx.nv) also count the
    // channel's own change between pilots (an echo reads as noise) and, where the scattered pilots are 4 dx apart, use only the pairs next to
    // continual pilots; the noise taps of the impulse response have neither problem (test_atsc3_frame). The pilot noise is
    // sigma^2 / asp^2 against |h|^2, a data cell's sigma^2.
    if (l % 4 == 0) {
        const int dx = spDx(s.spPattern), dy = spDy(s.spPattern);
        const bool bnd = isBoundarySymbol(s, l);
        const int D = bnd ? dx : dx * dy, k0 = bnd ? 0 : dx * (l % dy);
        std::vector<cf32> est((size_t)noc);
        std::vector<uint8_t> okp((size_t)noc, 0);
        for (int k = k0; k < noc; k += D) {
            // every pilot on the comb (a continual pilot has its own amplitude): filled in between neighbours instead, a long echo turns the
            // phase too far from one pilot to the next (SP6_4: 0.44 turns for an echo at 150 samples) and the error reads as noise
            if (kind[k] != 1 && kind[k] != 2 && kind[k] != 4) continue;
            if (std::abs(k - mid) <= 1 && noc > 64) continue;
            est[(size_t)k] = y[k] / (float)(2 * (kind[k] == 2 ? acp : asp) * (0.5 - r[k]));
            okp[(size_t)k] = 1;
        }
        const float share = cirNoiseShare(N, noc, D, k0, est, okp);
        if (share > 0 && share < 0.999f) rx.nvCir = (float)(asp * asp * share / (1.0 - share));
    }
    return true;
}

// The channel response of symbol l from the scattered pilots of its neighbours as well: every carrier k = dx m carries a pilot every dy symbols, so
// the pilots of the symbols around l, interpolated in time to l, form a comb of spacing dx instead of the dx dy of l's own pilots. Its impulse
// response is dy times longer (N / dx samples), long enough for echoes up to the guard interval: from l's own comb (N / (dx dy) samples, 1024
// for 8K SP4_2) an echo later than 3/4 of that aliases, and the denoised estimate is wrong. The noise taps are then dropped (cirDenoiseChannel).
bool timeCombChannel(const SubframeParams& s, const std::vector<SymbolRx>& rx, int l, std::vector<std::vector<uint8_t>>& kinds, std::vector<cf32>& hch) {
    const int noc = numCarriers(s.fftSize, s.cred), N = s.fftSize;
    const int dx = spDx(s.spPattern), dy = spDy(s.spPattern), L = (int)rx.size();
    if (dy < 2 || isBoundarySymbol(s, l) || L < 2) return false;
    const auto r = referenceSequence(noc);
    const double asp = spAmplitude(s), acp = continualPilotAmplitude();
    const int mid = (noc - 1) / 2;
    if (kinds.size() != (size_t)L) kinds.assign((size_t)L, {});
    auto kindOf = [&](int j) -> const std::vector<uint8_t>& { if (kinds[(size_t)j].empty()) kinds[(size_t)j] = subframeCarrierKinds(s, j); return kinds[(size_t)j]; };
    // the pilot estimate of carrier k in symbol j, with the common phase of j against l taken off (carrier offset, phase noise)
    std::vector<cf32> rot((size_t)L, cf32(1, 0));
    for (int j = std::max(0, l - dy); j <= std::min(L - 1, l + dy); j++) {   // only the symbols that lend pilots below
        if (j == l || rx[(size_t)j].hch.size() != (size_t)noc) continue;
        std::complex<double> c(0, 0);
        for (int k = 0; k < noc; k++) c += std::complex<double>(rx[(size_t)l].hch[(size_t)k]) * std::conj(std::complex<double>(rx[(size_t)j].hch[(size_t)k]));
        const double m = std::abs(c);
        if (m > 0) rot[(size_t)j] = cf32((float)(c.real() / m), (float)(c.imag() / m));
    }
    auto pilot = [&](int j, int k, cf32& v) {
        if (j < 0 || j >= L || rx[(size_t)j].y.size() != (size_t)noc) return false;
        const uint8_t kd = kindOf(j)[(size_t)k];
        if (kd != 1 && kd != 2 && kd != 4) return false;
        if (std::abs(k - mid) <= 1 && noc > 64) return false;
        const double a = kd == 2 ? acp : asp;
        v = rx[(size_t)j].y[(size_t)k] / (float)(2 * a * (0.5 - r[(size_t)k])) * rot[(size_t)j];
        return true;
    };
    std::vector<cf32> est((size_t)noc);
    std::vector<uint8_t> ok((size_t)noc, 0);
    for (int k = 0; k < noc; k += dx) {
        cf32 v;
        if (pilot(l, k, v)) { est[(size_t)k] = v; ok[(size_t)k] = 1; continue; }
        // the nearest symbols before and after l with a pilot on k (boundary symbols have one on every dx)
        int j1 = l - 1, j2 = l + 1;
        cf32 v1, v2;
        bool h1 = false, h2 = false;
        for (; j1 >= std::max(0, l - dy) && !(h1 = pilot(j1, k, v1)); j1--) {}
        for (; j2 <= std::min(L - 1, l + dy) && !(h2 = pilot(j2, k, v2)); j2++) {}
        if (h1 && h2) { const float t = (float)(l - j1) / (float)(j2 - j1); est[(size_t)k] = v1 * (1 - t) + v2 * t; ok[(size_t)k] = 1; }
        else if (h1 || h2) { est[(size_t)k] = h1 ? v1 : v2; ok[(size_t)k] = 1; }
    }
    return cirDenoiseChannel(N, noc, dx, 0, est, ok, hch);
}

void smoothChannel(const std::vector<SymbolRx>& rx, int l, int half, std::vector<cf32>& out) {
    const std::vector<cf32>& h0 = rx[l].hch;
    const size_t noc = h0.size();
    out = h0;
    if (half <= 0) return;
    std::vector<cf32> acc(h0);
    int count = 1;
    for (int j = std::max(0, l - half); j <= std::min((int)rx.size() - 1, l + half); j++) {
        if (j == l || rx[j].hch.size() != noc) continue;
        // the common phase between the two symbols (carrier offset, phase noise) is taken off before averaging
        std::complex<double> c(0, 0);
        for (size_t k = 0; k < noc; k++) c += std::complex<double>(h0[k]) * std::conj(std::complex<double>(rx[j].hch[k]));
        const float m = std::abs(c) > 0 ? 1.f / (float)std::abs(c) : 0.f;
        const cf32 rot((float)c.real() * m, (float)c.imag() * m);
        for (size_t k = 0; k < noc; k++) acc[k] += rx[j].hch[k] * rot;
        count++;
    }
    const float inv = 1.f / (float)count;
    for (size_t k = 0; k < noc; k++) out[k] = acc[k] * inv;
}

void symbolCells(const SubframeParams& s, int l, const SymbolRx& rx, const std::vector<cf32>& hch, std::vector<cf32>& cells, std::vector<float>* weights) {
    const int noc = numCarriers(s.fftSize, s.cred);
    auto kind = subframeCarrierKinds(s, l);
    std::vector<cf32> a;
    std::vector<float> aw;
    {   // cells in a deep fade of the channel estimate are mostly noise: they become erasures (zero, which the decoders read as no information)
        double hm = 0;
        for (int k = 0; k < noc; k++) hm += std::norm(hch[k]);
        const float lim = (float)(kFadeErase * hm / noc);
        const float inv = hm > 0 ? (float)(noc / hm) : 0.f;
        for (int k = 0; k < noc; k++) if (kind[k] == 0) {
            const float p = std::norm(hch[k]);
            a.push_back(p < lim ? cf32(0, 0) : rx.y[k] / hch[k]);
            if (weights) aw.push_back(p < lim ? 0.f : std::min(8.f, p * inv));   // the cell's noise is the symbol's times mean |h|^2 / |h|^2
        }
    }
    const int nd = (int)a.size();
    cells.assign(nd, cf32(0, 0));
    if (weights) weights->assign((size_t)nd, 1.f);
    if (s.freqInterleaver) {
        const int fl = l + s.fiOffset;
        auto h = frequencyInterleaverSequence(s.fftSize, nd, fl);
        if (s.fftSize == 32768 && (fl % 2) == 0) { for (int q = 0; q < nd; q++) { cells[q] = a[h[q]]; if (weights) (*weights)[(size_t)q] = aw[(size_t)h[q]]; } }
        else { for (int q = 0; q < nd; q++) { cells[h[q]] = a[q]; if (weights) (*weights)[(size_t)h[q]] = aw[(size_t)q]; } }
    } else { cells = a; if (weights) *weights = aw; }
}

bool demodulateSubframeSymbol(const SubframeParams& s, int l, const cf32* x, std::vector<cf32>& cells, float* noiseVar) {
    SymbolRx rx;
    if (!receiveSymbol(s, l, x, rx)) return false;
    symbolCells(s, l, rx, rx.hch, cells);
    if (noiseVar) *noiseVar = rx.nv;
    return true;
}

} // namespace atsc3
} // namespace dect2

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// 5G NR cells: the SIB1 scheduling DCI (nr_sib1.h).
#include "dect2/nr/nr_sib1.h"
#include "dect2/cell/cell_dsp.h"
#include "dect2/dsp/fftutil.h"
#include <algorithm>
#include <cmath>
#include <random>

namespace dect2::nr {

bool sib1Coreset(const Mib& m, int ssbScs, Coreset& cs) {
    if (m.kSsb > 23) return false;
    const int scs = m.scs30 ? 30 : 15;
    if (scs != ssbScs) return false;   // a PDCCH at another spacing than the SSB is not handled
    if (!coreset0Info(ssbScs, scs, m.coreset0, cs.rbs, cs.syms, cs.offRb)) return false;
    cs.startK = -m.kSsb - cs.offRb * 12;
    return true;
}

bool sib1Occasion(int ss0, int i, int scs, int nCs, int& slot, int& sym0, int& parity) {
    if (ss0 < 0 || ss0 > 15) return false;
    static const int O[16] = {0, 0, 2, 2, 5, 5, 7, 7, 0, 5, 0, 0, 2, 2, 5, 5};
    static const int twoSets[16] = {0, 1, 0, 1, 0, 1, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0};
    static const int M2[16] = {2, 1, 2, 1, 2, 1, 2, 1, 4, 4, 2, 2, 2, 2, 2, 2};   // M x 2
    static const int S0[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 1, 2, 1, 2};
    const int mu = scs == 30 ? 1 : 0, spf = 10 << mu;
    const int x = (O[ss0] << mu) + (i * M2[ss0]) / 2;
    slot = x % spf;
    parity = (x / spf) & 1;
    sym0 = twoSets[ss0] ? ((i & 1) ? nCs : 0) : S0[ss0];
    return true;
}

int sib1FreqBits(int n) { int v = n * (n + 1) / 2, b = 0; while ((1 << b) < v) b++; return b; }
int sib1Riv(int st, int len, int n) { return (len - 1 <= n / 2) ? n * (len - 1) + st : n * (n - len + 1) + (n - 1 - st); }
void sib1RivDecode(int riv, int n, int& st, int& len) {
    const int a = riv / n, b = riv % n;
    if (b + a + 1 <= n) { len = a + 1; st = b; } else { len = n - a + 1; st = n - 1 - b; }
}

static void putBits(Bits& b, int v, int n) { for (int i = n - 1; i >= 0; i--) b.push_back((uint8_t)(v >> i & 1)); }
static int getBits(const Bits& b, size_t& p, int n) { int v = 0; for (int i = 0; i < n; i++) v = v << 1 | b[p++]; return v; }

Bits sib1DciBits(const Sib1Dci& d, int nRb) {
    Bits a;
    putBits(a, d.freq, sib1FreqBits(nRb)); putBits(a, d.time, 4); putBits(a, d.vrb, 1); putBits(a, d.mcs, 5); putBits(a, d.rv, 2);
    putBits(a, d.siInd, 1); putBits(a, 0, 15);
    return a;
}
bool sib1DciFields(const Bits& a, int nRb, Sib1Dci& d) {
    const int nf = sib1FreqBits(nRb);
    if ((int)a.size() != nf + 28) return false;
    size_t p = 0;
    d.freq = getBits(a, p, nf); d.time = getBits(a, p, 4); d.vrb = getBits(a, p, 1); d.mcs = getBits(a, p, 5); d.rv = getBits(a, p, 2);
    d.siInd = getBits(a, p, 1);
    return true;
}

static int bundleOf(int x, int nBundle, int pci) {   // interleaved, bundle size 6, R = 2 (38.211 7.3.2.2)
    const int R = 2, C = nBundle / R, c = x / R, r = x % R;
    return (r * C + c + pci) % nBundle;
}

std::vector<std::pair<int, int>> pdcchDataRes(const Coreset& cs, int pci, int al, int cce) {
    std::vector<std::pair<int, int>> v;
    const int nBundle = cs.rbs * cs.syms / 6;
    for (int x = cce; x < cce + al; x++) {
        const int b = bundleOf(x, nBundle, pci);
        for (int q = 0; q < 6; q++) {
            const int reg = 6 * b + q, rb = reg / cs.syms, sym = reg % cs.syms;   // REGs numbered time first
            for (int kk = 0; kk < 12; kk++) if (kk % 4 != 1) v.push_back({sym, 12 * rb + kk});
        }
    }
    return v;
}

static void pdcchScr(Bits& e, int pci) {
    const Bits s = cell::gold((uint32_t)pci, e.size());
    for (size_t i = 0; i < e.size(); i++) e[i] ^= s[i];
}

Bits pdcchEncode(const Bits& a, int pci, int al, uint32_t rnti) {
    Bits c(24, 1);
    c.insert(c.end(), a.begin(), a.end());
    cell::appendCrc(c, cell::kCrc24C, 24, rnti & 0xFFFF);
    c.erase(c.begin(), c.begin() + 24);
    const int E = 108 * al;
    const PolarCode pc = polarCode((int)c.size(), E, 9, true);
    Bits e = polarRateMatch(pc, polarEncode(pc, c));
    pdcchScr(e, pci);
    return e;
}

std::vector<cf32> pdcchDmrs(int pci, int slot, int lsym, int rbs) {
    const uint32_t cinit = (uint32_t)((((uint64_t)(14 * slot + lsym + 1) * (uint64_t)(2 * pci + 1)) << 17) + (uint64_t)(2 * pci)) & 0x7FFFFFFFu;
    const Bits c = cell::gold(cinit, (size_t)(6 * rbs));
    std::vector<cf32> r((size_t)(3 * rbs));
    const float q = (float)M_SQRT1_2;
    for (size_t m = 0; m < r.size(); m++) r[m] = cf32(c[2 * m] ? -q : q, c[2 * m + 1] ? -q : q);
    return r;
}

std::vector<PdcchSym> sib1Generate(const GenCell& g, int sfn, bool hrf, uint32_t seed) {
    std::vector<PdcchSym> out;
    Coreset cs;
    if (!g.dciOn || !sib1Coreset(g.mib, g.scsKhz, cs)) return out;
    const int mu = g.scsKhz == 30 ? 1 : 0, spf = 10 << mu, spH = spf / 2;
    std::mt19937 rng(seed);
    const float q = (float)M_SQRT1_2;
    const Bits e = pdcchEncode(sib1DciBits(g.dci, cs.rbs), g.pci, g.dciAl, g.dciRnti);
    const auto dre = pdcchDataRes(cs, g.pci, g.dciAl, g.dciCce);
    for (int i = 0; i < g.lmax; i++) {
        if (!(g.ssbMask >> i & 1)) continue;
        int slot, sym0, par;
        if (!sib1Occasion(g.mib.ss0, i, g.scsKhz, cs.syms, slot, sym0, par)) continue;
        if (par != (sfn & 1) || (slot >= spH) != hrf) continue;
        for (int t = 0; t < cs.syms; t++) {
            PdcchSym ps;
            ps.l = (slot % spH) * 14 + sym0 + t;
            std::vector<cf32> grid((size_t)cs.rbs * 12, cf32(0, 0));
            for (auto& v : grid) v = cf32(rng() & 1 ? -q : q, rng() & 1 ? -q : q);   // the other CCEs
            const auto dm = pdcchDmrs(g.pci, slot, sym0 + t, cs.rbs);
            for (int rb = 0; rb < cs.rbs; rb++) for (int j = 0; j < 3; j++) grid[(size_t)(12 * rb + 4 * j + 1)] = dm[(size_t)(3 * rb + j)];
            for (size_t j = 0; j < dre.size(); j++)
                if (dre[j].first == t) grid[(size_t)dre[j].second] = cf32(e[2 * j] ? -q : q, e[2 * j + 1] ? -q : q);
            for (int kc = 0; kc < cs.rbs * 12; kc++) ps.re.push_back({cs.startK + kc, grid[(size_t)kc]});
            out.push_back(std::move(ps));
        }
    }
    return out;
}

// ---------------------------------------------------------------------------------------------------------------- receiver
namespace {
struct Chk { uint32_t rnti; };
bool dciCrc(const Bits& c, void* ctx) {
    Bits b(24, 1);
    b.insert(b.end(), c.begin(), c.end());
    return cell::checkCrc(b, cell::kCrc24C, 24, ((Chk*)ctx)->rnti & 0xFFFF);
}
}

Sib1Info sib1FindDci(const cf32* x, size_t n, double fs, double offsetHz, const CellResult& cr, uint32_t rnti) {
    Sib1Info res;
    const Mib& m = cr.anchorMib;
    Coreset cs;
    if (!cr.hasAnchor || cr.pssPos.empty() || !sib1Coreset(m, cr.scsKhz, cs)) return res;
    int slot0, sym0, par;
    if (!sib1Occasion(m.ss0, m.ssbIdx, cr.scsKhz, cs.syms, slot0, sym0, par)) return res;
    const int scs = cr.scsKhz, mu = scs == 30 ? 1 : 0, spf = 10 << mu, spH = spf / 2;
    const double scsHz = scs * 1e3;
    int nfft = 512;
    while (nfft < 4096 && (cs.startK - 120 < -nfft / 2 || cs.startK + cs.rbs * 12 - 1 - 120 >= nfft / 2)) nfft *= 2;
    if (cs.startK - 120 < -nfft / 2 || cs.startK + cs.rbs * 12 - 1 - 120 >= nfft / 2) return res;
    const double fsR = nfft * scsHz;
    if (fs < fsR * 0.97) return res;
    Numerology nr, n256; nr.scsKhz = scs; nr.nfft = nfft; n256.scsKhz = scs; n256.nfft = 256;
    const double fsS = 256 * scsHz;
    const int l0 = ssbFirstSymbol(m.ssbIdx, 8);
    if (l0 < 0) return res;
    const double toIn = fs / fsS;
    const double halfIn = 0.005 * fs, slotIn = halfIn / spH;
    const int slotLen = (int)std::lround(fsR * 0.001 / (1 << mu)), pad = 16, d = nfft / 32;
    const int nS = cs.rbs * 12;
    const double bw = std::min(fsR, 2.0 * std::max(std::abs(cs.startK - 120), std::abs(cs.startK + nS - 1 - 120)) * scsHz + 8 * scsHz);
    const int nBundle = cs.rbs * cs.syms / 6;
    const Chk chk{rnti};
    static thread_local std::unique_ptr<Fft> fft;
    static thread_local int fftN = 0;
    if (!fft || fftN != nfft) { fft.reset(new Fft((size_t)nfft)); fftN = nfft; }
    for (double pp : cr.pssPos) {
        const double half0 = pp - (double)(n256.symStart(l0) + n256.cpLen(l0)) * toIn;
        const double frame = half0 - (m.hrf ? halfIn : 0.0) + (((par ^ (m.sfn & 1)) & 1) ? 2 * halfIn : 0.0);
        for (int sl = slot0; sl < slot0 + 2; sl++) {   // the occasion's two slots (a frame wrap is left out)
            if (sl >= spf) break;
            const double hs = frame + (sl >= spH ? halfIn : 0.0), st = hs + (sl % spH) * slotIn;
            const double from = st - pad * fs / fsR;
            if (from < 0 || from + (slotLen + 2 * pad) * fs / fsR >= (double)n) continue;
            const std::vector<cf32> w = cell::resampleBlock(x, n, fs, fsR, offsetHz + cr.anchorCfo, bw, from, (size_t)(slotLen + 2 * pad));
            const int base = nr.symStart((sl % spH) * 14);
            std::vector<std::vector<cf32>> Y((size_t)cs.syms, std::vector<cf32>((size_t)nS));
            std::vector<cf32> b((size_t)nfft);
            bool ok = true;
            for (int t = 0; t < cs.syms && ok; t++) {
                const int l = (sl % spH) * 14 + sym0 + t;
                const long s0 = pad + nr.symStart(l) - base + nr.cpLen(l) - d;
                if (s0 < 0 || (size_t)(s0 + nfft) > w.size()) { ok = false; break; }
                for (int i = 0; i < nfft; i++) b[(size_t)i] = w[(size_t)(s0 + i)];
                fft->forward(b.data());
                for (int kc = 0; kc < nS; kc++) {
                    const int kb = cs.startK + kc - 120, bi = (kb + nfft) % nfft;
                    const double a = 2 * M_PI * kb * d / nfft;
                    Y[(size_t)t][(size_t)kc] = b[(size_t)bi] * cf32((float)std::cos(a), (float)std::sin(a)) / (float)nfft;
                }
            }
            if (!ok) continue;
            // the channel per (bundle, symbol): a line through the DMRS of its REGs; the noise from the residual
            std::vector<std::vector<cf32>> H((size_t)cs.syms, std::vector<cf32>((size_t)nS, cf32(0, 0)));
            std::vector<std::vector<float>> NV((size_t)cs.syms, std::vector<float>((size_t)nS, 1e-6f));
            for (int t = 0; t < cs.syms; t++) {
                const auto dm = pdcchDmrs(cr.pci, sl, sym0 + t, cs.rbs);
                for (int bd = 0; bd < nBundle; bd++) {
                    std::vector<int> rbs;
                    for (int q = 0; q < 6; q++) { const int reg = 6 * bd + q; if (reg % cs.syms == t) rbs.push_back(reg / cs.syms); }
                    std::vector<double> ks; std::vector<cf32> zs;
                    for (int rb : rbs) for (int j = 0; j < 3; j++) {
                        const int kc = 12 * rb + 4 * j + 1;
                        ks.push_back(kc); zs.push_back(Y[(size_t)t][(size_t)kc] * std::conj(dm[(size_t)(3 * rb + j)])); 
                    }
                    const size_t np = ks.size();
                    double km = 0; cf32 zm(0, 0);
                    for (size_t i = 0; i < np; i++) { km += ks[i]; zm += zs[i]; }
                    km /= (double)np; zm /= (float)np;
                    cf32 sxz(0, 0); double sxx = 0;
                    for (size_t i = 0; i < np; i++) { sxz += (float)(ks[i] - km) * (zs[i] - zm); sxx += (ks[i] - km) * (ks[i] - km); }
                    const cf32 slope = sxx > 0 ? sxz / (float)sxx : cf32(0, 0);
                    double res = 0;
                    for (size_t i = 0; i < np; i++) res += std::norm(zs[i] - zm - slope * (float)(ks[i] - km));
                    const float nv = (float)std::max(1e-9, res / std::max(1.0, (double)np - 2));
                    for (int rb : rbs) for (int kk = 0; kk < 12; kk++) {
                        const int kc = 12 * rb + kk;
                        H[(size_t)t][(size_t)kc] = zm + slope * (float)(kc - km);
                        NV[(size_t)t][(size_t)kc] = nv;
                    }
                }
            }
            for (int al : {4, 8, 16}) {
                const int nCce = nBundle;
                if (al > nCce) continue;
                const int M = al == 4 ? 4 : al == 8 ? 2 : 1;
                std::vector<int> starts;
                for (int mi = 0; mi < M; mi++) {
                    const int s = al * ((mi * nCce / (al * M)) % (nCce / al));
                    if (std::find(starts.begin(), starts.end(), s) == starts.end()) starts.push_back(s);
                }
                for (int s : starts) {
                    const auto re = pdcchDataRes(cs, cr.pci, al, s);
                    std::vector<float> llr(re.size() * 2);
                    const Bits scr = cell::gold((uint32_t)cr.pci, llr.size());
                    for (size_t j = 0; j < re.size(); j++) {
                        const cf32 h = H[(size_t)re[j].first][(size_t)re[j].second], y = Y[(size_t)re[j].first][(size_t)re[j].second];
                        const cf32 z = y * std::conj(h);
                        const float nv = NV[(size_t)re[j].first][(size_t)re[j].second];
                        llr[2 * j] = z.real() / nv; llr[2 * j + 1] = z.imag() / nv;
                    }
                    for (size_t i = 0; i < llr.size(); i++) if (scr[i]) llr[i] = -llr[i];
                    const int K = sib1FreqBits(cs.rbs) + 28 + 24;
                    const PolarCode pc = polarCode(K, 108 * al, 9, true);
                    const std::vector<float> dl = polarRateRecover(pc, llr.data());
                    Bits c;
                    if (!polarDecode(pc, dl, 8, c, dciCrc, (void*)&chk)) continue;
                    Bits a(c.begin(), c.end() - 24);
                    Sib1Dci dc;
                    if (!sib1DciFields(a, cs.rbs, dc)) continue;
                    res.found = true; res.al = al; res.cce = s; res.slot = sl; res.sym0 = sym0; res.dci = dc;
                    sib1RivDecode(dc.freq, cs.rbs, res.rbStart, res.rbLen);
                    return res;
                }
            }
        }
    }
    return res;
}

} // namespace dect2::nr

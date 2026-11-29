// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
// LR-FHSS framing, convolutional codes, hop sequence and test-signal generator (see lrfhss.h).
// The frame layout, CRCs, whitening, convolutional tables, puncturing, interleavers, header layout and hop-sequence generator follow Semtech's
// published transmit-side driver (lr_fhss_mac.c, sx126x_lr_fhss.c; The Clear BSD License, Copyright Semtech Corporation 2021, credited in
// tools/credits_data.tsv). OnAir's code is a C++ re-implementation that adds the receive side.
#include "dect2/lrfhss/lrfhss.h"
#include <algorithm>
#include <cmath>

namespace dect2 {
namespace lrfhss {

namespace {
const uint8_t kT13[128] = {0, 7 , 3, 4 , 7, 0 , 4, 3 , 6, 1 , 5, 2 , 1, 6 , 2, 5 , 1, 6 , 2, 5 , 6, 1 , 5, 2 , 7, 0 , 4, 3 , 0, 7 , 3, 4 , 4, 3 , 7, 0 , 3, 4 , 0, 7 , 2, 5 , 1, 6 , 5, 2 , 6, 1 , 5, 2 , 6, 1 , 2, 5 , 1, 6 , 3, 4 , 0, 7 , 4, 3 , 7, 0 , 7, 0 , 4, 3 , 0, 7 , 3, 4 , 1, 6 , 2, 5 , 6, 1 , 5, 2 , 6, 1 , 5, 2 , 1, 6 , 2, 5 , 0, 7 , 3, 4 , 7, 0 , 4, 3 , 3, 4 , 0, 7 , 4, 3 , 7, 0 , 5, 2 , 6, 1 , 2, 5 , 1, 6 , 2, 5 , 1, 6 , 5, 2 , 6, 1 , 4, 3 , 7, 0 , 3, 4 , 0, 7};
const uint8_t kT12[32] = {0, 3 , 1, 2 , 2, 1 , 3, 0 , 2, 1 , 3, 0 , 0, 3 , 1, 2 , 3, 0 , 2, 1 , 1, 2 , 0, 3 , 1, 2 , 0, 3 , 3, 0 , 2, 1};
const uint8_t kIl[80] = {0, 18, 36, 54, 72, 4, 22, 40, 58, 76, 8, 26, 44, 62, 12, 30, 48, 66, 16, 34, 52, 70, 1, 19, 37, 55, 73, 5, 23, 41, 59, 77, 9, 27, 45, 63, 13, 31, 49, 67, 17, 35, 53, 71, 2, 20, 38, 56, 74, 6, 24, 42, 60, 78, 10, 28, 46, 64, 14, 32, 50, 68, 3, 21, 39, 57, 75, 7, 25, 43, 61, 79, 11, 29, 47, 65, 15, 33, 51, 69};
const uint16_t kChanCount[10] = {80, 176, 280, 376, 688, 792, 1480, 1584, 3120, 3224};   // in 488.28125 Hz units, indexed by bandwidth code
const uint8_t kPoly1[6] = {33, 45, 48, 51, 54, 57}, kPoly2[4] = {65, 68, 71, 72}, kPoly3[2] = {142, 149};
const int kCrCode[4] = {3, 1, 2, 0};   // OnAir cr 0..3 (1/3, 2/3, 1/2, 5/6) -> header field
const int kCrFromCode[4] = {3, 1, 2, 0};
const double kBwKhz[10] = {39.0625, 85.9375, 136.71875, 183.59375, 335.9375, 386.71875, 722.65625, 773.4375, 1523.4375, 1574.21875};

uint8_t crc8(const uint8_t* p, int n) { uint8_t c = 0xFF; for (int i = 0; i < n; i++) { c ^= p[i]; for (int k = 0; k < 8; k++) c = (c & 0x80) ? (uint8_t)((c << 1) ^ 0x2F) : (uint8_t)(c << 1); } return c; }
uint16_t crc16(const uint8_t* p, size_t n) { uint16_t c = 0xFFFF; for (size_t i = 0; i < n; i++) { c ^= (uint16_t)(p[i] << 8); for (int k = 0; k < 8; k++) c = (c & 0x8000) ? (uint16_t)((c << 1) ^ 0x755B) : (uint16_t)(c << 1); } return c; }
int bitAt(const std::vector<uint8_t>& v, size_t i) { return (v[i >> 3] >> (7 - (i & 7))) & 1; }
// LFSR whitening of the payload bytes (nibbles swapped after the xor)
void whiten(std::vector<uint8_t>& d, bool inverse) {
    uint8_t l = 0xFF;
    for (auto& x : d) {
        if (inverse) { const uint8_t u = (uint8_t)((x << 4) | (x >> 4)); x = u ^ l; }
        else { const uint8_t u = x ^ l; x = (uint8_t)((u << 4) | (u >> 4)); }
        l = (uint8_t)((l << 1) | (((l >> 7) ^ (l >> 5) ^ (l >> 4) ^ (l >> 3)) & 1));
    }
}
// trellis: next state (s*2+b) % ns, output nOut bits MSB first from the table
struct Trellis { int ns, nOut; const uint8_t* t; int out(int s, int b) const { return t[s * 2 + b]; } };
const Trellis kTr13 = {64, 3, kT13}, kTr12 = {16, 2, kT12};
// llr (>0 favours 0), nSteps*nOut values. Start in `start` (or any if start < 0), end in `end` (or any if < 0). Returns the input bits.
std::vector<uint8_t> viterbi(const std::vector<float>& llr, int steps, const Trellis& T, int start, int end, float* metric = nullptr) {
    const float NEG = -1e30f;
    std::vector<float> pm(T.ns, NEG), nm(T.ns);
    if (start < 0) std::fill(pm.begin(), pm.end(), 0.f); else pm[start] = 0;
    std::vector<uint8_t> surv((size_t)steps * T.ns);   // previous-state high bit is implied by the input bit: prev = (ns' >> 1) | (lsbPrevMsb)
    std::vector<uint8_t> inb((size_t)steps * T.ns);
    for (int i = 0; i < steps; i++) {
        std::fill(nm.begin(), nm.end(), NEG);
        for (int s = 0; s < T.ns; s++) {
            if (pm[s] <= NEG) continue;
            for (int b = 0; b < 2; b++) {
                const int o = T.out(s, b), ns = (s * 2 + b) % T.ns;
                float v = pm[s];
                for (int j = 0; j < T.nOut; j++) { const float m = llr[(size_t)i * T.nOut + j]; v += ((o >> (T.nOut - 1 - j)) & 1) ? -m : m; }
                if (v > nm[ns]) { nm[ns] = v; surv[(size_t)i * T.ns + ns] = (uint8_t)s; inb[(size_t)i * T.ns + ns] = (uint8_t)b; }
            }
        }
        pm.swap(nm);
    }
    int s = end;
    if (s < 0) { s = 0; for (int k = 1; k < T.ns; k++) if (pm[k] > pm[s]) s = k; }
    if (metric) *metric = pm[s];
    std::vector<uint8_t> bits(steps);
    for (int i = steps - 1; i >= 0; i--) { bits[i] = inb[(size_t)i * T.ns + s]; s = surv[(size_t)i * T.ns + s]; }
    return bits;
}
std::vector<uint8_t> convEncode(const std::vector<uint8_t>& bits, const Trellis& T, int& state) {
    std::vector<uint8_t> out;
    for (uint8_t b : bits) { const int o = T.out(state, b); for (int j = 0; j < T.nOut; j++) out.push_back((o >> (T.nOut - 1 - j)) & 1); state = (state * 2 + b) % T.ns; }
    return out;
}
const uint8_t kPunct[15] = {1, 1, 0, 0, 1, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0};
int punctLen(int cr) { return cr == 1 ? 6 : cr == 2 ? 3 : cr == 3 ? 15 : 0; }   // 0 = none (1/3)
// interleaver: output bit k takes input bit perm[k]
std::vector<int> interleavePerm(int n) {
    int step = 0; while (step * step < n) step++;
    const int stepV = step >> 1; step <<= 1;
    std::vector<int> p; int pos = 0, st = 0, sti = 0;
    for (int k = 0; k < n; k++) { p.push_back(pos); pos += step; if (pos >= n) { st += stepV; if (st >= step) { sti++; st = sti; } pos = st; } }
    return p;
}
int dataBits(int len) { return (len + 2) * 8 + 6; }
int keptBits(int len, int cr) {
    const int n = dataBits(len) * 3, pl = punctLen(cr);
    if (!pl) return n;
    int k = 0; for (int i = 0; i < n; i++) k += kPunct[i % pl];
    return k;
}
}

double gridHz(int grid) { return grid ? 25390.625 : 3906.25; }
int ocwToBw(int ocwKhz) { int b = 0; for (int i = 1; i < 10; i++) if (std::fabs(kBwKhz[i] - ocwKhz) < std::fabs(kBwKhz[b] - ocwKhz)) b = i; return b; }
int bwToOcwKhz(int bw) { return (int)std::lround(kBwKhz[std::clamp(bw, 0, 9)]); }
// n_grid as in the specification: bandwidth code and grid (grid 1 = 25.39 kHz needs a bandwidth of 722 kHz or more)
int channelCount(int bw, int grid) { return kChanCount[std::clamp(bw, 0, 9)] / (grid ? 52 : 8); }
int hopSequenceCount(int bw, int grid) { return (grid || bw < 4) ? 384 : 512; }

std::vector<int> hopChannels(int bw, int grid, int seqId, int nHops) {
    const int nGrid = channelCount(bw, grid);
    uint16_t poly = 264, seed = (uint16_t)seqId, st = 6;
    if (nGrid == 10 || nGrid == 22 || nGrid == 28 || nGrid == 30 || nGrid == 35 || nGrid == 47) { poly = kPoly1[(seqId >> 6) % 6]; seed = seqId & 0x3F; }
    else if (nGrid == 60 || nGrid == 62) { st = 56; poly = kPoly1[(seqId >> 6) % 6]; seed = seqId & 0x3F; }
    else if (nGrid == 86 || nGrid == 99) { poly = kPoly2[(seqId >> 7) & 3]; seed = seqId & 0x7F; }
    else if (nGrid == 185 || nGrid == 198) { poly = kPoly3[(seqId >> 8) & 1]; seed = seqId & 0xFF; }
    std::vector<int> r;
    for (int j = 0; j < nHops; j++) {   // lr_fhss_get_next_state
        uint16_t hop;
        do { const uint16_t lsb = st & 1; st >>= 1; if (lsb) st ^= poly; hop = seed; if (hop != st) hop ^= st; } while (hop > nGrid);
        r.push_back((uint16_t)(hop - 1));
    }
    return r;
}
// Output number 3-idx belongs to header with countdown idx; fragment f uses output number 4+f.
int gridIndex(int nGrid, int n) { return n < (nGrid >> 1) ? n : n - nGrid; }
double hopOffsetHz(int, int grid, int nGrid, int n, int deviceOffset) {
    const int gridOffset = (1 + (nGrid % 2)) * ((grid ? 52 : 8) / 2);
    return -gridIndex(nGrid, n) * gridHz(grid) - (deviceOffset + gridOffset) * 488.28125;
}

int fragmentCount(int phyLen, int cr) { return (keptBits(phyLen, cr) + 47) / 48; }
int fragmentSymbols(int f, int phyLen, int cr) { const int n = keptBits(phyLen, cr); return std::min(48, n - f * 48) + 2; }
int payloadSymbols(int phyLen, int cr) { return keptBits(phyLen, cr) + 2 * fragmentCount(phyLen, cr); }

std::vector<uint8_t> encodeHeaderBits(const Header& h) {
    uint8_t r[5] = {};
    r[0] = (uint8_t)h.len;
    r[1] = (uint8_t)((kCrCode[h.cr & 3] << 3) + ((h.grid ? 0 : 1) << 2) + (h.hop ? 2 : 0) + (h.bw >> 3));
    r[2] = (uint8_t)(((h.bw & 7) << 5) + (h.seqId >> 4));
    r[3] = (uint8_t)(((h.seqId & 15) << 4) | ((h.idx & 3) << 2));
    r[4] = crc8(r, 4);
    std::vector<uint8_t> in;
    for (int i = 0; i < 40; i++) in.push_back((r[i >> 3] >> (7 - (i & 7))) & 1);
    int st = 0;
    convEncode(in, kTr12, st);              // tail biting: the second pass starts where the first ended
    const auto c = convEncode(in, kTr12, st);
    std::vector<uint8_t> out(114, 0);
    for (int j = 0; j < 40; j++) { out[2 + j] = c[kIl[j]]; out[74 + j] = c[kIl[40 + j]]; }
    for (int j = 0; j < 32; j++) out[42 + j] = (kSyncWord >> (31 - j)) & 1;
    return out;
}
bool decodeHeader(const float* llr, Header& h) {
    std::vector<float> de(80);
    for (int j = 0; j < 40; j++) { de[kIl[j]] = llr[2 + j]; de[kIl[40 + j]] = llr[74 + j]; }
    float best = -1e30f; std::vector<uint8_t> bits;
    for (int s = 0; s < 16; s++) {
        float m; auto b = viterbi(de, 40, kTr12, s, s, &m);
        if (m > best) { best = m; bits = b; }
    }
    uint8_t r[5] = {};
    for (int i = 0; i < 40; i++) r[i >> 3] = (uint8_t)((r[i >> 3] << 1) | bits[i]);
    if (crc8(r, 4) != r[4] || (r[1] >> 5) != 0) return false;
    h.len = r[0]; h.cr = kCrFromCode[(r[1] >> 3) & 3]; h.grid = (r[1] & 4) ? 0 : 1; h.hop = (r[1] >> 1) & 1;
    h.bw = ((r[1] & 1) << 3) | (r[2] >> 5); h.seqId = ((r[2] & 31) << 4) | (r[3] >> 4); h.idx = (r[3] >> 2) & 3; h.count = h.idx + 1;
    return h.bw < 10 && (r[3] & 3) == 0;
}

std::vector<uint8_t> encodePayload(const std::vector<uint8_t>& phy, int cr) {
    std::vector<uint8_t> d = phy;
    whiten(d, false);
    const uint16_t c = crc16(d.data(), d.size());
    d.push_back((uint8_t)(c >> 8)); d.push_back((uint8_t)c); d.push_back(0);
    std::vector<uint8_t> bits;
    for (size_t i = 0; i < (phy.size() + 2) * 8 + 6; i++) bits.push_back((uint8_t)bitAt(d, i));
    int st = 0;
    const auto coded = convEncode(bits, kTr13, st);
    std::vector<uint8_t> kept;
    const int pl = punctLen(cr);
    for (size_t i = 0; i < coded.size(); i++) if (!pl || kPunct[i % pl]) kept.push_back(coded[i]);
    const auto perm = interleavePerm((int)kept.size());
    std::vector<uint8_t> out;
    for (size_t k = 0; k < kept.size(); k++) { if (k % 48 == 0) { out.push_back(0); out.push_back(0); } out.push_back(kept[perm[k]]); }
    return out;
}
bool decodePayload(const std::vector<float>& llr, int len, int cr, std::vector<uint8_t>& phy) {
    const int nk = keptBits(len, cr), nf = fragmentCount(len, cr);
    if ((int)llr.size() < nk + 2 * nf) return false;
    const auto perm = interleavePerm(nk);
    std::vector<float> kept(nk);
    for (int k = 0; k < nk; k++) kept[perm[k]] = llr[(size_t)k + 2 * (k / 48 + 1)];
    const int nIn = dataBits(len), pl = punctLen(cr);
    std::vector<float> full((size_t)nIn * 3, 0.f);
    int q = 0;
    for (size_t i = 0; i < full.size(); i++) if (!pl || kPunct[i % pl]) full[i] = kept[q++];
    const auto bits = viterbi(full, nIn, kTr13, 0, 0);
    std::vector<uint8_t> d(len + 3, 0);
    for (int i = 0; i < nIn; i++) d[i >> 3] = (uint8_t)(d[i >> 3] | (bits[i] << (7 - (i & 7))));
    if (crc16(d.data(), len) != (uint16_t)((d[len] << 8) | d[len + 1])) return false;
    phy.assign(d.begin(), d.begin() + len);
    whiten(phy, true);
    return true;
}

double packetSeconds(const Params& p, int len) {
    const int nf = fragmentCount(len, p.cr), H = p.headers;
    return ((H * kHdrSyms + payloadSymbols(len, p.cr)) + (H + nf) * kGapSyms) / kSymRate;
}

void addPacket(std::vector<std::complex<float>>& buf, double fs, double start, const Params& p, const std::vector<uint8_t>& phy, double cfoHz, float amp, double ppm) {
    const int bw = ocwToBw(p.ocwKhz), nf = fragmentCount((int)phy.size(), p.cr), H = std::clamp(p.headers, 1, 4), nGrid = channelCount(bw, p.grid);
    const int seq = p.seqId % hopSequenceCount(bw, p.grid);
    const auto pos4 = hopChannels(bw, p.grid, seq, 4 + nf);
    const auto pay = encodePayload(phy, p.cr);
    const double sps = fs / (kSymRate * (1.0 + ppm * 1e-6));
    // frequency pulse of GMSK BT 1: one symbol rectangle convolved with a Gaussian, 32 samples per symbol, peak deviation Rs/4
    const double sg = std::sqrt(std::log(2.0)) / (2 * M_PI) * 32.0;
    const int pad = 15;
    std::vector<double> pulse(32 + 2 * pad, 0.0);
    double ps = 0;
    for (int i = 0; i < (int)pulse.size(); i++) { double a = 0; for (int j = 0; j < 32; j++) { const double t = i - pad - j; a += std::exp(-t * t / (2 * sg * sg)); } pulse[i] = a; ps += a; }
    const double areaScale = 32.0 / ps;   // one symbol of rectangle: area of 32 samples at unit height, so the phase step per symbol is pi/2
    for (auto& v : pulse) v *= areaScale;
    double pos = start, ph = 0;
    size_t payPos = 0;
    for (int hop = 0; hop < H + nf; hop++) {
        std::vector<uint8_t> bits;
        int posIdx;
        if (hop < H) { Header h; h.len = (int)phy.size(); h.cr = p.cr; h.grid = p.grid; h.bw = bw; h.seqId = seq; h.idx = H - 1 - hop; h.count = H; bits = encodeHeaderBits(h); posIdx = 3 - h.idx; }
        else { const int ns = fragmentSymbols(hop - H, (int)phy.size(), p.cr); bits.assign(pay.begin() + payPos, pay.begin() + payPos + ns); payPos += ns; posIdx = 4 + (hop - H); }
        const int ns = (int)bits.size();
        const int pw = (int)pulse.size();
        std::vector<double> f((size_t)(ns * 32 + pw + 64), 0.0);
        for (int k = 0; k < ns; k++) { const double a = bits[k] ? 1.0 : -1.0; for (int i = 0; i < pw; i++) f[(size_t)k * 32 + i] += a * pulse[i] * (kSymRate / 4.0); }
        double fc = hopOffsetHz(bw, p.grid, nGrid, pos4[posIdx], p.deviceOffset) + cfoHz;
        if (hop < H && ((H - hop) % 2) == 0) fc += 244.140625;
        const long n0 = (long)std::llround(pos), n1 = (long)std::llround(pos + ns * sps);
        const long ramp = (long)std::max(8.0, fs * 1e-4);
        for (long n = n0; n < n1; n++) {
            if (n < 0 || n >= (long)buf.size()) continue;
            const double fi = std::clamp((double)(n - n0) / sps * 32.0 + pad, 0.0, (double)f.size() - 2);   // time zero = start of symbol 0
            const size_t i0 = (size_t)fi;
            const double fd = f[i0] * (1 - (fi - i0)) + f[i0 + 1] * (fi - i0);
            ph += 2 * M_PI * (fc + fd) / fs;
            double e = 1.0;
            if (n - n0 < ramp) e = 0.5 - 0.5 * std::cos(M_PI * (double)(n - n0) / ramp);
            if (n1 - n < ramp) e = std::min(e, 0.5 - 0.5 * std::cos(M_PI * (double)(n1 - n) / ramp));
            buf[n] += std::complex<float>((float)(std::cos(ph) * amp * e), (float)(std::sin(ph) * amp * e));
        }
        pos += (ns + kGapSyms) * sps;
    }
}

} // namespace lrfhss
} // namespace dect2

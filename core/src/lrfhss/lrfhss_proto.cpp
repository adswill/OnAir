// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
// LR-FHSS framing, convolutional codes, hop sequence and test-signal generator (see lrfhss.h for what is published and what is OnAir's reading).
#include "dect2/lrfhss/lrfhss.h"
#include <algorithm>
#include <cmath>

namespace dect2 {
namespace lrfhss {

double gridHz(int grid) { return grid ? 25390.625 : 3906.25; }
int channelCount(int ocwKhz, int grid) { return std::max(2, (int)std::floor(ocwKhz * 1000.0 / gridHz(grid))); }

std::vector<int> hopChannels(int seqId, int n, int hops) {
    std::vector<int> r;
    uint32_t x = 0x9E3779B9u ^ ((uint32_t)(seqId + 1) * 2654435761u);
    auto rnd = [&] { x ^= x << 13; x ^= x >> 17; x ^= x << 5; return x; };
    for (int i = 0; i < 4; i++) rnd();
    int prev = -1;
    for (int j = 0; j < hops; j++) {
        int c = prev < 0 ? (int)(rnd() % (uint32_t)n) : (prev + 1 + (int)(rnd() % (uint32_t)(n - 1))) % n;
        r.push_back(c); prev = c;
    }
    return r;
}

namespace {
struct Code { int n; int poly[3]; int period; int keep[2][3]; };
const Code kC13 = {3, {0133, 0171, 0165}, 1, {{1, 1, 1}, {1, 1, 1}}};
const Code kC23 = {2, {0133, 0171, 0}, 2, {{1, 1, 0}, {1, 0, 0}}};
const Code kC12 = {2, {0133, 0171, 0}, 1, {{1, 1, 0}, {1, 1, 0}}};
const Code& codeOf(int cr) { return cr ? kC23 : kC13; }
int par(int v) { return __builtin_parity((unsigned)v); }

std::vector<uint8_t> convEncode(const std::vector<uint8_t>& in, const Code& c) {
    std::vector<uint8_t> out;
    int s = 0;
    for (size_t i = 0; i < in.size() + 6; i++) {
        const int u = i < in.size() ? in[i] : 0, full = (u << 6) | s;
        for (int j = 0; j < c.n; j++) if (c.keep[i % c.period][j]) out.push_back((uint8_t)par(full & c.poly[j]));
        s = (full >> 1) & 63;
    }
    return out;
}
// llr positive favours 0; nIn information bits (tail excluded); the path ends in state 0
std::vector<uint8_t> viterbi(const std::vector<float>& llr, size_t nIn, const Code& c) {
    const size_t steps = nIn + 6;
    const float NEG = -1e30f;
    std::vector<float> pm(64, NEG), nm(64);
    pm[0] = 0;
    std::vector<uint8_t> surv(steps * 64);
    size_t li = 0;
    for (size_t i = 0; i < steps; i++) {
        float m[3] = {0, 0, 0};
        for (int j = 0; j < c.n; j++) if (c.keep[i % c.period][j]) m[j] = li < llr.size() ? llr[li++] : 0.f;
        std::fill(nm.begin(), nm.end(), NEG);
        for (int s = 0; s < 64; s++) {
            if (pm[s] <= NEG) continue;
            for (int u = 0; u < 2; u++) {
                if (i >= nIn && u) continue;
                const int full = (u << 6) | s;
                float v = pm[s];
                for (int j = 0; j < c.n; j++) if (c.keep[i % c.period][j]) v += par(full & c.poly[j]) ? -m[j] : m[j];
                const int ns = (full >> 1) & 63;
                if (v > nm[ns]) { nm[ns] = v; surv[i * 64 + ns] = (uint8_t)(s | (u << 6)); }
            }
        }
        pm.swap(nm);
    }
    std::vector<uint8_t> bits(nIn);
    int s = 0;
    for (size_t i = steps; i-- > 0;) {
        const uint8_t sv = surv[i * 64 + s];
        if (i < nIn) bits[i] = (sv >> 6) & 1;
        s = sv & 63;
    }
    return bits;
}
uint8_t crc8bits(const std::vector<uint8_t>& b) {
    uint8_t c = 0;
    for (uint8_t x : b) { const uint8_t fb = (uint8_t)(((c >> 7) ^ x) & 1); c = (uint8_t)(c << 1); if (fb) c ^= 0x07; }
    return c;
}
uint16_t crc16(const uint8_t* p, size_t n) {
    uint16_t c = 0xFFFF;
    for (size_t i = 0; i < n; i++) { c ^= (uint16_t)(p[i] << 8); for (int k = 0; k < 8; k++) c = (c & 0x8000) ? (uint16_t)((c << 1) ^ 0x1021) : (uint16_t)(c << 1); }
    return c;
}
void put(std::vector<uint8_t>& b, int v, int n) { for (int i = n - 1; i >= 0; i--) b.push_back((v >> i) & 1); }
int get(const std::vector<uint8_t>& b, size_t& p, int n) { int v = 0; for (int i = 0; i < n; i++) v = (v << 1) | b[p++]; return v; }
void whiten(std::vector<uint8_t>& b) {
    int r = 0x1FF;
    for (auto& x : b) { x ^= (uint8_t)(r & 1); const int fb = ((r >> 0) ^ (r >> 4)) & 1; r = (r >> 1) | (fb << 8); }
}
int codedLen(size_t nIn, int cr) { return (int)convEncode(std::vector<uint8_t>(nIn, 0), codeOf(cr)).size(); }
}

int fragmentCount(int phyLen, int cr) { return (codedLen((size_t)(phyLen + 2) * 8, cr) + kPayHopSyms - 1) / kPayHopSyms; }

std::vector<uint8_t> encodeHeaderBits(const Header& h) {
    std::vector<uint8_t> b;
    put(b, h.len, 8); put(b, h.cr, 2); put(b, h.grid, 1); put(b, h.hop, 1); put(b, h.seqId, 9); put(b, h.idx, 2); put(b, h.count - 1, 2); put(b, 0, 2);
    put(b, crc8bits(b), 8);
    std::vector<uint8_t> out;
    for (int i = 31; i >= 0; i--) out.push_back((kSyncWord >> i) & 1);
    const auto c = convEncode(b, kC12);
    out.insert(out.end(), c.begin(), c.end());
    return out;
}
bool decodeHeader(const float* llr, Header& h) {
    const auto b = viterbi(std::vector<float>(llr, llr + 82), 35, kC12);
    std::vector<uint8_t> body(b.begin(), b.begin() + 27);
    size_t p = 27;
    if (get(b, p, 8) != crc8bits(body)) return false;
    p = 0;
    h.len = get(b, p, 8); h.cr = get(b, p, 2); h.grid = get(b, p, 1); h.hop = get(b, p, 1); h.seqId = get(b, p, 9); h.idx = get(b, p, 2); h.count = get(b, p, 2) + 1;
    return get(b, p, 2) == 0 && h.cr < 2 && h.idx < h.count;
}

std::vector<uint8_t> encodePayload(const std::vector<uint8_t>& phy, int cr) {
    std::vector<uint8_t> d = phy;
    const uint16_t c = crc16(d.data(), d.size());
    d.push_back((uint8_t)(c >> 8)); d.push_back((uint8_t)c);
    std::vector<uint8_t> bits;
    for (uint8_t x : d) put(bits, x, 8);
    whiten(bits);
    const auto coded = convEncode(bits, codeOf(cr));
    const int nf = (int)((coded.size() + kPayHopSyms - 1) / kPayHopSyms);
    std::vector<uint8_t> out((size_t)nf * kPayHopSyms, 0);
    for (size_t i = 0; i < coded.size(); i++) out[(i % nf) * kPayHopSyms + i / nf] = coded[i];
    return out;
}
bool decodePayload(const std::vector<float>& llr, int len, int cr, std::vector<uint8_t>& phy) {
    const size_t nIn = (size_t)(len + 2) * 8;
    const int nc = codedLen(nIn, cr), nf = fragmentCount(len, cr);
    if (llr.size() < (size_t)nf * kPayHopSyms) return false;
    std::vector<float> de(nc);
    for (int i = 0; i < nc; i++) de[i] = llr[(size_t)(i % nf) * kPayHopSyms + i / nf];
    auto bits = viterbi(de, nIn, codeOf(cr));
    whiten(bits);
    std::vector<uint8_t> d(len + 2);
    for (size_t i = 0; i < nIn; i++) d[i / 8] = (uint8_t)((d[i / 8] << 1) | bits[i]);
    if (crc16(d.data(), len) != (uint16_t)((d[len] << 8) | d[len + 1])) return false;
    phy.assign(d.begin(), d.begin() + len);
    return true;
}

double packetSeconds(const Params& p, int len) {
    const int nf = fragmentCount(len, p.cr), H = p.headers;
    return ((H * kHdrSyms + nf * kPayHopSyms) + (H + nf) * kGapSyms) / kSymRate;
}

void addPacket(std::vector<std::complex<float>>& buf, double fs, double start, const Params& p, const std::vector<uint8_t>& phy, double cfoHz, float amp) {
    const int nf = fragmentCount((int)phy.size(), p.cr), H = p.headers, N = channelCount(p.ocwKhz, p.grid);
    const auto ch = hopChannels(p.seqId, N, H + nf);
    const auto pay = encodePayload(phy, p.cr);
    const double sps = fs / kSymRate;
    // Gaussian frequency pulse (BT 1) sampled 32 per symbol, three symbols wide
    std::vector<double> g(96);
    const double sg = std::sqrt(std::log(2.0)) / (2 * M_PI * 1.0) * 32.0;
    double gs = 0;
    for (int i = 0; i < 96; i++) { const double t = i - 47.5; g[i] = std::exp(-t * t / (2 * sg * sg)); gs += g[i]; }
    for (auto& v : g) v /= gs / 1.0;   // sums to 1 over the whole pulse; one symbol of NRZ gives the integral of 1 over 32 samples
    double pos = start;
    double ph = 0;
    for (int hop = 0; hop < H + nf; hop++) {
        std::vector<uint8_t> bits;
        if (hop < H) { Header h; h.len = (int)phy.size(); h.cr = p.cr; h.grid = p.grid; h.seqId = p.seqId; h.idx = hop; h.count = H; bits = encodeHeaderBits(h); }
        else bits.assign(pay.begin() + (size_t)(hop - H) * kPayHopSyms, pay.begin() + (size_t)(hop - H + 1) * kPayHopSyms);
        const int ns = (int)bits.size();
        std::vector<double> f((size_t)(ns + 4) * 32, 0.0);   // frequency deviation in Hz at 15625 Hz, two symbols of margin each side
        for (int k = 0; k < ns; k++) {
            const double a = bits[k] ? 1.0 : -1.0;
            for (int i = 0; i < 96; i++) { const long idx = (long)(k + 2) * 32 + i - 48 + 16; if (idx >= 0 && idx < (long)f.size()) f[idx] += a * g[i] * (kSymRate / 4.0) * 32.0; }
        }
        const double fc = (ch[hop] - (N - 1) / 2.0) * gridHz(p.grid) + cfoHz;
        const long n0 = (long)std::llround(pos), n1 = (long)std::llround(pos + ns * sps);
        const long ramp = (long)std::max(8.0, fs * 1e-4);
        for (long n = n0; n < n1; n++) {
            if (n < 0 || n >= (long)buf.size()) continue;
            const double t = ((double)(n - n0) / sps + 2.0) * 32.0 - 16.0 + 16.0 - 32.0 * 2.0 + 0.0;
            const double fi = std::clamp(t + 32.0 * 2.0, 0.0, (double)f.size() - 2);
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

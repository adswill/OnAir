// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// PACTOR-II data frames: channel coding and compression (see pactorhf_frame.h for the sources and the assumptions).
#include "dect2/pactorhf/pactorhf_frame.h"
#include <algorithm>
#include <cstring>
#include <map>

namespace dect2 { namespace pactorhf {

namespace {

const P2Level kLevels[4] = {
    {1, 2, 1, 16, 1, "1"},
    {2, 4, 2, 8, 1, "1"},
    {3, 8, 3, 4, 4, "1011"},
    {4, 16, 4, 2, 14, "10100110101011"},
};
const int kBytesStd[4] = {5, 14, 32, 59};
const int kBytesData[4] = {36, 76, 156, 276};

inline int clampSl(int sl) { return sl < 1 ? 1 : sl > 4 ? 4 : sl; }   // not std::max(1, std::min(4, sl)): that chains references to temporaries

constexpr unsigned kG1 = 0x1EB;   // 111101011
constexpr unsigned kG2 = 0x171;   // 101110001

unsigned rev9(unsigned v) { unsigned r = 0; for (int i = 0; i < 9; i++) if (v & (1u << i)) r |= 1u << (8 - i); return r; }
inline int par(unsigned v) { return __builtin_parity(v); }

void masks(const FrameHyp& h, unsigned& m1, unsigned& m2) {
    // register: bit 0 = newest input bit. A polynomial written newest-bit-first has its leftmost digit on the newest bit
    m1 = h.polyRev ? kG1 : rev9(kG1);
    m2 = h.polyRev ? kG2 : rev9(kG2);
}

std::vector<uint8_t> toBits(const std::vector<uint8_t>& b, bool msb) {
    std::vector<uint8_t> o;
    for (uint8_t v : b) for (int i = 0; i < 8; i++) o.push_back((uint8_t)((msb ? v >> (7 - i) : v >> i) & 1));
    return o;
}

// the interleaver permutation of the SCS description: OUTPUT[i] = INPUT[perm[i]]
std::vector<int> permutation(int n, int depth) {
    std::vector<int> p((size_t)n);
    int P = 0, S = 1;
    for (int i = 0; i < n; i++) {
        p[(size_t)i] = P;
        P += depth;
        if (P >= n) P = S++;
    }
    return p;
}

int grayInv(int g) { int v = 0; for (; g; g >>= 1) v ^= g; return v; }

// total coded bits on the air for the level and cycle, and the number of information bits (data + status + CRC + flush)
int infoBits(int sl, bool dm) { return (p2DataBytes(sl, dm) + 3) * 8 + 8; }

bool kept(const P2Level& L, int idx) { return L.punct[idx % L.punctLen] == '1'; }

int airBits(int sl, bool dm) { return p2Pulses(dm) * 2 * p2Level(sl).bps; }

// where coded bit number k (after interleaving, 0 .. N-1) goes: tone and pulse and bit within the symbol
inline void place(int k, int bps, int pulses, bool toneMajor, int& tone, int& pulse, int& j) {
    if (toneMajor) {
        const int half = pulses * bps;
        tone = k / half; const int r = k % half; pulse = r / bps; j = r % bps;
    } else {
        j = k % bps; const int q = k / bps; tone = q & 1; pulse = q >> 1;
    }
}

} // namespace

const P2Level& p2Level(int sl) { return kLevels[clampSl(sl) - 1]; }
int p2DataBytes(int sl, bool dm) { return (dm ? kBytesData : kBytesStd)[clampSl(sl) - 1]; }

const char* dataTypeName(int t) {
    static const char* n[] = {"ASCII", "Huffman", "Huffman (case swapped)", "reserved", "PMC German", "PMC German (case swapped)", "PMC English", "PMC English (case swapped)"};
    return n[t & 7];
}

uint16_t crc16ccitt(const uint8_t* p, size_t n) {
    uint16_t c = 0xFFFF;
    for (size_t i = 0; i < n; i++) {
        c ^= (uint16_t)((uint16_t)p[i] << 8);
        for (int k = 0; k < 8; k++) c = (c & 0x8000) ? (uint16_t)((c << 1) ^ 0x1021) : (uint16_t)(c << 1);
    }
    return c;
}

// ------------------------------------------------------------------------------------------------ compression

namespace {
constexpr size_t kTab = 254;   // entries per table
constexpr int kIdle = 0x1E;

size_t tableBase(int type, int prev) {
    // plain Huffman table 0; after a character with a Markov table, that table (German 1 .. 16 / English 17 .. 32)
    const bool pmc = type >= kPmcDe;
    if (!pmc || prev < 0 || prev > 127) return 0;
    unsigned off = kRefTab[prev];
    if (!off) return 0;
    if (type == kPmcEn || type == kPmcEnSwap) off += 8128;
    return off / 2;
}

int swapCase(int c) { return (c >= 'a' && c <= 'z') ? c - 32 : (c >= 'A' && c <= 'Z') ? c + 32 : c; }

std::string rle(const std::string& in) {
    std::string o;
    for (size_t i = 0; i < in.size(); i++) {
        if ((uint8_t)in[i] == 0x1D && i + 2 < in.size()) {
            const uint8_t code = (uint8_t)in[i + 1], cnt = (uint8_t)in[i + 2];
            const int n = (cnt >= 0x60 && cnt <= 0x7F) ? cnt - 0x60 : cnt;
            if (n >= 1 && n <= 0x60) { o.append((size_t)n, (char)code); i += 2; continue; }
        }
        o.push_back(in[i]);
    }
    return o;
}
} // namespace

std::string p2Decompress(const std::vector<uint8_t>& field, int type) {
    std::string out;
    type &= 7;
    if (type == kAscii || type == kReserved) {
        for (uint8_t b : field) if (b != kIdle) out.push_back((char)b);
        return rle(out);
    }
    const bool swap = type == kHuffmanSwap || type == kPmcDeSwap || type == kPmcEnSwap;
    size_t base = 0;
    unsigned offset = 0;
    for (uint8_t cur : field) {
        for (int j = 0; j < 8; j++) {
            if (cur & 1) offset += 2;
            const size_t idx = base + (offset >> 1);
            if (idx >= 8382) return rle(out);
            offset = kHufTab[idx];
            cur >>= 1;
            if (offset > 767) {
                const int ch = (int)(offset & 0xFF);
                base = tableBase(type, ch);
                if (ch != kIdle) out.push_back((char)(swap ? swapCase(ch) : ch));
                offset = 0;
            }
        }
    }
    return rle(out);
}

namespace {
// code bits of every character in the table starting at `base` (entries): depth-first walk of the decoding tree
struct Codes { std::map<int, std::vector<uint8_t>> c; };
void walk(size_t base, unsigned node, std::vector<uint8_t>& path, Codes& out, int depth) {
    if (depth > 40) return;
    for (int b = 0; b < 2; b++) {
        const size_t idx = base + ((node + (unsigned)b * 2) >> 1);
        if (idx >= 8382) continue;
        const unsigned v = kHufTab[idx];
        path.push_back((uint8_t)b);
        if (v > 767) { if (!out.c.count((int)(v & 0xFF))) out.c[(int)(v & 0xFF)] = path; }
        else walk(base, v, path, out, depth + 1);
        path.pop_back();
    }
}
const Codes& codesFor(size_t base) {
    static std::map<size_t, Codes> cache;
    auto it = cache.find(base);
    if (it != cache.end()) return it->second;
    Codes c; std::vector<uint8_t> path;
    walk(base, 0, path, c, 0);
    return cache[base] = std::move(c);
}
} // namespace

std::vector<uint8_t> p2Compress(const std::string& text, int type, size_t len, size_t* used) {
    type &= 7;
    std::vector<uint8_t> out(len, (uint8_t)kIdle);
    size_t n = 0;
    if (type == kAscii || type == kReserved) {
        for (; n < text.size() && n < len; n++) out[n] = (uint8_t)text[n];
        if (used) *used = n;
        return out;
    }
    const bool swap = type == kHuffmanSwap || type == kPmcDeSwap || type == kPmcEnSwap;
    std::vector<uint8_t> bits;
    size_t base = 0;
    for (; n < text.size(); n++) {
        int ch = (uint8_t)text[n] & 0x7F;
        if (swap) ch = swapCase(ch);
        const auto& cs = codesFor(base);
        auto it = cs.c.find(ch);
        if (it == cs.c.end()) continue;
        if (bits.size() + it->second.size() > len * 8) break;
        bits.insert(bits.end(), it->second.begin(), it->second.end());
        base = tableBase(type, ch);
    }
    // pad with IDLE codes (of the table in force, the decoder is back at the plain Huffman table after each)
    while (bits.size() < len * 8) {
        const auto& cs = codesFor(base);
        auto it = cs.c.find(kIdle);
        if (it == cs.c.end()) break;
        bits.insert(bits.end(), it->second.begin(), it->second.end());
        base = 0;
    }
    std::fill(out.begin(), out.end(), 0);
    for (size_t i = 0; i < len * 8; i++) {
        const uint8_t b = i < bits.size() ? bits[i] : 0;
        if (b) out[i / 8] |= (uint8_t)(1u << (i % 8));
    }
    if (used) *used = n;
    return out;
}

// ------------------------------------------------------------------------------------------------ channel coding

void p2Encode(const std::vector<uint8_t>& field, uint8_t status, int sl, bool dm, const FrameHyp& h, std::vector<uint8_t> tone[2]) {
    const P2Level& L = p2Level(sl);
    std::vector<uint8_t> body = field;
    body.resize((size_t)p2DataBytes(sl, dm), (uint8_t)kIdle);
    body.push_back(status);
    uint16_t c = crc16ccitt(body.data(), body.size());
    if (h.crcInv) c = (uint16_t)~c;
    body.push_back((uint8_t)(c >> 8)); body.push_back((uint8_t)(c & 0xFF));
    std::vector<uint8_t> info = toBits(body, h.msbFirst);
    info.resize(info.size() + 8, 0);   // flush
    unsigned m1, m2; masks(h, m1, m2);
    unsigned reg = 0;
    std::vector<uint8_t> coded;
    int idx = 0;
    for (uint8_t b : info) {
        reg = ((reg << 1) | b) & 0x1FF;
        const uint8_t o[2] = {(uint8_t)par(reg & m1), (uint8_t)par(reg & m2)};
        for (int k = 0; k < 2; k++, idx++) if (kept(L, idx)) coded.push_back(o[k]);
    }
    const int N = airBits(sl, dm);
    coded.resize((size_t)N, 0);
    const std::vector<int> perm = permutation(N, L.depth);
    std::vector<uint8_t> z((size_t)N);
    for (int i = 0; i < N; i++) z[(size_t)i] = coded[(size_t)perm[(size_t)i]];
    const int pulses = p2Pulses(dm);
    tone[0].assign((size_t)pulses, 0); tone[1].assign((size_t)pulses, 0);
    std::vector<int> val[2] = {std::vector<int>((size_t)pulses, 0), std::vector<int>((size_t)pulses, 0)};
    for (int k = 0; k < N; k++) {
        int t, p, j; place(k, L.bps, pulses, h.toneMajor, t, p, j);
        val[t][(size_t)p] |= z[(size_t)k] << (L.bps - 1 - j);
    }
    for (int t = 0; t < 2; t++) for (int p = 0; p < pulses; p++) {
        const int v = val[t][(size_t)p];
        tone[t][(size_t)p] = (uint8_t)(h.gray ? grayInv(v) : v);
    }
}

namespace {
// hard-decision Viterbi for the K = 9 rate 1/2 code. r[2*i], r[2*i+1]: received bits of step i, 2 = erased.
// Returns the path metric (corrected errors) or -1 when the best path was abandoned.
int viterbi(const std::vector<uint8_t>& r, size_t steps, unsigned m1, unsigned m2, std::vector<uint8_t>& out, int abortPer16) {
    const int NS = 256;
    std::vector<int> pm((size_t)NS, 1 << 20), npm((size_t)NS);
    pm[0] = 0;
    std::vector<uint8_t> dec(steps * NS);   // the survivor's predecessor bit (lowest bit of the previous state's 8 bits is shifted out: store its top bit)
    // registers are 9 bits: the state is the previous 8 inputs (bit 0 newest), the new register = (state << 1) | in
    uint8_t o1[512], o2[512];
    for (int reg = 0; reg < 512; reg++) { o1[reg] = (uint8_t)par((unsigned)reg & m1); o2[reg] = (uint8_t)par((unsigned)reg & m2); }
    for (size_t t = 0; t < steps; t++) {
        const uint8_t a = r[2 * t], b = r[2 * t + 1];
        std::fill(npm.begin(), npm.end(), 1 << 20);
        for (int s = 0; s < NS; s++) {
            const int base = pm[(size_t)s];
            if (base >= (1 << 20)) continue;
            for (int in = 0; in < 2; in++) {
                const int reg = (s << 1) | in;
                const int ns = reg & 0xFF;
                int m = base;
                if (a != 2) m += o1[reg] != a;
                if (b != 2) m += o2[reg] != b;
                if (m < npm[(size_t)ns]) { npm[(size_t)ns] = m; dec[t * NS + (size_t)ns] = (uint8_t)(s >> 7); }
            }
        }
        pm.swap(npm);
        if (abortPer16 > 0 && (t & 7) == 7) {
            const int best = *std::min_element(pm.begin(), pm.end());
            if (best * 16 > abortPer16 * (int)(t + 1) + 16 * 6) return -1;
        }
    }
    // the stream ends with 8 flush zeros: state 0
    int s = 0;
    const int fin = pm[0];
    out.assign(steps, 0);
    for (size_t t = steps; t-- > 0;) {
        out[t] = (uint8_t)(s & 1);   // input bit that led into state s is bit 0
        const int top = dec[t * NS + (size_t)s];
        s = (s >> 1) | (top << 7);
    }
    return fin;
}
} // namespace

bool p2Decode(const uint8_t* t0, const uint8_t* t1, int sl, bool dm, const FrameHyp& h, P2Packet& out) {
    const P2Level& L = p2Level(sl);
    const int pulses = p2Pulses(dm), N = airBits(sl, dm);
    const uint8_t* tn[2] = {t0, t1};
    std::vector<uint8_t> z((size_t)N);
    for (int k = 0; k < N; k++) {
        int t, p, j; place(k, L.bps, pulses, h.toneMajor, t, p, j);
        int v = tn[t][p] & (L.order - 1);
        if (h.gray) v ^= v >> 1;
        z[(size_t)k] = (uint8_t)((v >> (L.bps - 1 - j)) & 1);
    }
    const std::vector<int> perm = permutation(N, L.depth);
    std::vector<uint8_t> c((size_t)N);
    for (int i = 0; i < N; i++) c[(size_t)perm[(size_t)i]] = z[(size_t)i];
    const int ib = infoBits(sl, dm);
    std::vector<uint8_t> r((size_t)ib * 2, 2);
    size_t src = 0;
    for (int i = 0; i < ib * 2; i++) if (kept(L, i)) { if (src < c.size()) r[(size_t)i] = c[src]; src++; }
    unsigned m1, m2; masks(h, m1, m2);
    std::vector<uint8_t> bits;
    const int errs = viterbi(r, (size_t)ib, m1, m2, bits, 5);   // abort when more than about 31 % of the coded bits disagree
    if (errs < 0) return false;
    std::vector<uint8_t> bytes((size_t)ib / 8 - 1);   // the last byte of the information bits is the flush
    for (size_t i = 0; i < bytes.size() * 8; i++) if (bits[i]) bytes[i / 8] |= (uint8_t)(h.msbFirst ? 0x80 >> (i % 8) : 1u << (i % 8));
    const size_t nb = bytes.size();
    const uint16_t rx = (uint16_t)((bytes[nb - 2] << 8) | bytes[nb - 1]);
    const uint16_t cc = crc16ccitt(bytes.data(), nb - 2);
    if (rx != cc && rx != (uint16_t)~cc) return false;
    out.ok = true; out.sl = sl; out.dataMode = dm; out.errors = errs;
    out.status = bytes[nb - 3];
    out.seq = out.status & 3; out.type = (out.status >> 2) & 7;
    out.longCycleWanted = out.status & 0x20; out.changeover = out.status & 0x40; out.qrt = out.status & 0x80;
    out.data.assign(bytes.begin(), bytes.begin() + (long)nb - 3);
    out.text = p2Decompress(out.data, out.type);
    return true;
}

std::vector<P2Packet> p2Scan(const std::vector<uint8_t>& t0, const std::vector<uint8_t>& t1, const FrameHyp& h, int levels) {
    std::vector<P2Packet> res;
    const size_t n = std::min(t0.size(), t1.size());
    for (int dm = 0; dm < 2; dm++) {
        const int cyc = p2Cycle(dm), pl = p2Pulses(dm);
        if (n < (size_t)pl) continue;
        // find the start: a packet inside the first cycles that is followed one cycle later by another packet of the same level. A CRC of 16 bits
        // alone lets a wrong start, level or assumption through now and then at poor SNR (many starts are tried); two in a row do not.
        bool locked = false;
        int lockOff = 0, lockSl = 0;
        auto tryAt = [&](size_t s, int sl, int sw, P2Packet& p) {
            return p2Decode(sw ? &t1[s] : &t0[s], sw ? &t0[s] : &t1[s], sl, dm != 0, h, p);
        };
        for (int o = 0; o < cyc && !locked; o++) {
            for (int sl = 1; sl <= 4 && !locked; sl++) {
                if (!(levels & (1 << (sl - 1)))) continue;
                for (int k = 0; k < 3 && !locked; k++) {
                    const size_t s = (size_t)o + (size_t)k * (size_t)cyc;
                    if (s + (size_t)cyc + (size_t)pl > n) break;
                    for (int sw = 0; sw < 2 && !locked; sw++) {
                        P2Packet p, q;
                        if (tryAt(s, sl, sw, p) && tryAt(s + (size_t)cyc, sl, 1 - sw, q)) { locked = true; lockOff = o; lockSl = sl; }
                    }
                }
            }
        }
        if (!locked) continue;
        for (size_t s = (size_t)lockOff; s + (size_t)pl <= n; s += (size_t)cyc) {
            for (int q = 0; q < 4; q++) {   // the speed level may change from cycle to cycle: the locked one first, then the others
                const int sl = ((lockSl - 1 + q) % 4) + 1;
                if (!(levels & (1 << (sl - 1)))) continue;
                bool got = false;
                for (int sw = 0; sw < 2 && !got; sw++) {
                    P2Packet p;
                    if (p2Decode(sw ? &t1[s] : &t0[s], sw ? &t0[s] : &t1[s], sl, dm != 0, h, p)) { p.swapped = sw; p.startPulse = (int)s; res.push_back(std::move(p)); got = true; }
                }
                if (got) break;
            }
        }
    }
    std::sort(res.begin(), res.end(), [](const P2Packet& a, const P2Packet& b) { return a.startPulse < b.startPulse; });
    return res;
}

}} // namespace dect2::pactorhf

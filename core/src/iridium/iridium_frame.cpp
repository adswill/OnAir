// Iridium frame layer: classification, BCH, de-interleaving and field decoding of one burst, pager message assembly, and the
// builders for the test signal. Written from the field layouts of iridium-toolkit (bitsparser.py, bch.py, FORMAT.md) and the
// symbol mapping of gr-iridium (iridium_qpsk_demod_impl.cc); the code is our own.
#include "dect2/iridium/iridium_frame.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <random>
#include "dect2/common/crc.h"
#include "dect2/common/bits.h"
#include "dect2/common/str.h"

namespace dect2 {
namespace {

typedef std::vector<uint8_t> Bits;

// ---- bits as numbers ----
uint32_t rd(const Bits& b, size_t off, int n) {
    uint32_t v = 0;
    for (int i = 0; i < n; i++) v = (v << 1) | (off + i < b.size() ? (b[off + i] & 1u) : 0u);
    return v;
}
void wr(Bits& b, uint32_t v, int n) {
    for (int i = n - 1; i >= 0; i--) b.push_back((v >> i) & 1u);
}
Bits fromStr(const char* s) {
    Bits b;
    for (; *s; s++) b.push_back(*s == '1');
    return b;
}
int popc(uint32_t v) { return dect2::bits::popcount(v); }
int bitDiff(const Bits& a, size_t off, const Bits& pat) {
    int n = 0;
    for (size_t i = 0; i < pat.size(); i++) n += ((off + i < a.size() ? a[off + i] : 0) != pat[i]);
    return n;
}
// Both bits of each symbol swapped: RAW order <-> the toolkit's own order (its symbol_reverse).
Bits swapPairs(const Bits& b) {
    Bits o(b.begin(), b.end() - (b.size() & 1));
    for (size_t i = 0; i + 1 < o.size(); i += 2) std::swap(o[i], o[i + 1]);
    return o;
}
std::string hexOf(const std::vector<uint8_t>& v, size_t n = std::string::npos) { return dect2::str::toHex(v.data(), v.size(), false, 0, n); }

// ---- BCH, GF(2) ----
int bitLen(uint32_t v) { int n = 0; while (v) { n++; v >>= 1; } return n; }
uint32_t gfMod(uint32_t poly, uint32_t num) {
    int pl = bitLen(poly);
    for (int s = bitLen(num) - pl; s >= 0; s--)
        if ((num >> (s + pl - 1)) & 1) num ^= poly << s;
    return num;
}
// bch.py: codewords of n bits, up to maxErr errors corrected by a syndrome table (poly 1897 and 1207: 31 bits, 21 data; 3545: 31 bits,
// 20 data; 465: 14 bits, 6 data; 41: 26 bits, 21 data; 29: 7 bits, 3 data).
struct Bch {
    uint32_t poly;
    int n, deg;
    std::vector<int32_t> pat;
    std::vector<uint8_t> cnt;
    Bch(uint32_t p, int nbits, int maxErr) : poly(p), n(nbits), deg(bitLen(p) - 1), pat(size_t(1) << (bitLen(p) - 1), -1), cnt(pat.size(), 0) {
        for (int a = 0; a < n; a++) {
            uint32_t r = gfMod(poly, 1u << a);
            pat[r] = int32_t(1u << a); cnt[r] = 1;
        }
        if (maxErr >= 2)
            for (int a = 0; a < n; a++)
                for (int b = a + 1; b < n; b++) {
                    uint32_t v = (1u << a) | (1u << b), r = gfMod(poly, v);
                    if (pat[r] < 0) { pat[r] = int32_t(v); cnt[r] = 2; }
                }
    }
    uint32_t encode(uint32_t data) const { uint32_t s = data << deg; return s | gfMod(poly, s); }
    // Corrects cw (nbits wide) in place; returns the number of corrected bits, -1 when it cannot.
    int repair(uint32_t& cw, int nbits) const {
        uint32_t r = gfMod(poly, cw);
        if (!r) return 0;
        if (pat[r] < 0 || (uint32_t(pat[r]) >> nbits)) return -1;
        cw ^= uint32_t(pat[r]);
        return cnt[r];
    }
};
const Bch& bch29() { static const Bch b(29, 7, 1); return b; }
const Bch& bch465() { static const Bch b(465, 14, 2); return b; }
const Bch& bch41() { static const Bch b(41, 26, 1); return b; }
const Bch& bch1897() { static const Bch b(1897, 31, 2); return b; }   // messaging
const Bch& bch1207() { static const Bch b(1207, 31, 2); return b; }   // ring alert, broadcast
const Bch& bch3545() { static const Bch b(3545, 31, 2); return b; }   // data (ACCH)

// One 32-bit block (31 BCH bits and an even-parity bit): corrects cw, returns the number of wrong bits found (-1: hopeless).
// The toolkit drops a block that needed a correction and then shows wrong parity. Here one correction with a wrong parity bit is
// taken as two errors (the parity bit itself is the second); a wrong parity after two corrections is three errors, which the code
// cannot fix, and is refused.
int block32(uint32_t& cw, int parityBit, const Bch& b) {
    int e = b.repair(cw, 31);
    if (e < 0) return -1;
    if (((popc(cw) + parityBit) & 1) == 0) return e;
    return e >= 2 ? -1 : e + 1;
}

// ---- de-interleaving (bitsparser.py de_interleave*, working on the toolkit's order) ----
template <class T>
void deInt2(const T* g, size_t len, std::vector<T>& odd, std::vector<T>& even) {
    long S = long(len / 2);
    odd.clear(); even.clear();
    for (long z = S - 2; z >= 0; z -= 2) { even.push_back(g[2 * z + 1]); even.push_back(g[2 * z]); }
    for (long z = S - 1; z >= 0; z -= 2) { odd.push_back(g[2 * z + 1]); odd.push_back(g[2 * z]); }
}
template <class T>
void deInt3(const T* g, size_t len, std::vector<T>& first, std::vector<T>& second, std::vector<T>& third) {
    long S = long(len / 2);
    first.clear(); second.clear(); third.clear();
    for (long z = S - 3; z >= 0; z -= 3) { third.push_back(g[2 * z + 1]); third.push_back(g[2 * z]); }
    for (long z = S - 2; z >= 0; z -= 3) { second.push_back(g[2 * z + 1]); second.push_back(g[2 * z]); }
    for (long z = S - 1; z >= 0; z -= 3) { first.push_back(g[2 * z + 1]); first.push_back(g[2 * z]); }
}
void inInt2(const Bits& odd, const Bits& even, Bits& out) {
    long S = long((odd.size() + even.size()) / 2);
    out.assign(size_t(2 * S), 0);
    size_t k = 0;
    for (long z = S - 2; z >= 0; z -= 2, k += 2) { out[2 * z + 1] = even[k]; out[2 * z] = even[k + 1]; }
    k = 0;
    for (long z = S - 1; z >= 0; z -= 2, k += 2) { out[2 * z + 1] = odd[k]; out[2 * z] = odd[k + 1]; }
}
void inInt3(const Bits& first, const Bits& second, const Bits& third, Bits& out) {
    long S = long((first.size() + second.size() + third.size()) / 2);
    out.assign(size_t(2 * S), 0);
    size_t k = 0;
    for (long z = S - 3; z >= 0; z -= 3, k += 2) { out[2 * z + 1] = third[k]; out[2 * z] = third[k + 1]; }
    k = 0;
    for (long z = S - 2; z >= 0; z -= 3, k += 2) { out[2 * z + 1] = second[k]; out[2 * z] = second[k + 1]; }
    k = 0;
    for (long z = S - 1; z >= 0; z -= 3, k += 2) { out[2 * z + 1] = first[k]; out[2 * z] = first[k + 1]; }
}
// de_interleave_lcw: 1-based source positions of the 46 LCW bits
const int kLcwTbl[46] = { 40, 39, 36, 35, 32, 31, 28, 27, 24, 23, 20, 19, 16, 15, 12, 11, 8, 7, 4, 3,
                          41, 38, 37, 34, 33, 30, 29, 26, 25, 22, 21, 18, 17, 14, 13, 10, 9, 6, 5, 2,
                          1, 46, 45, 44, 43, 42 };
Bits lcwDeInt(const Bits& d) {
    Bits o(46);
    for (int i = 0; i < 46; i++) o[i] = d[kLcwTbl[i] - 1];
    return o;
}
Bits lcwInt(const Bits& seq) {
    Bits o(46);
    for (int i = 0; i < 46; i++) o[kLcwTbl[i] - 1] = seq[i];
    return o;
}

const Bits& kHdrMsg() { static const Bits b = fromStr("00110011111100110011001111110011"); return b; }   // 0x9669 in BPSK
const Bits& kHdrTl() { static const Bits b = [] { Bits x(96, 0); x[0] = x[1] = 1; return x; }(); return b; }
const Bits& kFillA() { static const Bits b = fromStr("10100010011100111011111101101101"); return b; }
const Bits& kFillB() { static const Bits b = fromStr("01010100010001011100001011100110"); return b; }

// One 32-bit block: 31 BCH bits and an even-parity bit.
void putBlock32(Bits& out, uint32_t data21, const Bch& b) {
    uint32_t cw = b.encode(data21);
    wr(out, cw, 31);
    out.push_back(popc(cw) & 1);
}

// ---- time ----
const double kEra[3] = { 1173325821.0, 1399818235.0, 1739556857.0 };
const double kEraStart2 = 1425405600.0, kEraStart3 = 1768414080.0;   // 2015-03-03 18:00 and 2026-01-14 18:08 UTC
double nowUnix() {
    return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
}

// ---- checksums ----
uint16_t crc16ccitt(const std::vector<uint8_t>& v) { return crc::crc16CcittFalse(v.data(), v.size()); }   // crc-ccitt-false
// iip_crc24 of bitsparser.py: crcmod poly 0x1BBA1B5, reflected, register start 0xffffff, final xor 0x0c91b6 (zero when the frame is good).
uint32_t crc24ip(const std::vector<uint8_t>& v) {
    uint32_t reg = 0xffffff, rp = 0;
    for (int i = 0; i < 24; i++) if ((0xBBA1B5u >> i) & 1) rp |= 1u << (23 - i);
    for (uint8_t x : v) {
        reg ^= x;
        for (int k = 0; k < 8; k++) reg = (reg & 1) ? (reg >> 1) ^ rp : reg >> 1;
    }
    return reg ^ 0x0c91b6;
}
int msgChecksum7(const std::string& s) {   // inverted 7-bit sum (messagechecksum)
    int c = 0;
    for (unsigned char x : s) c = (c + x) % 128;
    return (~c) & 127;
}

// ---- the classification of a burst ----
enum class Kind { None, MS, TL, BC, LW, RA, AQ };

struct Lcw {
    int ft = 0, err = 0;
    uint32_t l2 = 0, l3 = 0;
    bool ok = false;
};
Lcw readLcw(const Bits& d) {
    Lcw l;
    Bits s = lcwDeInt(d);
    uint32_t c1 = rd(s, 0, 7), c2 = rd(s, 7, 13), c3 = rd(s, 20, 26);
    int e1 = bch29().repair(c1, 7);
    uint32_t a = c2 << 1, b = (c2 << 1) | 1;
    int e2a = bch465().repair(a, 14), e2b = bch465().repair(b, 14);
    int e2 = e2a;
    uint32_t w2 = a;
    if ((e2b >= 0 && e2b <= e2a) || e2a < 0) { e2 = e2b; w2 = b; }
    int e3 = bch41().repair(c3, 26);
    l.ft = int(c1 >> 4);
    l.l2 = w2 >> 8;
    l.l3 = c3 >> 5;
    l.ok = e1 >= 0 && e2 >= 0 && e3 >= 0;
    l.err = l.ok ? e1 + e2 + e3 : -1;
    return l;
}

Kind classify(const Bits& d, bool uplink, int& ecLcw) {
    size_t N = d.size();
    ecLcw = 0;
    // strict pass: no correction needed in the first code words
    if (N >= 32 && bitDiff(d, 0, kHdrMsg()) == 0) return Kind::MS;
    if (N >= 96 && bitDiff(d, 0, kHdrTl()) == 0) return Kind::TL;
    if (N > 70 && gfMod(29, rd(d, 0, 6)) == 0) {
        Bits o, e;
        deInt2(d.data() + 6, 64, o, e);
        if (gfMod(1207, rd(o, 0, 31)) == 0 && gfMod(1207, rd(e, 0, 31)) == 0) return Kind::BC;
    }
    if (N > 64) {
        Bits s = lcwDeInt(d);
        if (gfMod(29, rd(s, 0, 7)) == 0 && gfMod(41, rd(s, 20, 26)) == 0) {
            uint32_t c2 = rd(s, 7, 13);
            if (gfMod(465, c2 << 1) == 0 || gfMod(465, (c2 << 1) | 1) == 0) return Kind::LW;
        }
    }
    if (N >= 96) {
        Bits a, b, c;
        deInt3(d.data(), 96, a, b, c);
        if (gfMod(1207, rd(a, 0, 31)) == 0 && gfMod(1207, rd(b, 0, 31)) == 0 && gfMod(1207, rd(c, 0, 31)) == 0) return Kind::RA;
    }
    if (uplink && N >= 52 && N < 100) return Kind::AQ;
    // second pass with corrections (the toolkit's --harder). Every frame type is tried; each match is scored by the check bits
    // it satisfied minus about 5 bits per correction (what a chance match would be worth), and the best score wins if it is
    // high enough, so noise is not taken for a frame.
    int bestCost = 1000, bestScore = 9;
    Kind best = Kind::None;
    auto offer = [&](Kind k, int evidence, int cost) {
        int score = evidence - 5 * cost;
        if (score > bestScore) { bestScore = score; bestCost = cost; best = k; }
    };
    if (N >= 70 && !uplink) {
        uint32_t h = rd(d, 0, 6);
        int e1 = bch29().repair(h, 6);
        Bits o, e;
        deInt2(d.data() + 6, 64, o, e);
        uint32_t c1 = rd(o, 0, 31), c2 = rd(e, 0, 31);
        int e2 = block32(c1, o[31], bch1207()), e3 = block32(c2, e[31], bch1207());
        if (e1 >= 0 && e2 >= 0 && e3 >= 0 && e1 + e2 + e3 <= 3) offer(Kind::BC, 4 + 22, e1 + e2 + e3);
    }
    if (N >= 96 && !uplink) {
        Bits a, b, c;
        deInt3(d.data(), 96, a, b, c);
        uint32_t x[3] = { rd(a, 0, 31), rd(b, 0, 31), rd(c, 0, 31) };
        int par[3] = { a[31], b[31], c[31] };
        int tot = 0;
        bool good = true;
        for (int i = 0; i < 3 && good; i++) {
            int e = block32(x[i], par[i], bch1207());
            if (e < 0) good = false; else tot += e;
        }
        if (good && tot <= 4) offer(Kind::RA, 33, tot);
    }
    if (N >= 64) {
        Lcw l = readLcw(d);
        if (l.ok && l.err <= 2) offer(Kind::LW, 17, l.err);
    }
    if (N >= 96 + 8 * 8 * 12 && !uplink && bitDiff(d, 0, kHdrTl()) < 4) offer(Kind::TL, 96, bitDiff(d, 0, kHdrTl()));
    if (N >= 32 && !uplink && bitDiff(d, 0, kHdrMsg()) < 2) offer(Kind::MS, 32, bitDiff(d, 0, kHdrMsg()));
    ecLcw = bestCost < 1000 ? bestCost : 0;
    return best;
}

// ---- error correction of 32-bit blocks ----
struct Ecc {
    Bits data;
    int fixed = 0;
    bool cut = false, err = false;
};
Ecc eccBlocks(const std::vector<Bits>& blocks, const Bch& bch) {
    Ecc r;
    for (const Bits& b : blocks) {
        uint32_t cw = rd(b, 0, 31);
        int e = block32(cw, b[31], bch);
        if (e < 0) { r.cut = true; break; }
        r.fixed += e;
        wr(r.data, cw >> 10, 21);
    }
    return r;
}
bool isFill(const Bits& a, const Bits& b) {
    int x = bitDiff(a, 0, kFillA()), y = bitDiff(b, 0, kFillB());
    return x <= 2 && y <= 2;
}
std::string printable(const std::string& s) {
    std::string o;
    for (unsigned char c : s) o += (c == '\n' || (c >= 32 && c < 127)) ? char(c) : '?';
    return o;
}

// ---- IRA ----
void decodeRa(const Bits& d, IridiumFrame& f, bool guessed) {
    f.type = IridiumType::IRA; f.typeName = "IRA";
    if (d.size() < 96) return;
    std::vector<Bits> blk(3);
    deInt3(d.data(), 96, blk[0], blk[1], blk[2]);
    for (size_t p = 96; p + 64 <= d.size(); p += 64) {
        Bits o, e;
        deInt2(d.data() + p, 64, o, e);
        blk.push_back(o); blk.push_back(e);
    }
    while (blk.size() >= 5 && isFill(blk[blk.size() - 2], blk.back())) { blk.pop_back(); blk.pop_back(); }
    Ecc ec = eccBlocks(blk, bch1207());
    f.corrected = ec.fixed;
    if (ec.err || ec.data.size() < 63) return;
    const Bits& b = ec.data;
    f.satId = int(rd(b, 0, 7));
    f.beamId = int(rd(b, 7, 6));
    int pos[3];
    for (int i = 0; i < 3; i++) { pos[i] = int(rd(b, 13 + 12 * i, 12)); if (pos[i] >= 2048) pos[i] -= 4096; }
    double x = pos[0], y = pos[1], z = pos[2];
    f.hasPosition = true;
    f.lat = std::atan2(z, std::sqrt(x * x + y * y)) * 180 / M_PI;
    f.lon = std::atan2(y, x) * 180 / M_PI;
    f.altKm = std::sqrt(x * x + y * y + z * z) * 4 - 6378 + 23;
    size_t pages = (b.size() - 63) / 42;
    int n = 0;
    for (size_t i = 0; i < pages; i++) {
        bool allOnes = true;
        for (int k = 0; k < 42; k++) if (!b[63 + 42 * i + k]) { allOnes = false; break; }
        if (allOnes) break;
        f.tmsis.push_back(uint32_t(rd(b, 63 + 42 * i, 32)));
        n++;
    }
    f.paged = n;
    f.ok = true;
    // a frame that only matched after corrections must also look like a ring alert: interval 48, a position near the Earth
    if (guessed) {
        double r = std::sqrt(x * x + y * y + z * z) * 4;
        if (rd(b, 49, 7) != 48 || r < 6300 || r > 8200) f.ok = false;
    }
}

// ---- IBC ----
void decodeBc(const Bits& d, IridiumFrame& f, double ref, bool guessed) {
    f.type = IridiumType::IBC; f.typeName = "IBC";
    uint32_t h = rd(d, 0, 6);
    int e = bch29().repair(h, 6);
    if (e < 0) return;
    int bcType = int(h >> 4);
    std::vector<Bits> blk;
    for (size_t p = 6; p + 64 <= d.size() && p < 262; p += 64) {
        Bits o, ev;
        deInt2(d.data() + p, 64, o, ev);
        blk.push_back(o); blk.push_back(ev);
    }
    Ecc ec = eccBlocks(blk, bch1207());
    f.corrected = ec.fixed + e;
    if (ec.err || ec.data.size() < 84) return;   // two 42-bit blocks at least
    const Bits& b = ec.data;
    f.ok = true;
    if (bcType != 0) return;
    f.satId = int(rd(b, 0, 7));
    f.beamId = int(rd(b, 7, 6));
    if (guessed && (f.beamId > 47 || rd(b, 42, 6) > 2)) f.ok = false;   // 48 spot beams; block types 0 to 2
    f.hasBc = true;
    f.bcSlot = int(rd(b, 14, 1)); f.svBlocking = int(rd(b, 15, 1));
    f.acqClasses = rd(b, 16, 16); f.acqSubband = int(rd(b, 32, 5)); f.acqChannels = int(rd(b, 37, 3));
    f.bcInfoType = int(rd(b, 42, 6));
    if (f.bcInfoType == 0) {
        f.maxUlPower = int(rd(b, 78, 6));
        for (int i = 48; i < 78; i++) f.bcUnknown += char('0' + b[size_t(i)]);
    } else if (f.bcInfoType == 2) {
        f.hasTmsiExpiry = true;
        f.tmsiExpiryUnix = iridiumTimeFromLbfc(rd(b, 52, 32), ref);
    }
    for (size_t o = 84; o + 42 <= b.size() && f.assignments.size() < 2; o += 42) {
        IridiumAssignment a;
        a.type = int(rd(b, o, 3));
        bool zeros = true;
        for (int i = 3; i < 42; i++) if (b[o + size_t(i)]) zeros = false;
        if (a.type == 7 && zeros) a.empty = true;
        else if (a.type == 0) {
            a.randomId = int(rd(b, o + 3, 8)); a.timeslot = 1 + int(rd(b, o + 11, 2));
            a.ulSubband = int(rd(b, o + 13, 5)); a.dlSubband = int(rd(b, o + 18, 5)); a.access = 1 + int(rd(b, o + 23, 3));
            a.dtoa = int(rd(b, o + 26, 8)); if (a.dtoa > 128) a.dtoa -= 256;
            a.dfoa = int(rd(b, o + 34, 6));
        } else for (int i = 3; i < 42; i++) a.raw += char('0' + b[o + size_t(i)]);
        f.assignments.push_back(a);
    }
    if (rd(b, 42, 6) == 1) {   // type 1: the Iridium time
        uint32_t t = rd(b, 52, 32);
        f.lbfc = int(t);
        f.hasTime = true;
        f.unixTime = iridiumTimeFromLbfc(t, ref);
    }
}

// ---- pager (IMS / MSG) ----
void decodeMs(const Bits& d, IridiumFrame& f) {
    f.type = IridiumType::IMS; f.typeName = "IMS";
    std::vector<Bits> blk;
    for (size_t p = 32; p + 64 <= d.size(); p += 64) {
        Bits o, e;
        deInt2(d.data() + p, 64, o, e);
        blk.push_back(o); blk.push_back(e);
    }
    while (blk.size() >= 3 && isFill(blk[blk.size() - 2], blk.back())) { blk.pop_back(); blk.pop_back(); }
    if (blk.empty()) return;
    Ecc ec = eccBlocks(blk, bch1897());
    f.corrected = ec.fixed;
    if (ec.err || ec.data.empty()) return;
    std::vector<Bits> b21;
    for (size_t i = 0; i + 21 <= ec.data.size(); i += 21) b21.emplace_back(ec.data.begin() + i, ec.data.begin() + i + 21);
    const Bits& h = b21[0];
    bool acq = h[0];
    if (rd(h, 1, 4) != 0) return;
    int bchBlocks = int(rd(h, 15, 4));
    if (bchBlocks < 2 || size_t(bchBlocks) * 2 > b21.size()) return;
    b21.resize(size_t(bchBlocks) * 2);
    b21.erase(b21.begin());
    if (acq) {
        if (b21.size() < 2) return;
        b21.erase(b21.begin(), b21.begin() + (b21.size() >= 4 ? 4 : 2));
    }
    for (int t = 0; t < 2 && !b21.empty() && b21.back()[0]; t++) {
        for (uint8_t x : b21.back()) if (!x) return;   // a trailer that is not all ones: the toolkit calls this an error
        b21.pop_back();
    }
    f.ok = true;   // the frame itself is fine; the body decides below
    if (b21.size() < 3) return;
    Bits rest;
    for (const Bits& x : b21) rest.insert(rest.end(), x.begin() + 1, x.end());
    if (rest.size() <= 27) { f.ok = false; return; }
    uint32_t ricRev = rd(rest, 0, 22), ric = 0;
    for (int i = 0; i < 22; i++) ric |= ((ricRev >> i) & 1u) << (21 - i);   // rest[0:22][::-1]
    int fmt = int(rd(rest, 22, 5));
    if (rest.size() - 27 <= 16) { f.ok = false; return; }
    int seq = int(rd(rest, 27, 6));
    if (rd(rest, 33, 4) != 0) { f.ok = false; return; }
    f.ric = int(ric);
    f.msgSeq = seq;
    f.msgFmt = fmt;
    // 10-bit packet checksum over the blocks after the first (msg_checksum)
    {
        std::vector<Bits> bl(b21.begin() + 1, b21.end());
        uint32_t v = 0;
        for (int i = 0; i < 3; i++) v |= uint32_t(bl[0][18 + i]) << i;
        for (int i = 0; i < 7; i++) v |= uint32_t(bl[1][1 + i]) << (3 + i);
        // cs string is bl[0][-3:] + bl[1][1:8] reversed: first transmitted bit is the lowest value bit
        uint32_t sum = 0;
        for (size_t i = 0; i < bl.size(); i++) {
            if (i != 1) sum += rd(bl[i], 0, 8);
            sum += rd(bl[i], 8, 8);
            if (i != 0) sum += rd(bl[i], 16, 5);
        }
        f.crcOk = ((v + sum) % 1024) == 1023;
    }
    Bits data(rest.begin() + 43, rest.end());   // msg_data
    if (data.size() < 5) { f.ok = false; return; }
    if (fmt == 5) {
        size_t o = 5;
        int ctr = 0, ctrMax = 0;
        if (data[4]) {
            int lfl = int(rd(data, 5, 4));
            if (lfl == 0 || lfl > 2) { f.ok = false; return; }
            if (data.size() < size_t(9 + 2 * lfl)) { f.ok = false; return; }
            ctr = int(rd(data, 9, lfl));
            ctrMax = int(rd(data, 9 + lfl, lfl));
            o = size_t(9 + 2 * lfl);
        }
        if (data.size() < o + 8) { f.ok = false; return; }
        if (data[o]) { f.ok = false; return; }
        f.msgChecksum = int(rd(data, o + 1, 7));
        o += 8;
        std::string raw;
        bool etx = false;
        size_t i = o;
        for (; i + 7 <= data.size(); i += 7) {
            char c = char(rd(data, i, 7));
            if (c == 3) etx = true;
            else if (etx) { f.ok = false; }
            raw += c;
        }
        f.msgRaw = raw;
        std::string txt = raw;
        while (!txt.empty() && txt.back() == 3) txt.pop_back();
        f.msgText = printable(txt);
        f.block = ctr;
        f.blocks = ctrMax + 1;
        Bits msgdata(data.begin() + o, data.end());
        std::vector<uint8_t> bytes;
        for (size_t k = 0; k + 8 <= msgdata.size(); k += 8) bytes.push_back(uint8_t(rd(msgdata, k, 8)));
        f.hex = hexOf(bytes) + ".";
        for (size_t k = bytes.size() * 8; k < msgdata.size(); k++) f.hex += char('0' + msgdata[k]);
    } else if (fmt == 3) {
        std::string digits;
        for (size_t k = 1; k + 4 <= data.size(); k += 4) digits += "0123456789abcdef"[rd(data, k, 4)];
        f.msgRaw = digits;
        while (!digits.empty() && digits.back() == 'c') digits.pop_back();
        f.msgText = digits;
        f.block = 0; f.blocks = 1; f.msgChecksum = -1;
    } else {
        return;   // unknown format: stays an IMS frame
    }
    f.type = IridiumType::MSG;
    f.typeName = fmt == 5 ? "MSG" : "MS3";
    if (fmt == 5) f.ok = f.ok && f.crcOk;   // the toolkit checks the packet sum of ASCII messages only
}

// ---- link control word frames: voice, IP, data, sync ----
std::vector<uint8_t> payloadBytes(const Bits& d, size_t off, size_t nbytes, bool reversed) {
    std::vector<uint8_t> v;
    for (size_t k = 0; k < nbytes; k++) {
        uint32_t x = rd(d, off + 8 * k, 8), r = 0;
        for (int i = 0; i < 8; i++) r |= ((x >> i) & 1u) << (7 - i);
        v.push_back(uint8_t(reversed ? r : x));
    }
    return v;
}

// ---- Reed-Solomon checks of the voice slot (rs.py / rs6.py of the toolkit): a voice slot that passes one of them carries data, not speech ----
struct Gf { int bits, prim; std::vector<int> ex, lg; };
Gf makeGf(int bits, int prim) {
    Gf g; g.bits = bits; g.prim = prim;
    const int n = (1 << bits) - 1;
    g.ex.assign(size_t(2 * n), 0); g.lg.assign(size_t(n + 1), 0);
    int x = 1;
    for (int i = 0; i < n; i++) { g.ex[size_t(i)] = x; g.lg[size_t(x)] = i; x <<= 1; if (x > n) x ^= prim; }
    for (int i = n; i < 2 * n; i++) g.ex[size_t(i)] = g.ex[size_t(i - n)];
    return g;
}
// systematic parity (nsym symbols) of msg, generator roots alpha^(fcr..fcr+nsym-1), as reedsolo rs_encode_msg
std::vector<int> rsParity(const Gf& g, const std::vector<int>& msg, int nsym, int fcr) {
    const int n = (1 << g.bits) - 1;
    auto mul = [&](int a, int b) { return (a && b) ? g.ex[size_t(g.lg[size_t(a)] + g.lg[size_t(b)])] : 0; };
    std::vector<int> gen{1};
    for (int i = 0; i < nsym; i++) {
        const int r = g.ex[size_t(((fcr + i) % n))];
        std::vector<int> t(gen.size() + 1, 0);
        for (size_t j = 0; j < gen.size(); j++) { t[j] ^= gen[j]; t[j + 1] ^= mul(gen[j], r); }
        gen = t;
    }
    std::vector<int> rem(size_t(nsym), 0);
    for (int m : msg) {
        const int fb = m ^ rem[0];
        for (int j = 0; j + 1 < nsym; j++) rem[size_t(j)] = rem[size_t(j + 1)] ^ mul(fb, gen[size_t(j + 1)]);
        rem[size_t(nsym - 1)] = mul(fb, gen[size_t(nsym)]);
    }
    return rem;
}
// toolkit rs.py: 31 message bytes + 8 check bytes (the other 8 of the RS(55,31) code are not sent), prim 0x11d, first root alpha^0
bool rs8Ok(const std::vector<uint8_t>& pf) {
    static const Gf g = makeGf(8, 0x11d);
    if (pf.size() < 39) return false;
    std::vector<int> m(pf.begin(), pf.begin() + 31);
    const std::vector<int> par = rsParity(g, m, 16, 0);
    for (int i = 0; i < 8; i++) if (par[size_t(i)] != pf[size_t(31 + i)]) return false;
    return true;
}
// toolkit rs6.py: 42 six-bit message symbols + 10 check symbols, prim 0x43, first root alpha^54
bool rs6Ok(const Bits& d, size_t off) {
    static const Gf g = makeGf(6, 0x43);
    if (d.size() < off + 312) return false;
    std::vector<int> sy;
    for (int i = 0; i < 52; i++) sy.push_back(int(rd(d, off + 6 * size_t(i), 6)));
    std::vector<int> m(sy.begin(), sy.begin() + 42);
    const std::vector<int> par = rsParity(g, m, 10, 54);
    for (int i = 0; i < 10; i++) if (par[size_t(i)] != sy[size_t(42 + i)]) return false;
    return true;
}

// Reed-Solomon with the last nErase symbols erased (toolkit rs.py / rs6.py: reedsolo rs_correct_msg). r is the whole word (sent symbols, then
// zeros for the erased ones). Errors are found with Berlekamp-Massey on the erasure-modified syndromes, then every unknown value (erasures and
// errors) is solved from the syndromes by Gaussian elimination; the result must have all syndromes zero. Returns false when it cannot be repaired.
bool rsCorrect(const Gf& g, std::vector<int>& r, int nsym, int fcr, int nErase) {
    const int N = (1 << g.bits) - 1, n = int(r.size());
    auto mul = [&](int a, int b) { return (a && b) ? g.ex[size_t(g.lg[size_t(a)] + g.lg[size_t(b)])] : 0; };
    auto inv = [&](int a) { return g.ex[size_t(N - g.lg[size_t(a)])]; };
    auto pw = [&](long e) { return g.ex[size_t(((e % N) + N) % N)]; };
    auto synd = [&](const std::vector<int>& w, std::vector<int>& S) {
        S.assign(size_t(nsym), 0);
        bool any = false;
        for (int j = 0; j < nsym; j++) {
            const int a = pw(fcr + j);
            int s = 0;
            for (int i = 0; i < n; i++) s = mul(s, a) ^ w[size_t(i)];
            S[size_t(j)] = s;
            any |= s != 0;
        }
        return any;
    };
    std::vector<int> S;
    if (!synd(r, S)) return true;
    std::vector<int> pos;
    for (int i = n - nErase; i < n; i++) pos.push_back(i);
    std::vector<int> gam{1};
    for (int e : pos) {
        const int X = pw(n - 1 - e);
        std::vector<int> t(gam.size() + 1, 0);
        for (size_t k = 0; k < gam.size(); k++) { t[k] ^= gam[k]; t[k + 1] ^= mul(X, gam[k]); }
        gam = t;
    }
    std::vector<int> T(size_t(nsym), 0);
    for (int k = 0; k < nsym; k++)
        for (size_t j = 0; j < gam.size() && int(j) <= k; j++) T[size_t(k)] ^= mul(S[size_t(k) - j], gam[j]);
    const int nu = nErase, Nn = nsym - nu;
    std::vector<int> C{1}, B{1};
    int L = 0, m = 1, b = 1;
    for (int k = 0; k < Nn; k++) {
        int d = T[size_t(nu + k)];
        for (int i = 1; i <= L && i < int(C.size()); i++) d ^= mul(C[size_t(i)], T[size_t(nu + k - i)]);
        if (d == 0) { m++; continue; }
        std::vector<int> Tc = C;
        const int f = mul(d, inv(b));
        if (C.size() < B.size() + size_t(m)) C.resize(B.size() + size_t(m), 0);
        for (size_t i = 0; i < B.size(); i++) C[i + size_t(m)] ^= mul(f, B[i]);
        if (2 * L <= k) { L = k + 1 - L; B = Tc; b = d; m = 1; } else m++;
    }
    if (2 * L > Nn) return false;
    int found = 0;
    for (int p = 0; p < n - nErase; p++) {
        int v = 0;
        for (size_t k = 0; k < C.size(); k++) v ^= mul(C[k], pw(-long(k) * (n - 1 - p)));
        if (v == 0) { pos.push_back(p); found++; }
    }
    if (found != L) return false;
    const int M = int(pos.size());
    if (M > nsym) return false;
    std::vector<std::vector<int>> A(size_t(M), std::vector<int>(size_t(M + 1), 0));
    for (int j = 0; j < M; j++) {
        for (int k = 0; k < M; k++) A[size_t(j)][size_t(k)] = pw(long(j) * (n - 1 - pos[size_t(k)]));
        A[size_t(j)][size_t(M)] = S[size_t(j)];
    }
    for (int c = 0; c < M; c++) {
        int pv = -1;
        for (int i = c; i < M; i++) if (A[size_t(i)][size_t(c)]) { pv = i; break; }
        if (pv < 0) return false;
        std::swap(A[size_t(pv)], A[size_t(c)]);
        const int iv = inv(A[size_t(c)][size_t(c)]);
        for (auto& x : A[size_t(c)]) x = mul(x, iv);
        for (int i = 0; i < M; i++) {
            if (i == c || !A[size_t(i)][size_t(c)]) continue;
            const int f = A[size_t(i)][size_t(c)];
            for (int k = c; k <= M; k++) A[size_t(i)][size_t(k)] ^= mul(f, A[size_t(c)][size_t(k)]);
        }
    }
    std::vector<int> w = r;
    for (int k = 0; k < M; k++) w[size_t(pos[size_t(k)])] ^= mul(A[size_t(k)][size_t(M)], pw(-long(fcr) * (n - 1 - pos[size_t(k)])));
    if (synd(w, S)) return false;
    r = w;
    return true;
}
// Toolkit checksum_16 over the 31-byte message of an RS8 frame (0 = good).
unsigned checksum16(const std::vector<int>& m) {
    unsigned s = 0;
    for (int i = 0; i < 28; i += 2) s += unsigned(m[size_t(i)] | (m[size_t(i + 1)] << 8));
    s += unsigned(m[28]);
    s += unsigned(m[29] | (m[30] << 8));
    s = (s & 0xffff) + (s >> 16);
    return s ^ 0xffff;
}
// RS8 of a 39-byte data slot: true when it decodes; msg gets the 31 corrected bytes, repaired says a sent byte changed.
bool rs8Fix(const std::vector<uint8_t>& pf, std::vector<int>& msg, bool& repaired) {
    static const Gf g = makeGf(8, 0x11d);
    if (pf.size() < 39) return false;
    std::vector<int> r(pf.begin(), pf.begin() + 39);
    r.insert(r.end(), 8, 0);
    if (!rsCorrect(g, r, 16, 0, 8)) return false;
    repaired = false;
    for (int i = 0; i < 39; i++) if (r[size_t(i)] != pf[size_t(i)]) repaired = true;
    msg.assign(r.begin(), r.begin() + 31);
    return true;
}
bool rs6Fix(const Bits& d, size_t off, std::vector<int>& msg, bool& repaired) {
    static const Gf g = makeGf(6, 0x43);
    if (d.size() < off + 312) return false;
    std::vector<int> r, o;
    for (int i = 0; i < 52; i++) r.push_back(int(rd(d, off + 6 * size_t(i), 6)));
    o = r;
    if (!rsCorrect(g, r, 10, 54, 0)) return false;
    repaired = r != o;
    msg.assign(r.begin(), r.begin() + 42);
    return true;
}
std::string hexInts(const std::vector<int>& v, size_t from, size_t to) {
    std::vector<uint8_t> b;
    for (size_t i = from; i < to && i < v.size(); i++) b.push_back(uint8_t(v[i]));
    return hexOf(b);
}

// ---- IAQ: uplink acquisition request, BPSK ----
uint32_t iaqCrc(int flags, int byte1) {
    uint32_t c = 0;
    for (int v : {flags & 15, byte1 & 255}) {
        c ^= uint32_t(v) << 8;
        for (int i = 0; i < 8; i++) c = (c & 0x8000) ? ((c << 1) ^ 0x15101) : (c << 1);
        c &= 0xffff;
    }
    return c >> 2;
}
void decodeAq(const Bits& d, IridiumFrame& f) {
    f.type = IridiumType::Unknown; f.typeName = "IAQ"; f.ok = false;
    std::vector<int> sym;
    for (size_t i = 0; i + 1 < d.size(); i += 2) {
        const int v = d[i] * 2 + d[i + 1];
        sym.push_back(v == 0 ? 0 : v == 3 ? 1 : -1);
    }
    if (sym.size() < 26) return;
    for (int i = 0; i < 12; i++) if (sym[size_t(i)] < 0) return;   // not BPSK
    int flags = 0, byte1 = 0, rid = 0;
    for (int i = 0; i < 4; i++) flags = flags * 2 + sym[size_t(i)];
    for (int i = 4; i < 12; i++) byte1 = byte1 * 2 + sym[size_t(i)];
    for (int i : {4, 6, 8, 10, 5, 7, 9, 11}) rid = rid * 2 + sym[size_t(i)];
    bool bpsk = true;
    uint32_t crc = 0;
    for (size_t i = 12; i < sym.size(); i++) { if (sym[i] < 0) bpsk = false; crc = crc * 2 + uint32_t(sym[i] > 0); }
    f.type = IridiumType::IAQ;
    f.aqFlags = flags; f.aqRid = rid;
    f.crcOk = bpsk && sym.size() == 26 && crc == iaqCrc(flags, byte1);
    f.ok = f.crcOk;
}

// ---- link control word: what it means ----
void lcwMeaning(IridiumFrame& f, int l2, uint32_t l3) {
    auto g = [&](int a, int b) { return int((l3 >> (21 - b)) & ((1u << (b - a)) - 1)); };
    const int ft = (l2 >> 4) & 3, code = l2 & 15;
    if (ft == 0) {
        if (code == 6) f.lcwName = "geoloc";
        else if (code == 15) f.lcwName = "silent";
        else if (code == 12) { f.lcwName = "maint"; f.lcwLqi = g(19, 21); f.lcwPower = g(16, 19); }
        else if (code == 0) { f.lcwName = "sync"; f.lcwSyncCorr = true; f.lcwDtoa = g(3, 13); f.lcwDfoa = g(13, 21); }
        else if (code == 3) { f.lcwName = "maint"; f.lcwLqi = g(1, 3); f.lcwPower = g(3, 6); f.lcwSyncCorr = true; f.lcwDtoa = g(6, 13); f.lcwDfoa = g(13, 20); }
        else if (code == 1) { f.lcwName = "switch"; f.lcwSyncCorr = true; f.lcwDtoa = g(3, 13); f.lcwDfoa = g(13, 21); }
        else f.lcwName = "reserved";
    } else if (ft == 1) {
        f.lcwName = code == 1 ? "acchl" : "reserved";
    } else if (ft == 2) {
        if (code == 12) f.lcwName = "handoff_cand";
        else if (code == 15) f.lcwName = "silent";
        else if (code == 3) {
            f.lcwName = "handoff_resp";
            f.hoSecondary = g(2, 3) != 0; f.hoDenied = g(3, 4) != 0;
            f.hoSlot = 1 + g(6, 8); f.hoSbUp = g(8, 13); f.hoSbDown = g(13, 18); f.hoAccess = 1 + g(18, 21);
        } else f.lcwName = "reserved";
    } else f.lcwName = "reserved";
}

void decodeIda(const Bits& d, IridiumFrame& f) {
    f.type = IridiumType::IDA; f.typeName = "IDA";
    size_t off = 46;
    if (d.size() < off + 312) return;
    std::vector<Bits> desc;
    for (int g = 0; g < 2; g++) {
        Bits o, e;
        deInt2(d.data() + off + 124 * g, 124, o, e);
        Bits all(o);
        all.insert(all.end(), e.begin(), e.end());
        Bits b[4];
        for (int k = 0; k < 4; k++) b[k].assign(all.begin() + 31 * k, all.begin() + 31 * (k + 1));
        desc.push_back(b[3]); desc.push_back(b[1]); desc.push_back(b[2]); desc.push_back(b[0]);
    }
    {
        Bits o, e;
        deInt2(d.data() + off + 248, 64, o, e);
        desc.emplace_back(e.begin() + 1, e.end());
        desc.emplace_back(o.begin() + 1, o.end());
    }
    Bits bs;
    for (const Bits& b : desc) {
        uint32_t cw = rd(b, 0, 31);
        int e = bch3545().repair(cw, 31);
        if (e < 0) break;
        f.corrected += e;
        wr(bs, cw >> 11, 20);
    }
    if (bs.size() < 200) return;   // toolkit: not enough data
    int len = int(rd(bs, 11, 5));
    f.idaCont = bs[3];
    f.idaCtr = int(rd(bs, 5, 3));
    f.idaLen = len;
    bool zeros = rd(bs, 17, 3) == 0 && rd(bs, 196, 4) == 0;
    std::vector<uint8_t> da;
    for (int k = 0; k < 20; k++) da.push_back(uint8_t(rd(bs, 20 + 8 * k, 8)));
    if (len > 0) {
        std::vector<uint8_t> cs;
        Bits t(bs.begin(), bs.begin() + 20);
        for (int i = 0; i < 12; i++) t.push_back(0);
        t.insert(t.end(), bs.begin() + 20, bs.begin() + 196);
        for (size_t k = 0; k + 8 <= t.size(); k += 8) cs.push_back(uint8_t(rd(t, k, 8)));
        f.crcOk = crc16ccitt(cs) == 0;
    }
    f.hex = hexOf(da, size_t(std::min(len, 20)));
    f.ok = zeros && f.crcOk;
    if (len == 0 && zeros) {   // "empty" frame: read the 8-slot table it carries (IridiumIdleSlot)
        std::vector<IridiumIdleSlot> sl;
        bool table = true;
        for (int k = 0; k < 8 && table; k++) {
            const uint32_t u = rd(bs, size_t(20 + 20 * k), 20);
            const int a = int((u >> 9) & 127), mark = int((u >> 8) & 1), b = int((u >> 4) & 15), zero = int((u >> 3) & 1), c = int(u & 7);
            if (int((u >> 16) & 7) != k) table = false;
            else if (u >> 19) { if (mark != 1 || zero != 0) table = false; else sl.push_back({ k, a, b, c }); }
            else if (a != 127 || mark != 0 || b != 0 || c != 0 || zero != 0) table = false;
        }
        if (table && !sl.empty()) { f.idaIdle = true; f.idleSlots = std::move(sl); f.hex = hexOf(da); }
    }
}

void decodeLw(const Bits& d, IridiumFrame& f) {
    Lcw l = readLcw(d);
    f.lcwFt = l.ft;
    f.lcw2 = int(l.l2); f.lcw3 = int64_t(l.l3);
    f.corrected = l.err < 0 ? 0 : l.err;
    f.ok = l.ok;
    lcwMeaning(f, f.lcw2, uint32_t(f.lcw3));
    bool full = d.size() >= 46 + 312;
    switch (l.ft) {
    case 0: case 1: {
        if (!full) { f.type = IridiumType::Unknown; f.typeName = "U" + std::to_string(l.ft); f.ok = false; return; }
        auto pr = payloadBytes(d, 46, 39, true);
        bool crc = crc24ip(pr) == 0;
        if (crc) {   // IP data frame (also when it came in the voice slot type, the toolkit's VDA)
            f.type = IridiumType::IIP; f.typeName = "IIP"; f.crcOk = true;
            f.hex = hexOf(pr, 35);
            f.ok = true;
        } else if (l.ft == 0) {
            // toolkit order of tests: CRC24 (above), RS6, RS8, zero-sum; whatever is left is taken as vocoder data
            f.type = IridiumType::Voice; f.typeName = "VOC"; f.vtype = "VOC";
            if (rs6Ok(d, 46)) { f.typeName = f.vtype = "VO6"; }
            else if (rs8Ok(payloadBytes(d, 46, 39, false))) { f.typeName = f.vtype = "VOD"; }
            else {
                const auto pf = payloadBytes(d, 46, 39, false);
                unsigned sum = 0;
                for (uint8_t x : pf) sum += x;
                if (pf[35] == 0 && pf[36] == 0 && pf[37] == 0 && (sum & 255) == 0) f.typeName = f.vtype = "VOZ";
            }
        } else {
            const auto pf = payloadBytes(d, 46, 39, false);
            std::vector<int> msg;
            bool rep = false;
            if (rs8Fix(pf, msg, rep)) {   // toolkit IridiumIPMessage: RS8, then the checksum tells IIR from IIQ
                f.rsState = rep ? 2 : 1;
                f.ok = true;
                if (checksum16(msg) == 0) { f.type = IridiumType::IIR; f.typeName = "IIR"; f.hex = hexInts(msg, 0, 29); }
                else {
                    f.type = IridiumType::IIQ; f.typeName = "IIQ";
                    const int v = msg[0] | (msg[1] << 8);
                    f.iiqFlags = v & 7; f.iiqCounter = v >> 3;
                    f.hex = hexInts(msg, 2, 31);
                }
            } else {
                f.type = IridiumType::IIU; f.typeName = "IIU";
                f.hex = hexOf(pf);
            }
        }
        break;
    }
    case 2:
        f.ok = false;
        decodeIda(d, f);
        f.lcwFt = 2;
        break;
    case 3: {
        f.type = IridiumType::Unknown; f.typeName = "U3";
        if (!full) break;
        std::vector<int> msg;
        bool rep = false;
        if (rs8Fix(payloadBytes(d, 46, 39, false), msg, rep)) {
            f.type = IridiumType::I38; f.typeName = "I38"; f.rsState = rep ? 2 : 1; f.ok = l.ok;
            f.hex = hexInts(msg, 0, 31);
        } else if (rs6Fix(d, 46, msg, rep)) {
            f.type = IridiumType::I36; f.typeName = "I36"; f.rsState = rep ? 2 : 1; f.ok = l.ok;
            Bits bits;
            for (int x : msg) wr(bits, uint32_t(x), 6);
            while (bits.size() % 8) bits.push_back(0);
            std::vector<uint8_t> by;
            for (size_t k = 0; k < bits.size(); k += 8) by.push_back(uint8_t(rd(bits, k, 8)));
            f.hex = hexOf(by);
        } else {
            f.hex = hexOf(payloadBytes(d, 46, 39, false));
        }
        break;
    }
    case 7: {
        f.type = IridiumType::ISY; f.typeName = "ISY";
        size_t n = d.size() - 46, errs = 0;
        for (size_t i = 0; i < n; i++) errs += (d[46 + i] != ((i & 1) ? 0 : 1));
        int sym = int((1 + errs) / 2);
        f.corrected = sym;
        f.ok = l.ok && sym == 0 && n >= 2;
        break;
    }
    default:
        f.type = IridiumType::Unknown; f.typeName = "U" + std::to_string(l.ft);
        if (full) f.hex = hexOf(payloadBytes(d, 46, 39, false));
        break;
    }
}


// ---- 4.1: soft repair of the 32-bit BCH blocks ----
// The positions in d of the 32-bit blocks of a ring alert, broadcast or pager frame (the same de-interleaving as decodeRa / decodeBc / decodeMs,
// done on the bit numbers), with the trailing fill blocks dropped as those decoders drop them.
std::vector<std::vector<int>> blockPositions(const Bits& d, Kind k) {
    std::vector<int> idx(d.size());
    for (size_t i = 0; i < d.size(); i++) idx[i] = (int)i;
    std::vector<std::vector<int>> blk;
    size_t p0 = 0;
    if (k == Kind::RA) {
        if (d.size() < 96) return {};
        blk.resize(3);
        deInt3(idx.data(), 96, blk[0], blk[1], blk[2]);
        p0 = 96;
    } else if (k == Kind::BC) p0 = 6;
    else if (k == Kind::MS) p0 = 32;
    else return {};
    for (size_t p = p0; p + 64 <= d.size() && (k != Kind::BC || p < 262); p += 64) {
        std::vector<int> o, e;
        deInt2(idx.data() + p, 64, o, e);
        blk.push_back(o); blk.push_back(e);
    }
    auto bitsOf = [&](const std::vector<int>& ps) { Bits b; for (int q : ps) b.push_back(d[(size_t)q]); return b; };
    if (k != Kind::BC) {
        const size_t keep = k == Kind::RA ? 5 : 3;
        while (blk.size() >= keep && isFill(bitsOf(blk[blk.size() - 2]), bitsOf(blk.back()))) { blk.pop_back(); blk.pop_back(); }
    }
    return blk;
}

// Chase search over one failing block: the 5 least reliable of its 32 bits are tried in every combination, each through the algebraic decoder
// (2 errors and the parity bit); the candidate with the smallest sum of reliabilities over the bits it changes wins, and only if every bit it
// changes is among the 7 least reliable of the block (a random word is always near some codeword; a weak frame's errors are in its weak bits).
bool chaseBlock(Bits& d, const std::vector<float>& rel, const std::vector<int>& ps, const Bch& bch, int& changed) {
    int ord[32];
    for (int i = 0; i < 32; i++) ord[i] = i;
    std::sort(ord, ord + 32, [&](int a, int b) { return rel[(size_t)ps[(size_t)a]] < rel[(size_t)ps[(size_t)b]]; });
    bool weak[32] = {};
    for (int i = 0; i < 7; i++) weak[ord[i]] = true;
    uint32_t orig = 0;
    for (int i = 0; i < 32; i++) orig = (orig << 1) | (d[(size_t)ps[(size_t)i]] & 1u);
    float bestW = 1e30f;
    uint32_t best = 0;
    bool found = false;
    for (uint32_t t = 0; t < 32; t++) {
        uint32_t w = orig;
        for (int j = 0; j < 5; j++) if ((t >> j) & 1) w ^= 1u << (31 - ord[j]);
        uint32_t cw = w >> 1;
        if (block32(cw, (int)(w & 1), bch) < 0) continue;
        const uint32_t full = (cw << 1) | (uint32_t)(popc(cw) & 1);
        const uint32_t diff = full ^ orig;
        bool ok = true;
        float W = 0;
        for (int i = 0; i < 32 && ok; i++) if ((diff >> (31 - i)) & 1) { if (!weak[i]) ok = false; else W += rel[(size_t)ps[(size_t)i]]; }
        if (ok && W < bestW) { bestW = W; best = full; found = true; }
    }
    if (!found) return false;
    for (int i = 0; i < 32; i++) {
        const uint8_t v = (uint8_t)((best >> (31 - i)) & 1);
        if (v != (d[(size_t)ps[(size_t)i]] & 1)) changed++;
        d[(size_t)ps[(size_t)i]] = v;
    }
    return true;
}

// Repairs d for frame kind k when all its blocks but one decode as they are, and at least 3 do. Returns
// the number of bits changed, -1 when nothing was repaired.
int softRepair(Bits& d, const std::vector<float>& rel, Kind k) {
    const auto blk = blockPositions(d, k);
    if (blk.size() < 3) return -1;
    const Bch& bch = k == Kind::MS ? bch1897() : bch1207();
    std::vector<size_t> bad;
    for (size_t i = 0; i < blk.size(); i++) {
        uint32_t w = 0;
        for (int q : blk[i]) w = (w << 1) | (d[(size_t)q] & 1u);
        uint32_t cw = w >> 1;
        if (block32(cw, (int)(w & 1), bch) < 0) bad.push_back(i);
    }
    const size_t maxBad = 1;   // (2 failing blocks doubled the frames found in random bits: 12 against 6 in 20000)
    if (bad.empty() || bad.size() > maxBad || blk.size() - bad.size() < 3) return -1;
    int changed = 0;
    for (size_t i : bad) if (!chaseBlock(d, rel, blk[i], bch, changed)) return -1;
    return changed;
}

IridiumFrame decodeHard(const IridiumBurstBits& b, Kind& kOut);
} // namespace

// ================= public: decoder =================
IridiumFrame decodeIridiumBurst(const IridiumBurstBits& b) {
    Kind k = Kind::None;
    IridiumFrame f = decodeHard(b, k);
    if (f.ok || !b.downlink || b.rel.size() != b.bits.size() || b.bits.size() < 96) return f;
    if (k != Kind::None && k != Kind::RA && k != Kind::BC && k != Kind::MS) return f;
    // the reliabilities in the decoder's own order (both bits of each symbol swapped, as swapPairs does)
    std::vector<float> rel(b.rel.begin(), b.rel.end() - (b.rel.size() & 1));
    for (size_t i = 0; i + 1 < rel.size(); i += 2) std::swap(rel[i], rel[i + 1]);
    const Bits d0 = swapPairs(b.bits);
    const Kind order[3] = {Kind::RA, Kind::BC, Kind::MS};
    for (Kind t : order) {
        if (k != Kind::None && t != k) continue;
        if (t == Kind::MS && bitDiff(d0, 0, kHdrMsg()) != 0) continue;   // the pager header is not protected: it must be exact
        Bits d = d0;
        const int ch = softRepair(d, rel, t);
        if (ch < 0) continue;
        IridiumFrame g;
        g.uplink = false;
        if (t == Kind::RA) decodeRa(d, g, true);
        else if (t == Kind::BC) decodeBc(d, g, b.refUnixTime, true);
        else { decodeMs(d, g); if (g.type == IridiumType::IMS) g.corrected += bitDiff(d0, 0, kHdrMsg()); }
        if (g.ok) { g.corrected += ch; return g; }
    }
    return f;
}

namespace {
IridiumFrame decodeHard(const IridiumBurstBits& b, Kind& kOut) {
    IridiumFrame f;
    f.uplink = !b.downlink;
    Bits d = swapPairs(b.bits);
    if (d.size() < 64 && !(f.uplink && d.size() >= 52)) { f.typeName = "short"; return f; }   // (an acquisition request is 52 bits)
    int ec = 0;
    Kind k = classify(d, f.uplink, ec);
    kOut = k;
    switch (k) {
    case Kind::MS: decodeMs(d, f); if (f.type == IridiumType::IMS) f.corrected += ec; break;
    case Kind::TL:
        f.type = IridiumType::ITL; f.typeName = "ITL";
        f.ok = d.size() >= 96 + 768; f.corrected = ec;
        break;
    case Kind::BC: decodeBc(d, f, b.refUnixTime, ec > 0); break;
    case Kind::LW: decodeLw(d, f); break;
    case Kind::RA: decodeRa(d, f, ec > 0); break;
    case Kind::AQ: decodeAq(d, f); break;
    case Kind::None:
        f.typeName = "unknown";
        // full-length bursts on the pager channels without the pager header (IridiumFrame::pagerData)
        if (b.downlink && d.size() >= 860 && b.freqHz >= 1626.39e6 && b.freqHz <= 1626.50e6 && bitDiff(d, 0, kHdrMsg()) >= 8) {   // (not a pager frame with a damaged header)
            f.pagerData = true; f.typeName = "IPD";
            std::vector<uint8_t> by;
            for (size_t i = 0; i + 8 <= d.size(); i += 8) by.push_back(uint8_t(rd(d, i, 8)));
            f.hex = hexOf(by);
        }
        break;
    }
    return f;
}
} // namespace

// ================= public: assembler =================
struct IridiumMsgAssembler::State {
    struct Msg {
        int ric = 0, seq = 0, fmt = 5, csum = -1;
        double time = 0;
        std::vector<std::string> parts;
        std::vector<bool> have;
        bool sent = false;
    };
    std::map<std::string, Msg> buf;
};
IridiumMsgAssembler::IridiumMsgAssembler() : s_(std::make_unique<State>()) {}
IridiumMsgAssembler::~IridiumMsgAssembler() = default;
void IridiumMsgAssembler::reset() { s_->buf.clear(); }

namespace {
std::string joinMsg(const IridiumMsgAssembler*, int fmt, const std::vector<std::string>& parts, const std::vector<bool>& have, bool& all) {
    std::string t;
    all = true;
    for (size_t i = 0; i < parts.size(); i++) {
        if (have[i]) t += parts[i];
        else { all = false; t += "[missing]"; }
    }
    if (fmt == 5) while (!t.empty() && t.back() == 3) t.pop_back();
    else while (!t.empty() && t.back() == 'c') t.pop_back();
    return t;
}
}

static const char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

bool iridiumDecodeBurstText(const std::string& text, std::vector<uint8_t>& bytes) {
    bytes.clear();
    std::vector<int> q;
    size_t pad = 0;
    for (char c : text) {
        if (c == '*') c = '/';
        else if (c == '-') c = '=';
        if (c == '=') { pad++; continue; }
        if (pad) return false;   // data after the padding
        const char* p = c ? strchr(kB64, c) : nullptr;
        if (!p) return false;
        q.push_back(int(p - kB64));
    }
    if (pad > 2 || (q.size() + pad) % 4 != 0 || q.size() % 4 == 1) return false;
    if (pad != (4 - q.size() % 4) % 4) return false;
    for (size_t i = 0; i < q.size(); i += 4) {
        const size_t n = std::min<size_t>(4, q.size() - i);
        uint32_t v = 0;
        for (size_t k = 0; k < 4; k++) v = (v << 6) | (k < n ? uint32_t(q[i + k]) : 0u);
        for (size_t k = 0; k + 1 < n; k++) bytes.push_back(uint8_t(v >> (16 - 8 * k)));
    }
    if (bytes.size() < 3 || crc::crc16Xmodem(bytes.data(), bytes.size()) != 0) { bytes.clear(); return false; }
    return true;
}

std::string iridiumBuildBurstText(const std::vector<uint8_t>& payload) {
    std::vector<uint8_t> d = payload;
    const uint16_t c = crc::crc16Xmodem(d.data(), d.size());
    d.push_back(uint8_t(c >> 8)); d.push_back(uint8_t(c));
    std::string o;
    for (size_t i = 0; i < d.size(); i += 3) {
        const size_t n = std::min<size_t>(3, d.size() - i);
        uint32_t v = 0;
        for (size_t k = 0; k < 3; k++) v = (v << 8) | (k < n ? d[i + k] : 0u);
        for (size_t k = 0; k < 4; k++) o += k <= n ? kB64[(v >> (18 - 6 * k)) & 63] : '=';
    }
    for (auto& ch : o) { if (ch == '/') ch = '*'; else if (ch == '=') ch = '-'; }
    return o;
}

std::vector<IridiumPagerMessage> IridiumMsgAssembler::expire(double timeSec) {
    std::vector<IridiumPagerMessage> out;
    for (auto it = s_->buf.begin(); it != s_->buf.end();) {
        auto& m = it->second;
        if (m.time + 2000 <= timeSec) {
            if (!m.sent) {
                bool all;
                IridiumPagerMessage p;
                p.ric = m.ric; p.seq = m.seq; p.timeSec = m.time; p.complete = false; p.fmt = m.fmt;
                p.text = printable(joinMsg(this, m.fmt, m.parts, m.have, all));
                out.push_back(p);
            }
            it = s_->buf.erase(it);
        } else ++it;
    }
    return out;
}

std::vector<IridiumPagerMessage> IridiumMsgAssembler::feed(const IridiumFrame& f, double timeSec) {
    std::vector<IridiumPagerMessage> out = expire(timeSec);
    if (f.type != IridiumType::MSG || !f.ok || (f.msgFmt != 5 && f.msgFmt != 3) || f.blocks < 1 || f.block < 0 || f.block >= f.blocks) return out;
    char key[64];
    snprintf(key, sizeof key, "%07d %04d %d", f.ric, f.msgSeq, f.msgFmt);
    auto it = s_->buf.find(key);
    if (it != s_->buf.end() && it->second.csum != f.msgChecksum) {
        double tdiff = timeSec - it->second.time;
        if (tdiff > 600 || size_t(f.block) >= it->second.parts.size()) { s_->buf.erase(it); it = s_->buf.end(); }
    }
    if (it == s_->buf.end()) {
        State::Msg m;
        m.ric = f.ric; m.seq = f.msgSeq; m.fmt = f.msgFmt; m.csum = f.msgChecksum; m.time = timeSec;
        m.parts.assign(size_t(f.blocks), std::string());
        m.have.assign(size_t(f.blocks), false);
        it = s_->buf.emplace(key, m).first;
    }
    auto& m = it->second;
    if (size_t(f.block) < m.parts.size()) { m.parts[size_t(f.block)] = f.msgRaw; m.have[size_t(f.block)] = true; }
    bool all;
    std::string text = joinMsg(this, m.fmt, m.parts, m.have, all);
    if (all && !m.sent) {
        bool good;
        if (m.fmt == 5) good = msgChecksum7(text) == m.csum;
        else { good = !text.empty(); for (char c : text) if (c < '0' || c > '9') good = false; }
        if (good) {
            m.sent = true;
            IridiumPagerMessage p;
            p.ric = m.ric; p.seq = m.seq; p.timeSec = timeSec; p.complete = true; p.fmt = m.fmt;
            p.text = printable(text);
            if (m.fmt == 5 && iridiumDecodeBurstText(text, p.burstBytes)) p.burst = true;
            out.push_back(p);
        }
    }
    return out;
}

// ================= public: time and symbol helpers =================
double iridiumTimeFromLbfc(uint32_t lbfc, double ref) {
    if (ref <= 0) ref = nowUnix();
    double best = 0, bd = 1e30;
    for (int i = 2; i >= 0; i--) {
        double t = kEra[i] + lbfc * 0.09;
        if (std::fabs(t - ref) < bd) { bd = std::fabs(t - ref); best = t; }
    }
    return best;
}
uint32_t iridiumLbfcFromTime(double t) {
    double era = t >= kEraStart3 ? kEra[2] : t >= kEraStart2 ? kEra[1] : kEra[0];
    return uint32_t(uint64_t(std::llround((t - era) / 0.09)) & 0xffffffffu);
}
void iridiumStepsToBits(const std::vector<uint8_t>& steps, std::vector<uint8_t>& bits) {
    static const uint8_t code[4] = { 0, 2, 3, 1 };
    bits.clear();
    for (uint8_t s : steps) { uint8_t c = code[s & 3]; bits.push_back((c >> 1) & 1); bits.push_back(c & 1); }
}
void iridiumBitsToSteps(const std::vector<uint8_t>& bits, std::vector<uint8_t>& steps) {
    static const uint8_t inv[4] = { 0, 3, 1, 2 };   // code -> step
    steps.clear();
    for (size_t i = 0; i + 1 < bits.size(); i += 2) steps.push_back(inv[((bits[i] & 1) << 1) | (bits[i + 1] & 1)]);
}
const std::vector<uint8_t>& iridiumUniqueWordBits(bool downlink) {
    static const Bits dl = fromStr("001100000011000011110011"), ul = fromStr("110011000011110011111100");
    return downlink ? dl : ul;
}

// ================= public: builders =================
namespace {

Bits encLcw(int ft, uint32_t l2, uint32_t l3) {
    Bits seq;
    wr(seq, bch29().encode(uint32_t(ft) & 7), 7);
    wr(seq, bch465().encode(l2 & 63) >> 1, 13);   // the last bit of the 14-bit word is not sent
    wr(seq, bch41().encode(l3 & 0x1fffff), 26);
    return lcwInt(seq);
}
// 42 data bits -> a 64-bit group (two code words, interleaved)
Bits group64(const Bits& d42, size_t off, const Bch& b) {
    Bits o, e, g;
    putBlock32(o, rd(d42, off, 21), b);
    putBlock32(e, rd(d42, off + 21, 21), b);
    inInt2(o, e, g);
    return g;
}
Bits fillGroup() {
    Bits a = kFillA(), b = kFillB(), g;
    inInt2(a, b, g);
    return g;
}
}

std::vector<uint8_t> iridiumBuildLcwFrame(int ft, int lcw2, int lcw3, const std::vector<uint8_t>& payload312) {
    Bits d = encLcw(ft, uint32_t(lcw2), uint32_t(lcw3));
    Bits p = payload312;
    p.resize(312, 0);
    d.insert(d.end(), p.begin(), p.end());
    return swapPairs(d);
}

std::vector<uint8_t> iridiumBuildIsy() {
    Bits p;
    for (int i = 0; i < 156; i++) { p.push_back(1); p.push_back(0); }
    // lcw2/lcw3 as in the real frame of iridium-toolkit's tests/test_parser.py
    return iridiumBuildLcwFrame(7, 0x11, 0x0e0, p);
}

std::vector<uint8_t> iridiumBuildVoiceLike(uint32_t seed) {
    std::mt19937 g(seed ? seed : 1u);
    Bits p(312);
    for (auto& x : p) x = g() & 1;
    return iridiumBuildLcwFrame(0, int(g() & 63), int(g() & 0x1fffff), p);
}

std::vector<uint8_t> iridiumBuildIda(const std::vector<uint8_t>& payload, int ctr, bool cont) {
    return iridiumBuildIdaRaw(payload, int(std::min<size_t>(payload.size(), 20)), ctr, cont);
}

std::vector<uint8_t> iridiumBuildIdaRaw(const std::vector<uint8_t>& payload, int len, int ctr, bool cont) {
    len = std::clamp(len, 0, 20);
    Bits bs;
    wr(bs, 0, 3); bs.push_back(cont); bs.push_back(0); wr(bs, uint32_t(ctr) & 7, 3); wr(bs, 0, 3);
    wr(bs, uint32_t(len), 5); wr(bs, 0, 1); wr(bs, 0, 3);
    for (int k = 0; k < 20; k++) wr(bs, k < (int)payload.size() ? payload[size_t(k)] : 0, 8);
    Bits t(bs.begin(), bs.begin() + 20);
    for (int i = 0; i < 12; i++) t.push_back(0);
    t.insert(t.end(), bs.begin() + 20, bs.end());
    std::vector<uint8_t> cs;
    for (size_t k = 0; k + 8 <= t.size(); k += 8) cs.push_back(uint8_t(rd(t, k, 8)));
    wr(bs, crc16ccitt(cs), 16);
    wr(bs, 0, 4);
    Bits cw[10];
    for (int k = 0; k < 10; k++) { cw[k].clear(); wr(cw[k], bch3545().encode(rd(bs, size_t(20 * k), 20)), 31); }
    Bits payload312;
    for (int g = 0; g < 2; g++) {
        Bits odd(cw[4 * g + 3]), even(cw[4 * g + 2]), out;
        odd.insert(odd.end(), cw[4 * g + 1].begin(), cw[4 * g + 1].end());
        even.insert(even.end(), cw[4 * g].begin(), cw[4 * g].end());
        inInt2(odd, even, out);
        payload312.insert(payload312.end(), out.begin(), out.end());
    }
    Bits odd(1, 0), even(1, 0), out;
    odd.insert(odd.end(), cw[9].begin(), cw[9].end());
    even.insert(even.end(), cw[8].begin(), cw[8].end());
    inInt2(odd, even, out);
    payload312.insert(payload312.end(), out.begin(), out.end());
    return iridiumBuildLcwFrame(2, 0x03, 0, payload312);   // LCW: maintenance word 3, all fields zero
}

std::vector<uint8_t> iridiumBuildIraRaw(int satId, int beamId, int x, int y, int z, int interval, int ts, int eip, int bcSubband,
                                        const std::vector<IridiumPage>& pages) {
    Bits b;
    wr(b, uint32_t(satId) & 127, 7);
    wr(b, uint32_t(beamId) & 63, 6);
    wr(b, uint32_t(x) & 0xfff, 12); wr(b, uint32_t(y) & 0xfff, 12); wr(b, uint32_t(z) & 0xfff, 12);
    wr(b, uint32_t(interval) & 127, 7);
    b.push_back(ts & 1); b.push_back(eip & 1);
    wr(b, uint32_t(bcSubband) & 31, 5);
    size_t np = std::min<size_t>(pages.size(), 12);
    for (size_t i = 0; i < np; i++) {
        wr(b, pages[i].tmsi, 32); wr(b, 0, 2); wr(b, uint32_t(pages[i].mscId) & 31, 5); wr(b, 0, 3);
    }
    size_t groups = np;
    if (np < 12) { wr(b, 0xffffffffu, 32); wr(b, 0x3ff, 10); groups++; }
    Bits d;
    Bits blk[3];
    for (int i = 0; i < 3; i++) putBlock32(blk[i], rd(b, size_t(21 * i), 21), bch1207());
    inInt3(blk[0], blk[1], blk[2], d);
    for (size_t g = 0; g < groups; g++) {
        Bits gr = group64(b, 63 + 42 * g, bch1207());
        d.insert(d.end(), gr.begin(), gr.end());
    }
    for (size_t g = groups; g < 12; g++) {
        Bits gr = fillGroup();
        d.insert(d.end(), gr.begin(), gr.end());
    }
    return swapPairs(d);
}

std::vector<uint8_t> iridiumBuildIra(int satId, int beamId, double lat, double lon, double altKm, const std::vector<uint32_t>& tmsis) {
    double r = (altKm + 6378 - 23) / 4, la = lat * M_PI / 180, lo = lon * M_PI / 180;
    auto q = [](double v) { return int(std::lround(std::max(-2047.0, std::min(2047.0, v)))); };
    std::vector<IridiumPage> pages;
    for (uint32_t t : tmsis) { IridiumPage p; p.tmsi = t; pages.push_back(p); }
    return iridiumBuildIraRaw(satId, beamId, q(r * std::cos(la) * std::cos(lo)), q(r * std::cos(la) * std::sin(lo)), q(r * std::sin(la)),
                              48, 1, 0, 7, pages);
}

std::vector<uint8_t> iridiumBuildIbcFull(int satId, int beamId, int slot, int svBlocking, uint32_t acqClasses, int acqSubband, int acqChannels,
                                         int info, double unixTime, int maxPwr, const std::vector<IridiumAssignment>& as) {
    Bits b;
    wr(b, uint32_t(satId) & 127, 7); wr(b, uint32_t(beamId) & 63, 6);
    wr(b, 0, 1); wr(b, uint32_t(slot) & 1, 1); wr(b, uint32_t(svBlocking) & 1, 1);
    wr(b, acqClasses & 0xffff, 16); wr(b, uint32_t(acqSubband) & 31, 5); wr(b, uint32_t(acqChannels) & 7, 3); wr(b, 0, 2);
    wr(b, uint32_t(info), 6);
    if (info == 0) { wr(b, 0, 30); wr(b, uint32_t(maxPwr) & 63, 6); }
    else { wr(b, 0, 4); wr(b, iridiumLbfcFromTime(unixTime), 32); }
    for (int i = 0; i < 2; i++) {
        if (size_t(i) < as.size() && !as[size_t(i)].empty && as[size_t(i)].type == 0) {
            const IridiumAssignment& a = as[size_t(i)];
            wr(b, 0, 3); wr(b, uint32_t(a.randomId) & 255, 8); wr(b, uint32_t(a.timeslot - 1) & 3, 2);
            wr(b, uint32_t(a.ulSubband) & 31, 5); wr(b, uint32_t(a.dlSubband) & 31, 5); wr(b, uint32_t(a.access - 1) & 7, 3);
            wr(b, uint32_t(a.dtoa) & 255, 8); wr(b, uint32_t(a.dfoa) & 63, 6); wr(b, 0, 2);
        } else { wr(b, 7, 3); wr(b, 0, 16); wr(b, 0, 16); wr(b, 0, 7); }
    }
    Bits d;
    wr(d, 0, 6);
    for (int g = 0; g < 4; g++) {
        Bits gr = group64(b, size_t(42 * g), bch1207());
        d.insert(d.end(), gr.begin(), gr.end());
    }
    return swapPairs(d);
}

std::vector<uint8_t> iridiumBuildIaq(int flags, int randomId) {
    int sym[26] = {};
    for (int i = 0; i < 4; i++) sym[i] = (flags >> (3 - i)) & 1;
    // the random id is sent as symbols 4,6,8,10 (high nibble) then 5,7,9,11 (low nibble); byte1 is symbols 4..11 in order
    const int order[8] = {4, 6, 8, 10, 5, 7, 9, 11};
    int byte1 = 0;
    for (int i = 0; i < 8; i++) sym[order[i]] = (randomId >> (7 - i)) & 1;
    for (int i = 4; i < 12; i++) byte1 = byte1 * 2 + sym[i];
    const uint32_t crc = iaqCrc(flags, byte1);
    for (int i = 0; i < 14; i++) sym[12 + i] = (crc >> (13 - i)) & 1;
    Bits d;
    for (int i = 0; i < 26; i++) { d.push_back(uint8_t(sym[i])); d.push_back(uint8_t(sym[i])); }
    return d;
}

std::vector<uint8_t> iridiumRs8Encode(const std::vector<uint8_t>& msg31) {
    static const Gf g = makeGf(8, 0x11d);
    std::vector<int> m(msg31.begin(), msg31.end());
    m.resize(31, 0);
    const std::vector<int> par = rsParity(g, m, 16, 0);
    std::vector<uint8_t> out(m.begin(), m.end());
    for (int i = 0; i < 8; i++) out.push_back(uint8_t(par[size_t(i)]));
    return out;
}
std::vector<uint8_t> iridiumRs6Encode(const std::vector<uint8_t>& sym42) {
    static const Gf g = makeGf(6, 0x43);
    std::vector<int> m(sym42.begin(), sym42.end());
    m.resize(42, 0);
    for (int& x : m) x &= 63;
    const std::vector<int> par = rsParity(g, m, 10, 54);
    Bits bits;
    for (int x : m) wr(bits, uint32_t(x), 6);
    for (int x : par) wr(bits, uint32_t(x), 6);
    return bits;
}
std::vector<uint8_t> iridiumRs8Seal(std::vector<uint8_t> m) {
    m.resize(31, 0);
    for (uint32_t w = 0; w < 65536; w++) {
        m[29] = uint8_t(w & 255); m[30] = uint8_t(w >> 8);
        if (checksum16(std::vector<int>(m.begin(), m.end())) == 0) break;
    }
    return m;
}

std::vector<uint8_t> iridiumBuildIbc(int satId, int beamId, double unixTime) {
    Bits b;
    wr(b, uint32_t(satId) & 127, 7); wr(b, uint32_t(beamId) & 63, 6);
    wr(b, 0, 1); wr(b, 0, 1); wr(b, 0, 1);       // unknown, slot, blocking
    wr(b, 0xffff, 16);                           // acquisition classes
    wr(b, 22, 5); wr(b, 2, 3); wr(b, 0, 2);      // acquisition sub-band and channels, unknown
    wr(b, 1, 6); wr(b, 0, 4); wr(b, iridiumLbfcFromTime(unixTime), 32);   // type 1: Iridium time
    for (int i = 0; i < 2; i++) { wr(b, 7, 3); wr(b, 0, 16); wr(b, 0, 16); wr(b, 0, 7); }   // empty assignments
    Bits d;
    wr(d, 0, 6);   // header: type 0, its BCH is zero
    for (int g = 0; g < 4; g++) {
        Bits gr = group64(b, size_t(42 * g), bch1207());
        d.insert(d.end(), gr.begin(), gr.end());
    }
    return swapPairs(d);
}

namespace {
// R: the 20-bit data blocks of the message; wraps them into header, trailer, code words and interleaving. sumRule: put the 10-bit
// packet checksum (ASCII messages) into R[37..46].
std::vector<uint8_t> wrapMsg(Bits r, int ric, int seq, int part, bool sumRule) {
    size_t nd = r.size() / 20;
    if (sumRule) {
        uint32_t sum = 0;
        for (size_t i = 1; i < nd; i++) {
            Bits bl(1, 0);
            bl.insert(bl.end(), r.begin() + 20 * i, r.begin() + 20 * (i + 1));
            size_t k = i - 1;   // the sum rule of msg_checksum, over the blocks after the first
            if (k != 1) sum += rd(bl, 0, 8);
            sum += rd(bl, 8, 8);
            if (k != 0) sum += rd(bl, 16, 5);
        }
        uint32_t cv = (1023 - sum % 1024) % 1024;
        for (int i = 0; i < 10; i++) r[37 + i] = (cv >> i) & 1;   // first bit sent is the lowest
    }
    size_t total = 1 + nd + 1;
    size_t trailers = (total & 1) ? 2 : 1;   // an even number of 21-bit blocks: pairs of 42
    total = 1 + nd + trailers;
    Bits blocks;
    wr(blocks, 0, 1); wr(blocks, 0, 4);
    wr(blocks, uint32_t(1 + (seq + part) % 14), 4);
    wr(blocks, uint32_t((ric ^ seq) % 48), 6);
    wr(blocks, uint32_t(total / 2) & 15, 4);
    wr(blocks, 0, 2);
    for (size_t i = 0; i < nd; i++) {
        blocks.push_back(0);
        blocks.insert(blocks.end(), r.begin() + 20 * i, r.begin() + 20 * (i + 1));
    }
    for (size_t t = 0; t < trailers; t++) for (int i = 0; i < 21; i++) blocks.push_back(1);
    Bits d = kHdrMsg();
    for (size_t g = 0; g * 42 < blocks.size(); g++) {
        Bits gr = group64(blocks, 42 * g, bch1897());
        d.insert(d.end(), gr.begin(), gr.end());
    }
    return swapPairs(d);
}
Bits msgHead(int ric, int seq, int fmt) {
    Bits r;
    uint32_t rr = uint32_t(ric) & 0x3fffff;
    for (int i = 0; i < 22; i++) r.push_back((rr >> i) & 1);   // reversed
    wr(r, uint32_t(fmt), 5);
    wr(r, uint32_t(seq) & 63, 6);
    wr(r, 0, 4);
    wr(r, 0, 6);   // checksum bits, filled in later
    return r;
}
std::vector<uint8_t> buildMsgBits(int ric, int seq, int part, int parts, const std::string& text, int csum7) {
    Bits r = msgHead(ric, seq, 5);
    wr(r, 0, 4);
    if (parts > 1) {
        r.push_back(1); wr(r, 2, 4); wr(r, uint32_t(part) & 3, 2); wr(r, uint32_t(parts - 1) & 3, 2);
    } else r.push_back(0);
    r.push_back(0);
    wr(r, uint32_t(csum7) & 127, 7);
    for (unsigned char c : text) wr(r, c & 127, 7);
    size_t pad = (20 - r.size() % 20) % 20;
    for (size_t i = 0; i < pad / 7; i++) wr(r, 3, 7);      // ETX fills whole characters
    for (size_t i = 0; i < pad % 7; i++) r.push_back(1);
    return wrapMsg(r, ric, seq, part, true);
}
}

std::vector<uint8_t> iridiumBuildMsgBcd(int ric, int seq, const std::string& digits) {
    Bits r = msgHead(ric, seq, 3);
    r.push_back(0);
    for (char c : digits) wr(r, c >= '0' && c <= '9' ? uint32_t(c - '0') : 0u, 4);
    size_t pad = (20 - r.size() % 20) % 20;
    for (size_t i = 0; i < pad / 4; i++) wr(r, 0xc, 4);
    for (size_t i = 0; i < pad % 4; i++) r.push_back(1);
    return wrapMsg(r, ric, seq, 0, false);
}

std::vector<uint8_t> iridiumBuildMsg(int ric, int seq, int block, int blocks, const std::string& textPart) {
    return buildMsgBits(ric, seq, block, blocks, textPart, msgChecksum7(textPart));
}

std::vector<std::vector<uint8_t>> iridiumBuildMsgParts(int ric, int seq, const std::string& text0) {
    std::string text = text0.substr(0, 177);
    for (auto& c : text) if (c < 0 || c > 126) c = '?';
    int cs = msgChecksum7(text);
    std::vector<std::vector<uint8_t>> out;
    if (text.size() <= 60) {
        out.push_back(buildMsgBits(ric, seq, 0, 1, text, cs));
        return out;
    }
    // Parts that are not the last must fill their blocks without ETX padding (the toolkit joins the parts as they are): 59 characters do.
    size_t n = (text.size() + 58) / 59;
    for (size_t i = 0; i < n; i++) out.push_back(buildMsgBits(ric, seq, int(i), int(n), text.substr(i * 59, 59), cs));
    return out;
}

} // namespace dect2

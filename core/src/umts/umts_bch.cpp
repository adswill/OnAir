// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/umts/umts_bch.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

namespace dect2 {
namespace umts {

namespace {
const int kP2[30] = {0, 20, 10, 5, 15, 25, 3, 13, 23, 8, 18, 28, 1, 11, 21, 6, 16, 26, 4, 14, 24, 19, 9, 29, 12, 2, 7, 22, 27, 17};
void crc16(const uint8_t* b, int n, uint8_t* parity) {     // gCRC16 = D16 + D12 + D5 + 1; p1 is the highest
    unsigned r = 0;
    for (int i = 0; i < n; i++) { const unsigned fb = ((r >> 15) & 1) ^ b[i]; r = (r << 1) & 0xFFFF; if (fb) r ^= 0x1021; }
    for (int i = 0; i < 16; i++) parity[i] = (r >> i) & 1;   // transmitted in reversed order (the lowest parity first): TS 25.212 4.2.1.2
}
inline void enc(unsigned& s, int b, int out[2]) {
    const unsigned r = ((s << 1) | (unsigned)b) & 0x1FF;
    out[0] = __builtin_parity(r & 0x171); out[1] = __builtin_parity(r & 0x1EB);   // G0 = 561 octal, G1 = 753 octal (bit 8 of the mask = newest input is the MSB in the octal form)
    s = r & 0xFF;
}
unsigned revBits(unsigned m) { unsigned r = 0; for (int i = 0; i < 9; i++) if (m & (1u << i)) r |= 1u << (8 - i); return r; }
void encodeBits(const uint8_t* in, int n, uint8_t* out) {
    static const unsigned g0 = revBits(0561), g1 = revBits(0753);
    unsigned s = 0;
    for (int i = 0; i < n; i++) {
        const unsigned r = ((s << 1) | in[i]) & 0x1FF;
        out[2 * i] = (uint8_t)__builtin_parity(r & g0); out[2 * i + 1] = (uint8_t)__builtin_parity(r & g1);
        s = r & 0xFF;
    }
}
// second interleaver of a frame of 270 bits: written row by row into 30 columns, columns permuted, read column by column
void interleave2(const uint8_t* in, uint8_t* out) { int p = 0; for (int c = 0; c < 30; c++) for (int r = 0; r < 9; r++) out[p++] = in[r * 30 + kP2[c]]; }
void deinterleave2(const float* in, float* out) { int p = 0; for (int c = 0; c < 30; c++) for (int r = 0; r < 9; r++) out[r * 30 + kP2[c]] = in[p++]; }
}  // namespace

std::vector<uint8_t> bchEncode(const uint8_t* tb) {
    uint8_t a[kBchInfo + 16 + 8] = {};
    memcpy(a, tb, kBchInfo);
    uint8_t par[16]; crc16(tb, kBchInfo, par);
    for (int i = 0; i < 16; i++) a[kBchInfo + i] = par[15 - i];
    uint8_t c[540]; encodeBits(a, kBchBits, c);
    // first interleaver (2 columns) and frame segmentation: odd/even coded bits go to frame 0 / 1
    uint8_t f0[270], f1[270], g0[270], g1[270];
    for (int i = 0; i < 270; i++) { f0[i] = c[2 * i]; f1[i] = c[2 * i + 1]; }
    interleave2(f0, g0); interleave2(f1, g1);
    std::vector<uint8_t> o(g0, g0 + 270); o.insert(o.end(), g1, g1 + 270);
    return o;
}

bool bchDecode(const float* soft, uint8_t* tb) {
    float f0[270], f1[270];
    deinterleave2(soft, f0); deinterleave2(soft + 270, f1);
    static const unsigned g0 = revBits(0561), g1 = revBits(0753);
    const int nSt = 256;
    std::vector<float> m(nSt, -1e9f), nw(nSt);
    m[0] = 0;
    std::vector<uint8_t> dec((size_t)nSt * 270);
    for (int i = 0; i < 270; i++) {
        std::fill(nw.begin(), nw.end(), -1e9f);
        const float y0 = f0[i], y1 = f1[i];
        for (int s = 0; s < nSt; s++) {
            if (m[s] < -1e8f) continue;
            for (int b = 0; b < 2; b++) {
                const unsigned r = (((unsigned)s << 1) | (unsigned)b) & 0x1FF;
                const int o0 = __builtin_parity(r & g0), o1 = __builtin_parity(r & g1);
                const float v = m[s] + (o0 ? -y0 : y0) + (o1 ? -y1 : y1);
                const int ns = r & 0xFF;
                if (v > nw[ns]) { nw[ns] = v; dec[(size_t)i * nSt + ns] = (uint8_t)s; }
            }
        }
        m.swap(nw);
    }
    int s = 0; std::vector<uint8_t> bits(270);
    for (int i = 269; i >= 0; i--) { bits[i] = s & 1; s = dec[(size_t)i * nSt + s]; }
    memcpy(tb, bits.data(), kBchInfo);
    uint8_t par[16]; crc16(tb, kBchInfo, par);
    for (int i = 0; i < 16; i++) if (bits[kBchInfo + i] != par[15 - i]) return false;
    return true;
}

struct BchParser::Rd { const uint8_t* p; int pos, n; bool shortRead = false; int get(int k) { if (pos + k > n) shortRead = true; int v = 0; for (int i = 0; i < k && pos < n; i++) v = v << 1 | p[pos++]; return v; } };
namespace {
struct PutB { std::vector<uint8_t>& v; void put(uint32_t x, int n) { for (int i = n - 1; i >= 0; i--) v.push_back((x >> i) & 1); } };
struct GetB { const uint8_t* p; int pos, n; bool shortRead = false; int get(int k) { if (pos + k > n) shortRead = true; int v = 0; for (int i = 0; i < k && pos < n; i++) v = v << 1 | p[pos++]; return v; } };
std::vector<uint8_t> completeBlock(int type, const std::vector<uint8_t>& sibBits, int sfnPrime) {
    std::vector<uint8_t> v; v.reserve(246); PutB b{v};
    b.put((uint32_t)(sfnPrime & 2047), 11); b.put(9, 4);   // the payload CHOICE: completeSIB is alternative 9
    b.put((uint32_t)type, 5);
    for (uint8_t x : sibBits) v.push_back(x);
    v.resize(246, 0);
    return v;
}
}  // namespace

std::vector<uint8_t> bchMakeMib(int mcc, int mnc, int mncDigits, int valueTag, int sfnPrime) {
    std::vector<uint8_t> v; PutB b{v};
    b.put(0, 1);                                 // no extension
    b.put((uint32_t)(valueTag - 1), 3);
    b.put(0, 2);                                 // plmn-Type: gsm-MAP
    b.put((uint32_t)(mcc / 100) % 10, 4); b.put((uint32_t)(mcc / 10) % 10, 4); b.put((uint32_t)mcc % 10, 4);
    b.put((uint32_t)(mncDigits - 2), 1);
    if (mncDigits == 3) b.put((uint32_t)(mnc / 100) % 10, 4);
    b.put((uint32_t)(mnc / 10) % 10, 4); b.put((uint32_t)mnc % 10, 4);
    return completeBlock(0, v, sfnPrime);
}
std::vector<uint8_t> bchMakeSib3(uint32_t cell, int sfnPrime) {
    std::vector<uint8_t> v; PutB b{v};
    b.put(0, 1);                                 // sib4indicator: SysInfoType3 has no extension marker, this is its first bit
    b.put(cell >> 16, 12); b.put(cell & 0xFFFF, 16);   // cellIdentity BIT STRING (SIZE(28)), most significant bit first
    return completeBlock(3, v, sfnPrime);
}

void BchParser::sib(int type, const std::vector<uint8_t>& bits) {
    Rd g{bits.data(), 0, (int)bits.size()};
    if (type == 0) {
        g.get(1); g.get(3);                                // the extension flag, mib-ValueTag
        const int plmn = g.get(2);
        if (plmn == 0 || plmn == 2) {
            int mcc = g.get(4) * 100; mcc += g.get(4) * 10; mcc += g.get(4);
            const int digits = g.get(1) + 2;
            int mnc = 0; for (int i = 0; i < digits; i++) mnc = mnc * 10 + g.get(4);
            info_.mcc = mcc; info_.mnc = mnc; info_.mncDigits = digits; info_.haveMib = true;
        }
    } else if (type == 3) {
        // SysInfoType3 (3GPP TS 25.331, SysInfoType3 ASN.1): no extension marker, so the first bit is sib4indicator, then cellIdentity BIT STRING (SIZE(28))
        g.get(1);                                          // sib4indicator
        const uint32_t hi = (uint32_t)g.get(12), lo = (uint32_t)g.get(16);
        info_.cellIdentity = hi << 16 | lo; info_.haveSib3 = true;
        sib3Extras(g);
    } else if (type == kSib5) { sib5(g);
    } else if (type == kSib7) { sib7(g);
    } else if (type == kSib11) { sib11(g);
    } else if (type == kSib18) { sib18(g);
    } else if (type == kSib19) { sib19(g);
    } else if (type == 1) {
        // SysInfoType1 (3GPP TS 25.331, SysInfoType1 ASN.1), unaligned PER: no extension marker, so the first three bits are the presence flags of its three OPTIONAL fields
        g.get(3);
        auto octets = [&](std::vector<uint8_t>* out) { const int n = g.get(3) + 1; for (int i = 0; i < n; i++) { const int b = g.get(8); if (out) out->push_back((uint8_t)b); } };   // OCTET STRING (SIZE(1..8)): 3-bit length, then the octets
        std::vector<uint8_t> common; octets(&common);      // cn-CommonGSM-MAP-NAS-SysInfo: the LAC is its first two octets (TS 24.008 10.5.1.12.1)
        const int nd = g.get(2) + 1;                       // cn-DomainSysInfoList, SIZE(1..maxCNdomains), maxCNdomains = 4 (TS 25.331 constant list)
        std::vector<CnDomain> doms;
        for (int i = 0; i < nd && !g.shortRead; i++) {
            CnDomain d;
            d.ps = g.get(1) == 1;                          // CN-DomainIdentity ENUMERATED { cs-domain, ps-domain }
            if (g.get(1) == 0) octets(&d.nas);             // cn-Type CHOICE, index 0 = gsm-MAP: NAS-SystemInformationGSM-MAP
            else {                                         // index 1 = ansi-41: ANSI-41-NAS-Parameter BIT STRING (SIZE(1..2048)); bits skipped
                d.ansi41 = true;
                const int nb = g.get(11) + 1;              // 11-bit length of a range of 2048 values
                for (int k = 0; k < nb && !g.shortRead; k++) g.get(1);
            }
            d.drxCoeff = g.get(2) + 6;                     // CN-DRX-CycleLengthCoefficient INTEGER (6..9)
            doms.push_back(d);
        }
        if (!g.shortRead && !doms.empty()) {
            info_.cnDomains = doms; info_.haveSib1 = true;
            if (common.size() >= 2) info_.lac = common[0] << 8 | common[1];
            for (const auto& d : doms) {
                if (d.ansi41 || d.nas.empty()) continue;
                if (!d.ps) info_.t3212DeciHours = d.nas[0];      // CS domain specific NAS system info: T3212 in units of 6 minutes, 0 = no periodic update
                else info_.rac = d.nas[0];                       // PS domain specific NAS system info: the routing area code
            }
        }
    }
}


// ---- SIB layouts read here (unaligned PER, TS 25.331). Optional-field presence bits come first in each SEQUENCE. Where an optional IE sits in the way and its length cannot
// be told without decoding it fully (mappingInfo, rat-List, hcs, PRACH and S-CCPCH entries, measurement quantities), that SIB stops there: what was read before is kept.
void BchParser::sib3Extras(Rd& g) {
    // CellSelectReselectInfoSIB-3-4: preamble (mappingInfo, hcs-ServingCellInformation); quality-measure CHOICE; q-Hyst-l-S; modeSpecificInfo CHOICE fdd: preamble
    // (s-Intrasearch, s-Intersearch, s-SearchHCS, rat-List), q-QualMin, q-RxlevMin; t-Reselection-S; maxAllowedUL-TX-Power; then CellAccessRestriction
    const int mapping = g.get(1), hcs = g.get(1);
    if (mapping || hcs) return;
    g.get(1); g.get(5);
    if (g.get(1) != 0) return;                          // tdd
    const int sIntra = g.get(1), sInter = g.get(1), sHcs = g.get(1), rat = g.get(1);
    if (sHcs || rat) return;
    if (sIntra) g.get(5);
    if (sInter) g.get(5);
    const int qq = g.get(5), qr = g.get(6);
    if (g.shortRead || qq > 24 || qr > 45) return;
    info_.qQualMinDb = qq - 24; info_.qRxLevMinDbm = 2 * (qr - 58); info_.haveCellSel = true;
    g.get(5); g.get(7);                                 // t-Reselection-S, maxAllowedUL-TX-Power
    if (g.get(1)) return;                               // accessClassBarredList present: not skipped
    bool barred = false;
    if (g.get(1) == 0) { barred = true; if (g.get(1)) return; g.get(3); }   // barred: preamble (intraFreqCellReOffset), t-Barred
    const int res = g.get(1); g.get(1);                 // cellReservedForOperatorUse (0 = reserved), cellReservationExtension
    if (g.shortRead) return;
    info_.cellBarred = barred; info_.cellReserved = res == 0; info_.haveCellAccess = true;
}
void BchParser::sib5(Rd& g) {
    g.get(1);                                           // sib6indicator
    const int pich = g.get(4);                          // pich-PowerOffset -10 .. 5 dB
    if (g.get(1) != 0) return;                          // modeSpecificInfo: tdd
    const int aich = g.get(5);                          // aich-PowerOffset -22 .. 5 dB
    int nPrach = -1, nScc = -1;
    if (g.get(1)) nPrach = g.get(4) + 1;                // prach-SystemInformationList: entries not skipped, so nothing after it is read
    else if (g.get(1)) nScc = g.get(4) + 1;             // sCCPCH-SystemInformationList: the count only
    if (g.shortRead || aich > 27) return;
    info_.pichPowerOffsetDb = pich - 10; info_.aichPowerOffsetDb = aich - 22; info_.nPrach = nPrach; info_.nSccpch = nScc; info_.haveSib5 = true;
}
void BchParser::sib7(Rd& g) {
    g.get(1);                                           // expirationTimeFactor present
    if (g.get(1) != 0) return;                          // tdd
    const int v = g.get(6);                             // ul-Interference -110 .. -70 dBm
    if (g.shortRead || v > 40) return;
    info_.ulInterferenceDbm = v - 110; info_.haveSib7 = true;
}
void BchParser::sib11(Rd& g) {
    if (g.get(2) != 0) return;                          // fach-MeasurementOccasionInfo, extension: not skipped
    g.get(1);                                           // sib12indicator
    const int pIntra = g.get(1), pInter = g.get(1), pRat = g.get(1); g.get(2);   // intra, inter, interRAT, ue-internal, traffic-volume presence
    if (g.get(1) != 0) return;                          // use-of-HCS: hcs-used is not skipped
    g.get(1);                                           // cellSelectQualityMeasure
    std::vector<Neighbour> out;
    bool more = true;
    auto cellList = [&](auto entry) {                   // removed list (not skipped) / new list, SIZE(1..32)
        const int rem = g.get(1), nw = g.get(1);
        if (rem) { more = false; return; }
        if (!nw) return;
        const int cnt = g.get(5) + 1;
        for (int i = 0; i < cnt && more; i++) { Neighbour nb; if (entry(nb) && !g.shortRead) out.push_back(nb); else { more = false; } }
    };
    if (pIntra && more) {
        const int pre = g.get(6);                       // id, cellInfoList, measQuantity, rachQuantity, maxReported, reportingInfo
        if (pre & 0x20) g.get(5);
        if (pre & 0x10) cellList([&](Neighbour& nb) {
            const int pe = g.get(4);                    // intraFreqCellID, cellIndividualOffset, referenceTimeDifferenceToCell, primaryCPICH-TX-Power
            if (pe & 3) return false;
            if (pe & 8) g.get(5);
            g.get(1);                                   // readSFN-Indicator
            if (g.get(1) != 0) return false;
            nb.kind = Neighbour::Intra; nb.psc = g.get(9);
            if (pe & 4) g.get(6);
            return nb.psc <= 511;
        });
        if (pre & 0x0F) more = false;
    }
    if (pInter && more) {
        const int pre = g.get(3);                       // id, cellInfoList, others
        if (pre & 4) g.get(5);
        if (pre & 2) cellList([&](Neighbour& nb) {
            if (g.get(1)) return false;                 // uarfcn-UL present
            nb.kind = Neighbour::Inter; nb.uarfcn = g.get(14); nb.psc = g.get(9);
            return nb.psc <= 511;
        });
        if (pre & 1) more = false;
    }
    if (pRat && more) {
        const int pre = g.get(3);
        if (pre & 4) g.get(5);
        if (pre & 2) cellList([&](Neighbour& nb) {
            if (g.get(2) != 0) return false;            // rat: gsm
            if (g.get(1)) return false;                 // cellIndividualOffset
            nb.kind = Neighbour::Gsm; nb.dcs1900 = g.get(1) == 1; nb.arfcn = g.get(10); nb.ncc = g.get(3); nb.bcc = g.get(3);
            return true;
        });
    }
    if (g.shortRead && out.empty()) return;
    info_.neighbours = out; info_.haveSib11 = true;
}
void BchParser::sib18(Rd& g) {
    const int pi = g.get(1), pc = g.get(1);
    auto list = [&](std::vector<PlmnId>& v) {
        const int cnt = g.get(3) + 1;
        for (int i = 0; i < cnt && !g.shortRead; i++) { PlmnId p; const int hasMcc = g.get(1); if (hasMcc) { p.mcc = g.get(4) * 100; p.mcc += g.get(4) * 10; p.mcc += g.get(4); } p.mncDigits = g.get(1) + 2; p.mnc = 0; for (int k = 0; k < p.mncDigits; k++) p.mnc = p.mnc * 10 + g.get(4); if (!g.shortRead) v.push_back(p); }
    };
    std::vector<PlmnId> a, b;
    if (pi) list(a);
    if (pc && !g.shortRead) list(b);
    if (!pi && !pc) return;
    info_.idlePlmns = a; info_.connectedPlmns = b; info_.haveSib18 = true;
}
void BchParser::sib19(Rd& g) {
    const int utraList = g.get(1), pe = g.get(1);       // utran-FrequencyList (not skipped), eutra-FrequencyAndPriorityInfoList
    g.get(1);                                           // UTRA-ServingCellInformation preamble: s-PrioritySearch2
    const int prio = g.get(4); g.get(8);
    std::vector<EutraFreq> v;
    if (!utraList && pe) {
        const int cnt = g.get(3) + 1;
        for (int i = 0; i < cnt && !g.shortRead; i++) {
            EutraFreq f; f.earfcn = g.get(16); if (g.get(1)) f.bandwidthIx = g.get(3);
            f.priority = g.get(4); f.qRxLevMinDbm = 2 * (g.get(5) - 35); f.threshHigh = g.get(5); f.threshLow = g.get(5);
            if (!g.shortRead) v.push_back(f);
        }
    }
    if (prio > 8) return;
    info_.utraPriority = prio; info_.eutra = v; info_.haveSib19 = true;
}

namespace {
std::vector<std::vector<uint8_t>> segments(int type, const std::vector<uint8_t>& sib, int sfn) {
    std::vector<std::vector<uint8_t>> o;
    if (sib.size() <= 226) { o.push_back(completeBlock(type, sib, sfn)); return o; }
    const int n = ((int)sib.size() + 221) / 222;
    for (int i = 0; i < n; i++) {
        std::vector<uint8_t> v; PutB b{v};
        b.put((uint32_t)(sfn & 2047), 11);
        b.put(i == 0 ? 1 : (i == n - 1 ? 10 : 2), 4);
        b.put((uint32_t)type, 5);
        b.put((uint32_t)(i == 0 ? n - 1 : i - 1), 4);
        for (int k = i * 222; k < (i + 1) * 222; k++) v.push_back(k < (int)sib.size() ? sib[(size_t)k] : 0);
        o.push_back(v);
    }
    return o;
}
void putPlmn(PutB& b, const PlmnId& p) {
    b.put(p.mcc >= 0 ? 1 : 0, 1);
    if (p.mcc >= 0) { b.put((uint32_t)(p.mcc / 100) % 10, 4); b.put((uint32_t)(p.mcc / 10) % 10, 4); b.put((uint32_t)p.mcc % 10, 4); }
    b.put((uint32_t)(p.mncDigits - 2), 1);
    if (p.mncDigits == 3) b.put((uint32_t)(p.mnc / 100) % 10, 4);
    b.put((uint32_t)(p.mnc / 10) % 10, 4); b.put((uint32_t)p.mnc % 10, 4);
}
}  // namespace

std::vector<uint8_t> bchMakeSib1(int lac, int t3212, int rac, int sfn) {
    std::vector<uint8_t> v; PutB b{v};
    b.put(0, 3);
    b.put(1, 3); b.put((uint32_t)lac >> 8 & 255, 8); b.put((uint32_t)lac & 255, 8);   // common NAS: LAC
    b.put(1, 2);
    b.put(0, 1); b.put(0, 1); b.put(0, 3); b.put((uint32_t)t3212 & 255, 8); b.put(1, 2);   // CS: T3212
    b.put(1, 1); b.put(0, 1); b.put(0, 3); b.put((uint32_t)rac & 255, 8); b.put(1, 2);     // PS: RAC
    return completeBlock(1, v, sfn);
}
std::vector<uint8_t> bchMakeSib3Full(uint32_t cell, bool barred, bool reserved, int qQual, int qRx, int sfn) {
    std::vector<uint8_t> v; PutB b{v};
    b.put(0, 1); b.put(cell >> 16, 12); b.put(cell & 0xFFFF, 16);
    b.put(0, 2); b.put(0, 1); b.put(4, 5); b.put(0, 1); b.put(0, 4);
    b.put((uint32_t)(qQual + 24), 5); b.put((uint32_t)(qRx / 2 + 58), 6);
    b.put(1, 5); b.put(60, 7);
    b.put(0, 1);
    if (barred) { b.put(0, 1); b.put(0, 1); b.put(2, 3); } else b.put(1, 1);
    b.put(reserved ? 0 : 1, 1); b.put(1, 1);
    return completeBlock(3, v, sfn);
}
std::vector<uint8_t> bchMakeSib5(int pich, int aich, int nPrach, int nScc, int sfn) {
    std::vector<uint8_t> v; PutB b{v};
    b.put(0, 1); b.put((uint32_t)(pich + 10), 4); b.put(0, 1); b.put((uint32_t)(aich + 22), 5);
    if (nPrach > 0) { b.put(1, 1); b.put((uint32_t)(nPrach - 1), 4); }
    else { b.put(0, 1); b.put(nScc > 0 ? 1 : 0, 1); if (nScc > 0) b.put((uint32_t)(nScc - 1), 4); }
    return completeBlock(5, v, sfn);
}
std::vector<uint8_t> bchMakeSib7(int ul, int sfn) {
    std::vector<uint8_t> v; PutB b{v};
    b.put(0, 1); b.put(0, 1); b.put((uint32_t)(ul + 110), 6);
    return completeBlock(7, v, sfn);
}
std::vector<std::vector<uint8_t>> bchMakeSib11(const std::vector<Neighbour>& n, int sfn) {
    std::vector<uint8_t> v; PutB b{v};
    std::vector<Neighbour> a, e, r;
    for (const auto& x : n) (x.kind == Neighbour::Intra ? a : x.kind == Neighbour::Inter ? e : r).push_back(x);
    b.put(0, 2); b.put(0, 1);
    b.put(!a.empty(), 1); b.put(!e.empty(), 1); b.put(!r.empty(), 1); b.put(0, 2);
    b.put(0, 1); b.put(0, 1);
    if (!a.empty()) {
        b.put(0x10, 6); b.put(0, 1); b.put(1, 1); b.put((uint32_t)a.size() - 1, 5);
        for (const auto& x : a) { b.put(0, 4); b.put(0, 1); b.put(0, 1); b.put((uint32_t)x.psc, 9); }
    }
    if (!e.empty()) {
        b.put(2, 3); b.put(0, 1); b.put(1, 1); b.put((uint32_t)e.size() - 1, 5);
        for (const auto& x : e) { b.put(0, 1); b.put((uint32_t)x.uarfcn, 14); b.put((uint32_t)x.psc, 9); }
    }
    if (!r.empty()) {
        b.put(2, 3); b.put(0, 1); b.put(1, 1); b.put((uint32_t)r.size() - 1, 5);
        for (const auto& x : r) { b.put(0, 2); b.put(0, 1); b.put(x.dcs1900, 1); b.put((uint32_t)x.arfcn, 10); b.put((uint32_t)x.ncc, 3); b.put((uint32_t)x.bcc, 3); }
    }
    return segments(kSib11, v, sfn);
}
std::vector<std::vector<uint8_t>> bchMakeSib18(const std::vector<PlmnId>& idle, const std::vector<PlmnId>& conn, int sfn) {
    std::vector<uint8_t> v; PutB b{v};
    b.put(!idle.empty(), 1); b.put(!conn.empty(), 1);
    for (const auto* l : {&idle, &conn}) if (!l->empty()) { b.put((uint32_t)l->size() - 1, 3); for (const auto& p : *l) putPlmn(b, p); }
    return segments(kSib18, v, sfn);
}
std::vector<std::vector<uint8_t>> bchMakeSib19(int prio, const std::vector<EutraFreq>& f, int sfn) {
    std::vector<uint8_t> v; PutB b{v};
    b.put(0, 1); b.put(!f.empty(), 1); b.put(0, 1); b.put((uint32_t)prio, 4); b.put(0, 8);
    if (!f.empty()) {
        b.put((uint32_t)f.size() - 1, 3);
        for (const auto& x : f) { b.put((uint32_t)x.earfcn, 16); b.put(x.bandwidthIx >= 0, 1); if (x.bandwidthIx >= 0) b.put((uint32_t)x.bandwidthIx, 3); b.put((uint32_t)x.priority, 4); b.put((uint32_t)(x.qRxLevMinDbm / 2 + 35), 5); b.put((uint32_t)x.threshHigh, 5); b.put((uint32_t)x.threshLow, 5); }
    }
    return segments(kSib19, v, sfn);
}

namespace {
std::string plmnText(const PlmnId& p) { char b[24]; if (p.mcc < 0) snprintf(b, sizeof b, "same country, MNC %0*d", p.mncDigits, p.mnc); else snprintf(b, sizeof b, "%03d-%0*d", p.mcc, p.mncDigits, p.mnc); return b; }
}
std::string bchDetailsText(const BchInfo& b) {
    std::string s; char t[160];
    auto line = [&](const char* x) { if (!s.empty()) s += "\n"; s += x; };
    if (b.lac >= 0) { snprintf(t, sizeof t, "Location area code %d%s", b.lac, b.rac >= 0 ? (std::string(", routing area code ") + std::to_string(b.rac)).c_str() : ""); line(t); }
    if (b.t3212DeciHours >= 0) { if (b.t3212DeciHours == 0) line("Phones do not report in periodically"); else { snprintf(t, sizeof t, "Phones report in every %d minutes", b.t3212DeciHours * 6); line(t); } }
    if (b.haveCellAccess) line(b.cellBarred ? "Cell is barred: phones may not use it" : b.cellReserved ? "Cell is reserved for the operator" : "Cell is open to all phones");
    if (b.haveCellSel) { snprintf(t, sizeof t, "Phones need at least %d dBm and %d dB quality to camp here", b.qRxLevMinDbm, b.qQualMinDb); line(t); }
    if (b.haveSib5) {
        snprintf(t, sizeof t, "Paging indicator %+d dB, acquisition indicator %+d dB%s%s", b.pichPowerOffsetDb, b.aichPowerOffsetDb, b.nPrach > 0 ? ", random access channels: " : b.nSccpch > 0 ? ", common downlink channels: " : "", b.nPrach > 0 ? std::to_string(b.nPrach).c_str() : b.nSccpch > 0 ? std::to_string(b.nSccpch).c_str() : "");
        line(t);
    }
    if (b.haveSib7) { snprintf(t, sizeof t, "Uplink interference %d dBm", b.ulInterferenceDbm); line(t); }
    if (b.haveSib18) {
        std::string x; for (const auto& p : b.idlePlmns) { if (!x.empty()) x += ", "; x += plmnText(p); }
        if (!x.empty()) line(("Neighbour operators (idle): " + x).c_str());
        x.clear(); for (const auto& p : b.connectedPlmns) { if (!x.empty()) x += ", "; x += plmnText(p); }
        if (!x.empty()) line(("Neighbour operators (in call): " + x).c_str());
    }
    if (b.haveSib19) {
        snprintf(t, sizeof t, "3G cell priority %d", b.utraPriority); line(t);
        for (const auto& f : b.eutra) { snprintf(t, sizeof t, "4G channel %d, priority %d, needs %d dBm", f.earfcn, f.priority, f.qRxLevMinDbm); line(t); }
    }
    return s;
}
std::string bchNeighboursText(const BchInfo& b) {
    std::string s; char t[96];
    for (const auto& n : b.neighbours) {
        if (n.kind == Neighbour::Intra) snprintf(t, sizeof t, "3G same channel, code %d", n.psc);
        else if (n.kind == Neighbour::Inter) snprintf(t, sizeof t, "3G other channel %d, code %d", n.uarfcn, n.psc);
        else snprintf(t, sizeof t, "2G channel %d (%s), BSIC %d%d", n.arfcn, n.dcs1900 ? "1900" : "1800", n.ncc, n.bcc);
        if (!s.empty()) s += "\n";
        s += t;
    }
    return s;
}

std::string cnDomainsText(const std::vector<CnDomain>& v) {
    std::string s;
    for (const auto& d : v) {
        if (!s.empty()) s += "; ";
        s += d.ps ? "PS" : "CS";
        s += " DRX " + std::to_string(d.drxCoeff);
        if (d.ansi41) { s += ", ANSI-41"; continue; }
        s += ", NAS ";
        for (uint8_t b : d.nas) { char h[3]; snprintf(h, sizeof h, "%02x", b); s += h; }
    }
    return s;
}

void BchParser::feed(const uint8_t* tb) {
    GetB g{tb, 0, 246};
    info_.sfnPrime = g.get(11) * 2;
    const int ch = g.get(4);
    auto rest = [&](int bits) { std::vector<uint8_t> v; for (int i = 0; i < bits && g.pos < g.n; i++) v.push_back(tb[g.pos++]); return v; };
    auto firstSeg = [&](int bits) { const int t = g.get(5), c = g.get(4) + 1; seg_[t] = rest(bits); segNext_[t] = 1; segCount_[t] = c; };
    auto nextSeg = [&](int bits, bool last) { const int t = g.get(5), ix = g.get(4) + 1; auto d = rest(bits); if (segNext_.count(t) && ix == segNext_[t]) { auto& v = seg_[t]; v.insert(v.end(), d.begin(), d.end()); segNext_[t]++; if (last || segNext_[t] >= segCount_[t]) { sib(t, v); segNext_.erase(t); seg_.erase(t); } } };
    auto shortLen = [&]() { return g.get(8) + 1; };
    auto completeList = [&]() { const int cnt = g.get(4) + 1; for (int i = 0; i < cnt && g.pos < g.n; i++) { const int t = g.get(5); const int len = shortLen(); sib(t, rest(len)); } };
    auto lastShort = [&]() { const int t = g.get(5), ix = g.get(4) + 1; const int len = shortLen(); auto d = rest(len); if (segNext_.count(t) && ix == segNext_[t]) { auto& v = seg_[t]; v.insert(v.end(), d.begin(), d.end()); sib(t, v); segNext_.erase(t); seg_.erase(t); } };
    auto firstShort = [&]() { const int t = g.get(5), c = g.get(4) + 1; const int len = shortLen(); seg_[t] = rest(len); segNext_[t] = 1; segCount_[t] = c; };
    switch (ch) {
    case 1: firstSeg(222); break;
    case 2: nextSeg(222, false); break;
    case 3: lastShort(); break;
    case 4: lastShort(); firstShort(); break;
    case 5: lastShort(); completeList(); break;
    case 6: lastShort(); completeList(); firstShort(); break;
    case 7: completeList(); break;
    case 8: completeList(); firstShort(); break;
    case 9: { const int t = g.get(5); sib(t, rest(226)); } break;
    case 10: nextSeg(222, true); break;
    default: break;
    }
}

}  // namespace umts
}  // namespace dect2

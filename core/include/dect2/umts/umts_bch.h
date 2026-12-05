// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// UMTS broadcast channel: P-CCPCH (SF 256, code 1, 18 bits per slot outside the first 256 chips) -> two interleavers -> rate 1/2 convolutional decoding -> CRC16: one 246-bit transport block per 20 ms; and the
// BCCH content that names a cell: the master information block (MCC, MNC) and SIB 3 (cell identity), per TS 25.331 (unaligned PER).
#pragma once
#include "dect2/common/ring.h"
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace dect2 {
namespace umts {

constexpr int kBchInfo = 246, kBchBits = 270;

// encode one transport block (246 bits, one per byte) to the 540 channel bits of its two frames (frame 0, then frame 1)
std::vector<uint8_t> bchEncode(const uint8_t* tb246);
// soft channel bits (positive = 0) of the two frames, 540 values -> tb246; true when the CRC is right
bool bchDecode(const float* soft540, uint8_t* tb246);

// One neighbour from SIB 11
struct Neighbour {
    enum Kind { Intra = 0, Inter = 1, Gsm = 2 };
    int kind = Intra;
    int psc = -1;          // Intra, Inter: primary scrambling code 0 .. 511
    int uarfcn = -1;       // Inter: downlink UARFCN
    int arfcn = -1;        // Gsm: BCCH ARFCN
    int ncc = -1, bcc = -1;// Gsm: BSIC parts
    bool dcs1900 = false;  // Gsm: frequency band indicator (false = DCS 1800)
};
struct PlmnId { int mcc = -1, mnc = -1, mncDigits = 0; };   // mcc -1: the broadcast leaves it out, "same country as this cell"
struct EutraFreq { int earfcn = 0, priority = 0, qRxLevMinDbm = 0, threshHigh = 0, threshLow = 0, bandwidthIx = -1; };

// transport block content
std::vector<uint8_t> bchMakeMib(int mcc, int mnc, int mncDigits, int valueTag = 1, int sfnPrime = 0);       // 246 bits, a "complete SIB" block of the MIB
std::vector<uint8_t> bchMakeSib3(uint32_t cellIdentity, int sfnPrime = 0);
std::vector<uint8_t> bchMakeSib1(int lac, int t3212DeciHours, int rac, int sfnPrime = 0);
std::vector<uint8_t> bchMakeSib3Full(uint32_t cellIdentity, bool barred, bool reserved, int qQualMinDb, int qRxLevMinDbm, int sfnPrime = 0);
std::vector<uint8_t> bchMakeSib5(int pichOffsetDb, int aichOffsetDb, int nPrach, int nSccpch, int sfnPrime = 0);   // nPrach 0: PRACH list left out
std::vector<uint8_t> bchMakeSib7(int ulInterferenceDbm, int sfnPrime = 0);
// the longer SIBs come as one block or as several segments (first, subsequent, last): every block is 246 bits
std::vector<std::vector<uint8_t>> bchMakeSib11(const std::vector<Neighbour>& n, int sfnPrime = 0);
std::vector<std::vector<uint8_t>> bchMakeSib18(const std::vector<PlmnId>& idle, const std::vector<PlmnId>& connected, int sfnPrime = 0);
std::vector<std::vector<uint8_t>> bchMakeSib19(int utraPriority, const std::vector<EutraFreq>& f, int sfnPrime = 0);

// one core network domain from SIB 1 (cn-DomainSysInfoList)
struct CnDomain {
    bool ps = false;              // CN-DomainIdentity: false = cs-domain, true = ps-domain
    bool ansi41 = false;          // cn-Type is ansi-41; its bits are skipped
    std::vector<uint8_t> nas;     // NAS-SystemInformationGSM-MAP octets (gsm-MAP); LAC and RAC are inside them (TS 24.008), not decoded here
    int drxCoeff = -1;            // CN-DRX-CycleLengthCoefficient, 6 .. 9
};
// one line per domain, e.g. "CS DRX 6, NAS 0a1b2c; PS DRX 9, ANSI-41"
std::string cnDomainsText(const std::vector<CnDomain>& v);

struct BchInfo {
    bool haveMib = false, haveSib3 = false, haveSib1 = false;
    int mcc = -1, mnc = -1, mncDigits = 0;
    uint32_t cellIdentity = 0;
    int sfnPrime = -1;
    std::vector<CnDomain> cnDomains;   // from SIB 1
    // SIB 1: from the NAS system information octets (TS 24.008 10.5.1.12): LAC in the common part, T3212 in the CS part, RAC in the PS part
    int lac = -1, t3212DeciHours = -1, rac = -1;   // t3212: 0 = periodic updating off
    // SIB 3 extras: cell selection and access restriction
    bool haveCellSel = false, haveCellAccess = false;
    int qQualMinDb = 0, qRxLevMinDbm = 0;
    bool cellBarred = false, cellReserved = false;
    // SIB 5: common channel configuration (only the parts reachable without skipping the PRACH and S-CCPCH entries)
    bool haveSib5 = false;
    int pichPowerOffsetDb = 0, aichPowerOffsetDb = 0, nPrach = -1, nSccpch = -1;
    // SIB 7
    bool haveSib7 = false;
    int ulInterferenceDbm = 0;
    // SIB 11
    bool haveSib11 = false;
    std::vector<Neighbour> neighbours;
    // SIB 18: PLMNs of neighbour cells (idle mode, connected mode)
    bool haveSib18 = false;
    std::vector<PlmnId> idlePlmns, connectedPlmns;
    // SIB 19
    bool haveSib19 = false;
    int utraPriority = -1;
    std::vector<EutraFreq> eutra;
};
// plain words, one fact per line, for the panel; empty strings when nothing beyond the operator is known
std::string bchDetailsText(const BchInfo& b);
std::string bchNeighboursText(const BchInfo& b);

// SIB type numbers in the sib-Type field of a transport block (TS 25.331 SIB-Type order: MIB 0, SIB 1 .. 7 = 1 .. 7, a dummy at 8, SIB 11 = 9, ... SIB 18 = 24, extension types 25)
enum SibType { kSibMib = 0, kSib1 = 1, kSib3 = 3, kSib5 = 5, kSib7 = 7, kSib11 = 9, kSib18 = 24, kSib19 = 25 };
class BchParser {
public:
    void feed(const uint8_t* tb246);   // handles complete SIBs and their segments
    const BchInfo& info() const { return info_; }
private:
    void sib(int type, const std::vector<uint8_t>& bits);
    // each reads the layout documented in umts_bch.cpp; an IE it cannot skip ends that SIB there, with what was read before it kept
public:
    struct Rd;
private:
    void sib3Extras(Rd& g); void sib5(Rd& g); void sib7(Rd& g); void sib11(Rd& g); void sib18(Rd& g); void sib19(Rd& g);
    std::map<int, std::vector<uint8_t>> seg_;
    std::map<int, int> segNext_, segCount_;
    BchInfo info_;
};

}  // namespace umts
}  // namespace dect2

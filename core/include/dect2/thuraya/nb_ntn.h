// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#pragma once
// 3GPP NB-IoT / NB-NTN broadcast reading (MIB-NB, SIB1-NB) for the Thuraya receiver. Separate from core/src/nbiot because it also
// takes the Release 14+ forms (NPBCH per-frame rotation, BCCH scrambling seed) real NTN cells use. Shared by the Thuraya receiver (which finds NB-NTN carriers on Thuraya-4) and
// its test signal. 36.212 clauses 5.1.1 (CRC16), 5.1.3.1 (tail-biting convolutional code), 5.1.4.2 (rate matching), 6.4.1 (BCH: 34 bits,
// 640 ms); 36.211 clauses 7.2 (Gold sequence), 10.2.4 (NPBCH: 1600 bits, 8 blocks of 100 QPSK symbols in subframe 0) and 10.2.6 (NRS);
// 36.331 MasterInformationBlock-NB.
#include <array>
#include <complex>
#include <cstdint>
#include <string>
#include <vector>

namespace dect2::nbntn {

// c(n), n = 0 .. len-1, of the length-31 Gold sequence (36.211 clause 7.2, Nc = 1600)
std::vector<uint8_t> gold(uint32_t cinit, int len);

// resource element (l = 0 .. 13 in subframe 0, k = 0 .. 11) carries NPBCH data: l >= 3 and not a reference signal (CRS ports 0 - 3 and NRS
// ports 2000 / 2001 are assumed present; all of them fall on k mod 3 == cellId mod 3 in symbols 4 - 8 and 11 - 13). 100 per subframe.
bool npbchDataRe(int l, int k, int cellId);

// the narrowband reference signal of antenna port 2000: present at (l, k)? Its value then.
bool nrsRe(int l, int k, int cellId);
bool nrsRePort(int l, int k, int cellId, int port);   // port 0 (2000) or 1 (2001)
std::complex<float> nrsValue(int l, int k, int cellId, int subframe);   // its seed uses the slot in the frame (2 subframe + l / 7)

// the per-frame phase pattern theta_f(i), i = 0 .. 99, for radio frame nf (36.211 clause 10.2.4.4): 1, -1, j or -j
std::array<std::complex<float>, 100> npbchTheta(int cellId, int nf);

// 34 MIB-NB bits + CRC16 (masked for 1 or 2 antenna ports) -> 1600 rate-matched bits (before scrambling)
std::vector<uint8_t> npbchEncode(const std::vector<uint8_t>& mib34, int ports);

// soft[i] > 0: bit i (of 1600, descrambled) more likely 0; 0 = nothing known. On success the 34 bits, the antenna ports from the CRC mask
// and the share of the 1600 hard decisions that agree with the re-encoded block.
bool npbchDecode(const std::vector<float>& soft, std::vector<uint8_t>& mib34, int& ports, float& agree);

struct MibNb {
    int sfnMsb = 0, hsfnLsb = 0, sib1Sched = 0, valueTag = 0;
    bool abEnabled = false, addSib1 = false;
    int opMode = 0;     // 0 in-band same PCI, 1 in-band different PCI, 2 guard band, 3 standalone
    int opInfo = 0;     // the 5 bits of that choice
    int spare = 0;      // 10 bits (Release 15); not zero = a later release's field
};
MibNb parseMibNb(const std::vector<uint8_t>& b34);
std::vector<uint8_t> buildMibNb(const MibNb& m);
std::string mibNbText(const MibNb& m);

// SystemInformationBlockType1-NB on the NPDSCH (36.213 16.4.1.3 - 16.4.1.5.2; 36.211 10.2.3): subframe 4 of every other frame for 16
// frames, repeated 4, 8 or 16 times in 256 frames; CRC24A, the same convolutional code; each repetition scrambled on its own
int sib1Reps(int schedulingInfoSib1);
int sib1Tbs(int schedulingInfoSib1);
int sib1StartFrame(int reps, int cellId);
bool sib1Frame(int nf, int reps, int cellId, int& rep, int& sfIndex);   // frame nf carries SIB1 in subframe 4: which repetition, which part
// nfFirst: the repetition's first frame. Release 14 on: 0xFFFF 2^15 + (ID + 1)((nf mod 61) + 1); Release 13 cells used the general
// NPDSCH rule with SI-RNTI (rel13 = 1)
uint32_t sib1ScramblingInit(int cellId, int nfFirst, int rel13 = 0);
bool sib1DataRe(int l, int k, int cellId, int ports, int dataStart, int crsPorts = 0, int crsShift = 0);   // crsPorts: in-band LTE CRS
std::vector<uint8_t> npdschEncode(const std::vector<uint8_t>& tb, int E);
bool npdschDecode(const std::vector<float>& soft, int tbs, std::vector<uint8_t>& tb, float& agree);

struct Sib1Nb {
    int hsfnMsb = 0;
    std::vector<std::string> plmns;   // "MCC-MNC"
    int tac = 0;
    uint32_t cellIdentity = 0;
    bool barred = false, intraFreqResel = true, hasPMax = false;
    int qRxLevMin = -70, qQualMin = -34, pMax = 0, band = 1;
};
bool parseSib1Nb(const std::vector<uint8_t>& bits, Sib1Nb& s);   // the BCCH-DL-SCH-Message-NB up to the band
std::vector<uint8_t> buildSib1Nb(const Sib1Nb& s, int tbs);       // for the test signal
std::string sib1NbText(const Sib1Nb& s);

// Everything a cell broadcasts to all, from about 0.8 s of samples at 1.92 Msps with the 180 kHz carrier near 0 Hz (within 12 kHz):
// NPSS (on the first 0.2 s; npss = its folded peak in noise spreads, 14 or more = found), NSSS cell ID, MIB-NB (every place in the
// 64-frame cycle, with and without the Release 14 rotation), SIB1-NB (one antenna port; Release 14 and 13 seeds; in-band CRS).
struct CellRead {
    float npss = 0;
    double cfoHz = 0;
    int sub5 = 0, pci = -1;
    bool mibOk = false, sib1Ok = false;
    MibNb mib;
    int ports = 0, sfn = -1;      // sfn: the buffer's first frame
    Sib1Nb sib1;
};
CellRead readCell(const std::vector<std::complex<float>>& x);

}  // namespace dect2::nbntn

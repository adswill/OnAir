// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// 5G NR cells: the SIB1 scheduling DCI. CORESET#0 and the type0 search space of the MIB (38.213 13) are walked for DCI format 1_0 with its
// CRC scrambled by SI-RNTI; the fields of a DCI that passes are shown (RBs, MCS, slot). The PDSCH, the LDPC and SIB1 itself are not decoded.
// The generator side builds the same PDCCH for the test signal (nr_gen.h, scene 3).
//
// NOT CHECKED AGAINST THE 3GPP TEXT (written from memory, to be validated on a real signal): the rows of Table 13-11 (O, M, first symbol),
// the common resource block boundary rule (CORESET#0 starts k_SSB subcarriers and `offset` RBs below the SSB's first subcarrier), the order
// of the resource elements inside one REG, and the DMRS sequence index counted from the CORESET's lowest RB. Pattern 1 only, PDCCH
// subcarrier spacing equal to the SSB's.
#pragma once
#include "dect2/nr/nr_phy.h"
#include <utility>

namespace dect2::nr {

constexpr uint32_t kSiRnti = 0xFFFF;

struct Coreset { int rbs = 0, syms = 0, offRb = 0, startK = 0; };   // startK: the first subcarrier in SSB coordinates (SSB = 0..239)
bool sib1Coreset(const Mib& m, int ssbScsKhz, Coreset& cs);
// Table 13-11 (pattern 1): the first slot of the occasion within the frame, its first symbol and the SFN parity of its frame
bool sib1Occasion(int ss0, int ssbIdx, int scsKhz, int cs0Syms, int& slot, int& sym0, int& sfnParity);

int sib1FreqBits(int nRb);
int sib1Riv(int start, int len, int nRb);
void sib1RivDecode(int riv, int nRb, int& start, int& len);
Bits sib1DciBits(const Sib1Dci& d, int nRb);                 // A bits (37 at 24 RBs)
bool sib1DciFields(const Bits& a, int nRb, Sib1Dci& d);

// PDCCH of one candidate: the E scrambled bits and the resource elements (CORESET symbol, CORESET subcarrier) in mapping order
std::vector<std::pair<int, int>> pdcchDataRes(const Coreset& cs, int pci, int al, int cce);
Bits pdcchEncode(const Bits& a, int pci, int al, uint32_t rnti);
std::vector<cf32> pdcchDmrs(int pci, int slotInFrame, int lsym, int rbs);   // 3 values per RB

// Generator side: for the half frame (SFN, hrf) the symbols of the PDCCH of every SSB in g.ssbMask. k is in SSB coordinates.
struct PdcchSym { int l = 0; std::vector<std::pair<int, cf32>> re; };
std::vector<PdcchSym> sib1Generate(const GenCell& g, int sfn, bool hrf, uint32_t seed);

// Receiver side: needs cr.hasAnchor and the MIB; the input at rate fs with the candidate at offsetHz
Sib1Info sib1FindDci(const cf32* x, size_t n, double fs, double offsetHz, const CellResult& cr, uint32_t rnti = kSiRnti);

} // namespace dect2::nr

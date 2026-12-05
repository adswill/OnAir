// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Thuraya (GMR-1) test signal. Nothing is transmitted: the samples only exist in memory or in a file.
//
// One spot beam as the network would send it, built with the transmit side of gmr1_l1 / gmr1_phy:
//  - a broadcast carrier: FCCH every 8 frames, BCCH system information (segments 1A, 2A, 2B, 3A, 3I, 3J, 4A, 4C) in frames 2 mod 8,
//    paging, immediate assignments and an access reject in the other frames, and a two-page cell broadcast message;
//  - a voice carrier: calls (NT3 speech bursts) on timeslots 6 and 15, with the call setup (FACCH3) in the clear, then ciphered FACCH;
//  - a signalling carrier: SDCCH (location updating in the clear, then ciphered blocks) and data bursts (NT6 / NT9) on other timeslots;
//  - a second voice carrier with one call.
// The carriers sit on the 31.25 kHz grid around the dial frequency 1540 MHz (carrier 480), the broadcast carrier on carrier 478.
//
// SynthConfig: snrDb = Es/N0 per carrier (symbol energy over the noise density); cfoHz = frequency error of the whole capture (the receiver's
// clock error); sroPpm = sample clock error of the receiver; modeOpt[0] = scenario: 0 the full beam, 1 broadcast carrier only, 2 silence (noise only),
// 3 two spot beams (the broadcast carrier and a second beam's on carrier 500, its frames 13.7 ms later, location area 4322); modeOpt[1] = the
// BCCH carrier offset from carrier 480 in channels (0 = -2); modeOpt[2] = 1: the satellite's broadcast latitude (segment 3A) climbs 0.1 degree
// every 10 s, as an inclined satellite's would (much faster, for tests); modeOpt[3] = the access classes of segment 1A (a set bit bars a
// class; 0, every class allowed, by default); modeOpt[4] = 1: a 3GPP NB-IoT / NB-NTN downlink (180 kHz: NPSS, NSSS, NPBCH, SIB1) 625 kHz
// above the dial frequency (needs 2 Msps or more), physical cell ID kThurayaGenNbCellId; 2: a second one beside it, 200 kHz higher, cell
// ID kThurayaGenNbCellId + 1; modeOpt[5] = 1: a 5G NR cell (15 kHz subcarriers, 3.84 MHz) with its SS_REF at kThurayaGenNrSsRefHz, PCI
// kThurayaGenNrPci (needs 10 Msps); modeOpt[6] = 1: an unknown QPSK carrier (kThurayaGenUnkRate symbols/s, root raised cosine 0.35) at
// kThurayaGenUnkHz, off the GMR-1 grid, about 12 dB over the noise; modeOpt[7] = 1: BACH alert bursts on the broadcast carrier (three in
// frame 7 of every 8-frame cycle for 5 cycles in 16: one 15-burst alert every 5.12 s, random sequences); modeOpt[8] = 1: a packet
// data carrier on the grid at kThurayaGenPacketArfcn, two 6-slot 16APSK bursts per frame (GMR-1 3G PNB(1,6), random data).
#pragma once
#include "dect2/engine/mode_synth.h"
#include <memory>

namespace dect2 {

constexpr int kThurayaGenNbCellId = 301;
constexpr int kThurayaGenNbValueTag = 7;
constexpr const char* kThurayaGenNbPlmn = "001-01";   // its SIB1-NB network: the 3GPP test network, band 255, tracking area 4321
constexpr int kThurayaGenNbTac = 4321;
constexpr double kThurayaGenNrSsRefHz = 1542.25e6;   // on the global sync raster (1285 x 1.2 MHz + 250 kHz)
constexpr int kThurayaGenNrPci = 517;
constexpr double kThurayaGenUnkHz = 1539.707e6, kThurayaGenUnkRate = 36000;

constexpr double kThurayaGenDialHz = 1540.0e6;   // carrier 480
constexpr int kThurayaGenBcchArfcn = 478;
// the system information the generator broadcasts (the tests compare with these)
constexpr int kThurayaGenMcc = 901, kThurayaGenMnc = 5, kThurayaGenLac = 4321;
constexpr int kThurayaGenBcchArfcn2 = 500, kThurayaGenLac2 = 4322;   // scenario 3: the second beam
constexpr int kThurayaGenPacketArfcn = 466;                              // modeOpt[8]: the packet data carrier (1539.5625 MHz)
constexpr double kThurayaGenSatLonEast = 44.0, kThurayaGenBeamLat = 25.1, kThurayaGenBeamLonEast = 55.3;
// the GPS broadcast channel: eight GPS satellites in view, GPS time of week at frame 0, satellite i at latitude -50 + 14 i and longitude
// 20 + 40 i (degrees east, geocentric) at the curve fit time, Doppler (7 i - 20) x 40 Hz
constexpr int kThurayaGenGpsPrn[8] = {3, 7, 11, 14, 19, 22, 28, 31};
constexpr double kThurayaGenGpsTow0 = 302400.0;   // Wednesday 12:00
// the GPS almanac in unused paging slots: PRN 1 and 2 (angles in semicircles, as GPS sends them), almanac week 123
struct ThurayaGenAlmanacSat { double e, inclDeg, omegaDotSc, sqrtA, omega0Sc, argPerigeeSc, m0Sc, af0; int toaSec; };
constexpr ThurayaGenAlmanacSat kThurayaGenAlmanac[2] = {{0.0105, 55.1, -2.6e-9, 5153.6, 0.25, -0.6, 0.4, 1.2e-4, 405504},
                                                       {0.0031, 54.6, -2.5e-9, 5153.7, -0.42, 0.3, -0.9, -3.0e-5, 405504}};
constexpr int kThurayaGenAlmanacWeek = 123;

std::unique_ptr<ModeSynth> makeThurayaSynth(const SynthConfig& cfg, double sampleRate);

} // namespace dect2

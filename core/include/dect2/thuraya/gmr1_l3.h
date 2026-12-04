// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// GMR-1 (Thuraya) layer 3 on the downlink control channels, written from the public ETSI specification GMR-1 04.008
// (ETSI TS 101 376-4-8 V1.3.1): the BCCH system information blocks (clauses 4.2.2, 10.1.31, 10.1.32, segments of 11.5.2.66 - 11.5.2.90),
// the CCCH radio resource messages (paging, immediate assignment and rejects, message types of clause 11.4.1) and the cell broadcast pages.
//
// Privacy (OnAir rule for every phone system): identities are never shown. Paging identities (IMSI / TMSI), the GPS discriminator
// and alert addresses are counted, not printed. What is shown is what the network broadcasts to every terminal in the spot beam.
#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace dect2::gmr1 {

struct Neighbour {
    int arfcn = -1;            // -1: missing beam
    int bcchStn = 0;           // BCCH starting timeslot
    int relFrame = 0;          // frame offset against this beam's BCCH
    double latOff = 0, lonOff = 0;   // beam centre offset from this beam's centre, degrees (segment 3J)
    bool posKnown = false;
};

struct ConcurrentBcch { int arfcn = 0, satId = 0, mcc = 0, mnc = 0; };

// Everything learnt from one BCCH carrier (one spot beam). Fields stay at their defaults until their segment was received.
struct SystemInfo {
    // segment 1A (class 1, in every type 1 block)
    bool has1A = false;
    int class2Version = 0, class3Version = 0;
    int frameTsOffset = 0, symbolOffset = 0, freqOffsetHz = 0;
    int maxRetrans = 0, accessClasses = 0;
    bool cellBarred = false, gbchPresent = false, testCell = false, priorityAccess = false;
    double reselHystDb = 0;
    int randomisationFrames = 0;
    // segment 2A / 2Abis (class 2)
    bool has2A = false;
    bool block2A = false;      // the last block parsed carried segment 2A (its frame number belongs to that block's frame)
    int class4Version = 0, sirfnDelay = 0, bcchStn = 0, superframe = 0, multiframe = 0, mffnHigh = 0;
    double rxlevSelectMinDb = 0, sbSelectionPowerDb = 0;
    int pchConfig = 0, bachConfig = 0, rachTsOffset = 0, nPageOccurrences = 0;
    bool imsiAttach = false, ecsc = false, siUpdate = false;
    std::vector<Neighbour> neighbours;   // six, clockwise from the northernmost
    bool hasNeighbours = false;
    // segment 3A (class 3)
    bool has3A = false;
    int mcc = 0, mnc = 0, lac = 0, satId = 0, systemId = 0;
    double satLat = 0, satLonEast = 0, satRadiusKm = 0;   // satellite position (longitude converted to east positive)
    double beamLat = 0, beamLonEast = 0;                  // this spot beam's centre
    int reselTimerMin = 0;
    // segment 3B / 3Bbis + 3E / 3Ebis: the concurrent BCCHs (other satellites / networks on this beam)
    int nConcurrent = 0;
    std::vector<ConcurrentBcch> concurrent;
    int sbMask = 0, implicitDetachMin = 0;
    // 3C / 3D / 3E and 3F / 3G / 3H: carrier lists of the location area
    int nCcch = 0, nAgch = 0;
    std::vector<int> ccchList, agchList;
    // 3I: idle mode parameters
    bool has3I = false;
    int cbchConfig = 0, cbchArfcn = 2047, cbchTs = 0;
    double pauseTimeSec = 0, rachAccessTimerSec = 0;
    int alertTimerSec = 0, pageTimerSec = 0, periodicLuMin = 0, dualModeHoldMin = 0;
    bool almanacOnPch = false;
    double rachPositionTimerSec = 0;
    int gpsUpdateTimerMin = 0, gpsUpdateDistKm = 0, gpsPositionAgeMin = 0, pageGpsPositionAgeMin = 0, positionReporting = 0;
    // class 4
    int radioLinkTimeout = -1;
    int nBcchFull = 0;
    std::vector<int> bcchFullList;
    bool hasPowerControl = false;
    std::vector<std::pair<std::string, int>> powerControl;
    // raw list partitions (kept until every part has arrived)
    std::string ccchBits[3], agchBits[3], bcchFullBits[4], concBits[2];
    uint32_t segmentsSeen = 0;   // bit per segment (see segmentName)
    std::string unknownSegment;  // the last block parsed held a segment the decoder does not know (empty: none)
    uint64_t blocks = 0;
};

const char* segmentName(int idx);   // the index used in segmentsSeen
// Apply one 24-octet BCCH block; returns false when it is not a known system information block
bool parseBcch(const uint8_t* b24, SystemInfo& si);
// where a BCCH block's segment sits (bits from the block start) and its name ("3A", "2B", "4C"...; segment 1A of a type 1 block is bits 8 - 71)
std::string bcchSegment(const uint8_t* b24, bool& type1, int& start, int& len);

// The full TDMA frame number from segment 2A of a block received in frame (SIRFN mod 8 = 2): -1 if not known
int frameNumber(const SystemInfo& si);

// ---- CCCH (PCH / AGCH, DC6 bursts) ----
struct CcchMessage {
    bool valid = false;
    int type = -1;             // RR message type (clause 11.4.1)
    std::string name;          // e.g. "IMMEDIATE ASSIGNMENT"
    std::string text;          // the readable content, identities left out
    int pagedTerminals = 0;    // paging: how many identities the message carried (not shown)
    std::vector<std::vector<uint8_t>> almanacWords;   // paging type 2 / 3: GPS almanac data IEs (5 octets each) in the unused identity slots
    // immediate assignment: the dedicated channel handed out (for following the call setup on that carrier)
    int assignArfcn = -1, assignRxTn = -1, assignChanType = -1, kabLocation = -1;
    std::string chanTypeName;
    // rejects and position checks (10.1.20): the cause (11.5.2.56), the position reporting the network asks for, a redirect
    int rejectCause = -1;
    int posTimerMin = -1, posDistKm = -1;
    int redirectArfcn = -1, redirectMsc = -1;
    bool redirectOtherSat = false;
    bool regionText = false;   // a country / region name worked out from the terminal's position was sent (never shown)
};
CcchMessage parseCcch(const uint8_t* b24);

const char* rrMessageName(int type);
const char* rejectCauseName(int cause);
const char* chanTypeName(int t);

// ---- CBCH (cell broadcast; GSM 03.41 pages carried in four DC6 blocks of 22 octets) ----
struct CbchPage {
    bool complete = false;
    int serial = 0, messageId = 0, dcs = 0, page = 0, pages = 0;
    std::string text;
};
class CbchAssembler {
public:
    // one decoded CBCH block (24 octets, 23 used) received at time tSec; returns true when a page was completed into out. The four blocks
    // of a page come one after the other: a block more than 1.5 s after the previous one starts again (missed blocks must not stitch
    // two pages together)
    bool push(const uint8_t* b24, CbchPage& out, double tSec = -1);
private:
    uint8_t buf_[88] = {};
    int have_ = 0;
    double last_ = -1e9;
};

// ---- GBCH (GPS broadcast channel, 04.008 clause 10.1.46): GPS time, the GPS satellites in view of the spot beam with their Doppler and
// code phase, and short orbit polynomials (an assistance service for the terminals' GPS receivers). 108 bits in a DC2 block pair. ----
struct GpsSat {
    int prn = 0;                       // 0: no satellite in this place of the list
    bool hasDoppler = false, hasCodePhase = false, hasT8 = false, hasT9 = false;
    double dopplerHz = 0;              // at the beam centre (40 Hz steps)
    double codePhaseUs = 0;            // C/A code phase at the beam centre (2^-28 s steps)
    // orbit polynomials at the curve fit time, ECEF: x(t) = X0 + VX0 t + VX1 t^2 / 2 + VX2 t^3 / 3
    double x0 = 0, y0 = 0, z0 = 0;     // m
    double vx0 = 0, vy0 = 0, vz0 = 0;  // m/s
    double vx1 = 0, vy1 = 0, vz1 = 0;  // m/s^2
    double vx2 = 0, vy2 = 0, vz2 = 0;  // m/s^3
    double af1 = 0;                    // clock drift, s/s
    // derived from the polynomial: where the satellite is at the curve fit time
    bool posKnown = false;
    double latDeg = 0, lonEastDeg = 0, altKm = 0, speedKms = 0;
};
struct GpsBroadcast {
    uint64_t blocks = 0;
    uint32_t messagesSeen = 0;         // bit per message number (0 - 31)
    int sequence = -1;                 // the data set's sequence number (a new one starts the satellite list again)
    bool hasTime = false;
    double towSec = 0;                 // GPS time of week, s
    double fitTowSec = 0;              // the orbit polynomials' reference time, s of the week
    int frameNumber = -1;              // the TDMA frame the time belongs to
    GpsSat sats[12];
    // where the last half octet sits (the specification leaves its order to layer 1): the low half of octet 14 unless the signal says
    // otherwise. Satellites 5 and 11 have their Doppler last in T2 / T3 and again in the middle of T6 / T4: the reading that agrees wins.
    bool halfHigh = false;
    int halfVotes[2] = {0, 0};         // [low, high]
    bool dopPend[12] = {};
    double dopLow[12] = {}, dopHigh[12] = {};
    int visible() const { int n = 0; for (const auto& s : sats) n += s.prn > 0; return n; }
};
// one decoded GBCH block (108 bits as layer 1 gives them: 13 octets and the low half of the 14th); false when it is not a GBCH message
bool parseGbch(const uint8_t* o14, GpsBroadcast& g);
std::string gpsWeekTime(double towSec);   // "Wed 13:45:07.250"

// ---- GPS almanac on the PCH (04.008 clauses 4.2.2.3, 11.5.2.62, 11.5.2.63): paging slots that carry no terminal identity carry one
// 24-bit word of the GPS almanac instead (subframe 4 pages 2-5, 7-10, 25 and subframe 5 pages 1-25, words 3 to 10; ICD-GPS-200 coding) ----
struct AlmanacSat {
    bool valid = false;
    int prn = 0, health = 0, toaSec = 0;
    double e = 0, inclDeg = 0;         // eccentricity, inclination
    double omegaDotRad = 0;            // rate of right ascension, rad/s
    double sqrtA = 0;                  // sqrt(semi-major axis), sqrt(m)
    double omega0Rad = 0, argPerigeeRad = 0, m0Rad = 0;
    double af0 = 0, af1 = 0;           // clock, s and s/s
};
struct GpsAlmanac {
    uint64_t wordsReceived = 0;
    int cutover = -1;                  // alternates 0 / 1 with each new almanac
    int toaSec = -1, weekNumber = -1;  // from subframe 5 page 25
    uint8_t have[2][26] = {};          // a bit per word (0 - 7) of each page of subframes 4 and 5
    uint32_t words[2][26][8] = {};
    AlmanacSat sats[32];               // by PRN - 1
    int satellites() const { int n = 0; for (const auto& s : sats) n += s.valid; return n; }
    void push(const uint8_t* ie5);     // one GPS almanac data IE (5 octets, value part)
};
// where an almanac satellite is at GPS time tow (seconds of the week): sub-satellite point and height
bool almanacPosition(const AlmanacSat& s, double tow, double& latDeg, double& lonEastDeg, double& altKm);
// the GBCH orbit polynomial's position at its fit time against the almanac's for the same satellite: km apart (false: not comparable)
bool gpsCrossCheck(const GpsSat& s, const AlmanacSat& a, double fitTowSec, double& diffKm);

// ---- dedicated signalling seen in the clear (FACCH3 / SDCCH / FACCH9 / FACCH6 blocks that passed their CRC) ----
// GMR-1 encrypts these channels once ciphering starts; a block whose CRC passes was sent in the clear (call setup before ciphering,
// or a network that does not cipher). Only the message names and non-identifying fields are shown.
std::string describeDcch(const std::vector<uint8_t>& octets, int nBits);

} // namespace dect2::gmr1

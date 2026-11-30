// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// RTCM 3.x decoder (RTCM 10403.x message layouts) for the optional RTK-lite correction stream: frame sync 0xD3, 10 bit length, CRC-24Q, then
//   1005 / 1006  station antenna reference point (ECEF),  1033  antenna and receiver text,
//   1019 GPS, 1042 BeiDou, 1046 Galileo (I/NAV)  broadcast ephemeris (Kepler),  1020  GLONASS ephemeris,
//   MSM4 and MSM7 observations of GPS 1074/1077, GLONASS 1084/1087, Galileo 1094/1097, QZSS 1114/1117, BeiDou 1124/1127,
//   1230  GLONASS code-phase biases.
// Everything else is counted and skipped. A decoded value that the message marks "invalid" is NaN. Written from the published layouts and tested
// against an encoder written from the same layouts, never against a real caster (docs/gnss-rtk.md). Plain structs, no I/O, no global state.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace dect2::rtcm {

enum class Sys : uint8_t { GPS, GLO, GAL, QZS, BDS, SBS };
const char* sysName(Sys s);

uint32_t crc24q(const uint8_t* d, size_t n);                    // CRC-24Q of n bytes (frame: preamble, length and payload)
std::vector<uint8_t> frame(const std::vector<uint8_t>& payload); // 0xD3, length, payload, CRC-24Q (payload up to 1023 bytes; longer gives {})

// ---- decoded messages -------------------------------------------------------------------------------------------------------------------------
struct Station {              // 1005, 1006
    int type = 0, stationId = 0, itrfYear = 0;
    bool gps = false, glonass = false, galileo = false, refStation = false, singleOsc = false;
    int quarterCycle = 0;
    double x = 0, y = 0, z = 0;           // antenna reference point, ECEF metres
    double antennaHeight = 0;             // 1006 only, metres
};
struct Antenna {              // 1033
    int stationId = 0, setupId = 0;
    std::string antenna, antennaSerial, receiver, firmware, receiverSerial;
};
struct Kepler {               // 1019 GPS, 1042 BeiDou, 1046 Galileo: SI units, angles in radians, times in seconds of the system week
    Sys sys = Sys::GPS;
    int type = 0, prn = 0, week = 0;
    int ura = 0;                           // GPS URA index, BDS URAI, GAL SISA index
    int iode = 0, iodc = 0;                // GPS IODE/IODC, BDS AODE/AODC, GAL IODnav (iode)
    int codeOnL2 = 0, health = 0, l2pFlag = 0, fitFlag = 0;
    double idot = 0, toc = 0, af0 = 0, af1 = 0, af2 = 0;
    double crs = 0, crc = 0, cus = 0, cuc = 0, cis = 0, cic = 0;
    double deltaN = 0, m0 = 0, e = 0, sqrtA = 0, toe = 0, omega0 = 0, i0 = 0, omega = 0, omegaDot = 0;
    double tgd = 0, tgd2 = 0;              // GPS Tgd; BDS TGD1/TGD2; GAL BGD E5a/E1 and E5b/E1 (seconds)
    int e5bHealth = 0, e5bDvs = 0, e1bHealth = 0, e1bDvs = 0;   // Galileo only
};
struct GloEph {               // 1020 (raw fields scaled to km, km/s, km/s^2 and seconds as the ICD gives them)
    int prn = 0, channel = 0;              // channel -7 .. +6
    int almHealth = 0, almHealthAvail = 0, p1 = 0, tk = 0 /*s of day*/, bn = 0, p2 = 0, tb = 0 /*min*/;
    double xnd = 0, xn = 0, xndd = 0, ynd = 0, yn = 0, yndd = 0, znd = 0, zn = 0, zndd = 0;
    int p3 = 0, p = 0, ln = 0, p4 = 0, ft = 0, nt = 0, m = 0, addAvail = 0, na = 0, n4 = 0, ln2 = 0, en = 0;
    double gamma = 0, tau = 0, dtau = 0, tauC = 0, tauGps = 0;
};
struct ObsSignal {
    uint8_t sigId = 0;                     // MSM signal id 1..32
    char code[4] = {0, 0, 0, 0};           // RINEX 3 observation code tail ("1C", "2W", "5Q", "2I", ...), empty if the id is not in the table
    double freqHz = 0;                     // carrier, 0 for GLONASS when the channel is unknown (see ObsSat::glonassChannel)
    double pseudorangeM = 0;               // NaN if invalid
    double phaseRangeM = 0;                // carrier phase range in metres, NaN if invalid
    double carrierCycles = 0;              // the same in cycles, NaN if invalid or the frequency is unknown (GLONASS without channel)
    double dopplerHz = 0;                  // MSM7 only, NaN otherwise (sign as the carrier phase rate: positive when the range shrinks)
    double rangeRateMps = 0;               // MSM7 only, NaN otherwise: the phase range rate
    double lockMs = 0;                     // minimum lock time (MSM4: the lower bound of the indicator class)
    double cn0 = 0;                        // dB-Hz, 0 if not available
    bool halfCycle = false;                // half-cycle ambiguity flag set (carrier not resolved)
};
struct ObsSat {
    int prn = 0;                           // satellite id 1..64 as the message numbers it (QZSS: 1..10 is PRN 193..202)
    double roughRangeM = 0;                // NaN if invalid
    double roughRateMps = 0;               // MSM7 only, NaN otherwise
    int extInfo = -1;                      // MSM7 extended satellite info (GLONASS: frequency channel number + 7, 0..13, 15 unknown), else -1
    int glonassChannel = -99;              // GLONASS with extInfo, else -99
    std::vector<ObsSignal> sig;
};
struct ObsEpoch {             // one MSM4 or MSM7 message
    Sys sys = Sys::GPS;
    int type = 0, msm = 0, stationId = 0;  // msm = 4 or 7
    uint32_t epochRaw = 0;                 // the 30 bit epoch field
    double towMs = 0;                      // GPS/GAL/QZS: time of week; BDS: BeiDou time of week (14 s behind GPS); GLONASS: time of day (Moscow) ms
    int glonassDow = -1;                   // GLONASS day of week 0..6 (0 = Sunday), 7 unknown
    bool multipleMessage = false;          // more messages of this epoch follow: join the epochs with equal sys, stationId and epochRaw
    int iods = 0, clockSteering = 0, externalClock = 0;
    bool smoothingDivergenceFree = false;
    int smoothingInterval = 0;
    std::vector<ObsSat> sats;
};
struct GloBias {              // 1230
    int stationId = 0;
    bool codePhaseBiasIndicator = false;
    double l1ca = 0, l1p = 0, l2ca = 0, l2p = 0;   // metres, NaN when the mask bit is clear or the value is the invalid pattern
    int mask = 0;                                    // bit 3 L1 C/A, bit 2 L1 P, bit 1 L2 C/A, bit 0 L2 P
};

enum class MsgKind : uint8_t { Station, Antenna, Kepler, Glonass, Obs, GloBias };
struct Message {
    int type = 0;                          // the RTCM message number
    MsgKind kind = MsgKind::Station;       // which one of the members below is filled
    Station station; Antenna antenna; Kepler kepler; GloEph glonass; ObsEpoch obs; GloBias bias;
};

// Decode one payload (the bytes between the length and the CRC). False if the type is not handled or the payload is too short or inconsistent.
bool decodePayload(const uint8_t* p, size_t n, Message& out);

struct Stats {
    uint64_t bytes = 0, frames = 0, crcErrors = 0, skippedBytes = 0, unhandled = 0, badPayload = 0, decoded = 0;
};

// Stream decoder: feed bytes as they arrive (any split), the decoded messages are appended to `out`.
class Decoder {
public:
    void feed(const uint8_t* d, size_t n, std::vector<Message>& out);
    void reset() { buf_.clear(); }
    const Stats& stats() const { return st_; }
private:
    std::vector<uint8_t> buf_;
    Stats st_;
};

// MSM message number -> system and level (4 or 7), false if it is not one of the supported MSM numbers
bool msmInfo(int type, Sys& sys, int& level);
// RINEX 3 code tail and carrier frequency of an MSM signal id (empty code and 0 Hz when unknown); GLONASS frequency from the channel -7 .. 6
bool msmSignal(Sys sys, int sigId, char code[4], double& freqHz, int glonassChannel = -99);
double lockTimeMs7(int v);     // DF407 (10 bit) to ms
double lockTimeMs4(int v);     // DF402 (4 bit) to ms

constexpr double kC = 299792458.0;

} // namespace dect2::rtcm

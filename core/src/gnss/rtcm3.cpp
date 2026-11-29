// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// RTCM 3.x decoder, see dect2/gnss/rtcm3.h. Message layouts from RTCM 10403.x (data field numbers DF002 ...), scale factors as published.
#include "dect2/gnss/rtcm3.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace dect2::rtcm {

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

struct Rd {
    const uint8_t* p; size_t nbits; size_t pos = 0; bool bad = false;
    Rd(const uint8_t* d, size_t n) : p(d), nbits(n * 8) {}
    uint64_t u(int n) {
        if (pos + (size_t)n > nbits) { bad = true; pos = nbits; return 0; }
        uint64_t v = 0;
        for (int i = 0; i < n; i++, pos++) v = (v << 1) | ((p[pos >> 3] >> (7 - (pos & 7))) & 1u);
        return v;
    }
    int64_t s(int n) { const uint64_t v = u(n); return (v >> (n - 1)) & 1u ? (int64_t)v - ((int64_t)1 << n) : (int64_t)v; }
    int64_t sm(int n) { const uint64_t v = u(n); const int64_t m = (int64_t)(v & (((uint64_t)1 << (n - 1)) - 1)); return (v >> (n - 1)) & 1u ? -m : m; }   // sign-magnitude
    size_t left() const { return nbits - pos; }
};
double sc(int64_t v, int e) { return std::ldexp((double)v, e); }
}

const char* sysName(Sys s) {
    switch (s) { case Sys::GPS: return "GPS"; case Sys::GLO: return "GLONASS"; case Sys::GAL: return "Galileo"; case Sys::QZS: return "QZSS"; case Sys::BDS: return "BeiDou"; case Sys::SBS: return "SBAS"; }
    return "?";
}

uint32_t crc24q(const uint8_t* d, size_t n) {
    static uint32_t tab[256]; static bool init = false;
    if (!init) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i << 16;
            for (int k = 0; k < 8; k++) c = (c & 0x800000) ? (c << 1) ^ 0x1864CFB : (c << 1);
            tab[i] = c & 0xFFFFFF;
        }
        init = true;
    }
    uint32_t c = 0;
    for (size_t i = 0; i < n; i++) c = ((c << 8) & 0xFFFFFF) ^ tab[(c >> 16) ^ d[i]];
    return c;
}

std::vector<uint8_t> frame(const std::vector<uint8_t>& payload) {
    if (payload.size() > 1023) return {};
    std::vector<uint8_t> f;
    f.reserve(payload.size() + 6);
    f.push_back(0xD3); f.push_back((uint8_t)(payload.size() >> 8)); f.push_back((uint8_t)payload.size());
    f.insert(f.end(), payload.begin(), payload.end());
    const uint32_t c = crc24q(f.data(), f.size());
    f.push_back((uint8_t)(c >> 16)); f.push_back((uint8_t)(c >> 8)); f.push_back((uint8_t)c);
    return f;
}

// ---------------------------------------------------------------------------------------------------------------------------------- MSM tables
bool msmInfo(int type, Sys& sys, int& level) {
    struct E { int base; Sys s; };
    static const E t[] = {{1070, Sys::GPS}, {1080, Sys::GLO}, {1090, Sys::GAL}, {1110, Sys::QZS}, {1120, Sys::BDS}};
    for (const E& e : t) if (type == e.base + 4 || type == e.base + 7) { sys = e.s; level = type - e.base; return true; }
    return false;
}

namespace {
struct Sig { int id; const char* code; double mhz; };
// MSM signal ids, checked against the RTKLIB tables (GPS, GLONASS incl. 3I/3Q/3X, Galileo, QZSS and the BeiDou 1I.. 6x 7x ids; the BeiDou 5D/5P/5X and 1D/1P/1X ids of RTCM 10403.3 are not in RTKLIB and stand as written). BeiDou codes use the RINEX 3.03 "2x" names for B1I. GLONASS frequencies (MHz) are the channel 0 values and are shifted by the channel below.
const Sig kGps[] = {{2, "1C", 1575.42}, {3, "1P", 1575.42}, {4, "1W", 1575.42}, {5, "1Y", 1575.42}, {6, "1M", 1575.42}, {8, "2C", 1227.60}, {9, "2P", 1227.60}, {10, "2W", 1227.60}, {11, "2Y", 1227.60},
                    {12, "2M", 1227.60}, {15, "2S", 1227.60}, {16, "2L", 1227.60}, {17, "2X", 1227.60}, {22, "5I", 1176.45}, {23, "5Q", 1176.45}, {24, "5X", 1176.45},
                    {30, "1S", 1575.42}, {31, "1L", 1575.42}, {32, "1X", 1575.42}};
const Sig kGlo[] = {{2, "1C", 1602.0}, {3, "1P", 1602.0}, {8, "2C", 1246.0}, {9, "2P", 1246.0}, {11, "3I", 1202.025}, {12, "3Q", 1202.025}, {13, "3X", 1202.025}};   // 3x: the CDMA G3 signal, one frequency for all satellites
const Sig kGal[] = {{2, "1C", 1575.42}, {3, "1A", 1575.42}, {4, "1B", 1575.42}, {5, "1X", 1575.42}, {6, "1Z", 1575.42}, {8, "6C", 1278.75}, {9, "6A", 1278.75}, {10, "6B", 1278.75},
                    {11, "6X", 1278.75}, {12, "6Z", 1278.75}, {14, "7I", 1207.14}, {15, "7Q", 1207.14}, {16, "7X", 1207.14}, {18, "8I", 1191.795}, {19, "8Q", 1191.795},
                    {20, "8X", 1191.795}, {22, "5I", 1176.45}, {23, "5Q", 1176.45}, {24, "5X", 1176.45}};
const Sig kQzs[] = {{2, "1C", 1575.42}, {9, "6S", 1278.75}, {10, "6L", 1278.75}, {11, "6X", 1278.75}, {15, "2S", 1227.60}, {16, "2L", 1227.60}, {17, "2X", 1227.60},
                    {22, "5I", 1176.45}, {23, "5Q", 1176.45}, {24, "5X", 1176.45}, {30, "1S", 1575.42}, {31, "1L", 1575.42}, {32, "1X", 1575.42}};
const Sig kBds[] = {{2, "2I", 1561.098}, {3, "2Q", 1561.098}, {4, "2X", 1561.098}, {8, "6I", 1268.52}, {9, "6Q", 1268.52}, {10, "6X", 1268.52}, {14, "7I", 1207.14}, {15, "7Q", 1207.14},
                    {16, "7X", 1207.14}, {22, "5D", 1176.45}, {23, "5P", 1176.45}, {24, "5X", 1176.45}, {30, "1D", 1575.42}, {31, "1P", 1575.42}, {32, "1X", 1575.42}};
template <size_t N> const Sig* find(const Sig (&t)[N], int id) { for (const Sig& s : t) if (s.id == id) return &s; return nullptr; }
}

bool msmSignal(Sys sys, int sigId, char code[4], double& freqHz, int ch) {
    const Sig* s = nullptr;
    switch (sys) {
        case Sys::GPS: s = find(kGps, sigId); break;
        case Sys::GLO: s = find(kGlo, sigId); break;
        case Sys::GAL: s = find(kGal, sigId); break;
        case Sys::QZS: s = find(kQzs, sigId); break;
        case Sys::BDS: s = find(kBds, sigId); break;
        default: break;
    }
    std::memset(code, 0, 4); freqHz = 0;
    if (!s) return false;
    std::memcpy(code, s->code, 2);
    freqHz = s->mhz * 1e6;
    if (sys == Sys::GLO && s->id < 10) {                       // FDMA G1 and G2; the CDMA G3 ids (11 .. 13) need no channel
        if (ch < -7 || ch > 6) freqHz = 0;
        else freqHz += ch * (s->id < 6 ? 562500.0 : 437500.0);
    }
    return true;
}

double lockTimeMs4(int v) { return v <= 0 ? 0.0 : (double)(32 << (std::min(v, 15) - 1)); }
double lockTimeMs7(int v) {
    if (v < 64) return v;
    int t = (v - 64) / 32;
    if (t > 20) t = 20;
    const double base = 64 + 32 * t;
    return (v - base) * std::ldexp(1.0, t + 1) + 64.0 * std::ldexp(1.0, t);   // t = 20 reproduces 2097152 v - 1409286144 (v >= 704)
}

// ---------------------------------------------------------------------------------------------------------------------------------- messages
namespace {
bool decStation(Rd& r, Message& m, int type) {
    Station& s = m.station; s.type = type;
    r.u(12);
    s.stationId = (int)r.u(12); s.itrfYear = (int)r.u(6);
    s.gps = r.u(1); s.glonass = r.u(1); s.galileo = r.u(1); s.refStation = r.u(1);
    s.x = sc(r.s(38), 0) * 1e-4;
    s.singleOsc = r.u(1); r.u(1);
    s.y = sc(r.s(38), 0) * 1e-4;
    s.quarterCycle = (int)r.u(2);
    s.z = sc(r.s(38), 0) * 1e-4;
    if (type == 1006) s.antennaHeight = (double)r.u(16) * 1e-4;
    m.kind = MsgKind::Station;
    return !r.bad;
}
std::string str(Rd& r) { const int n = (int)r.u(8); std::string o; for (int i = 0; i < n && !r.bad; i++) o += (char)r.u(8); return o; }
bool decAntenna(Rd& r, Message& m) {
    Antenna& a = m.antenna;
    r.u(12); a.stationId = (int)r.u(12);
    a.antenna = str(r); a.setupId = (int)r.u(8); a.antennaSerial = str(r);
    a.receiver = str(r); a.firmware = str(r); a.receiverSerial = str(r);
    m.kind = MsgKind::Antenna;
    return !r.bad;
}
bool decGps(Rd& r, Message& m) {
    Kepler& k = m.kepler; k.sys = Sys::GPS; k.type = 1019;
    r.u(12);
    k.prn = (int)r.u(6); k.week = (int)r.u(10); k.ura = (int)r.u(4); k.codeOnL2 = (int)r.u(2);
    k.idot = sc(r.s(14), -43) * kPi;
    k.iode = (int)r.u(8); k.toc = (double)r.u(16) * 16;
    k.af2 = sc(r.s(8), -55); k.af1 = sc(r.s(16), -43); k.af0 = sc(r.s(22), -31);
    k.iodc = (int)r.u(10);
    k.crs = sc(r.s(16), -5); k.deltaN = sc(r.s(16), -43) * kPi; k.m0 = sc(r.s(32), -31) * kPi;
    k.cuc = sc(r.s(16), -29); k.e = std::ldexp((double)r.u(32), -33); k.cus = sc(r.s(16), -29);
    k.sqrtA = std::ldexp((double)r.u(32), -19); k.toe = (double)r.u(16) * 16;
    k.cic = sc(r.s(16), -29); k.omega0 = sc(r.s(32), -31) * kPi; k.cis = sc(r.s(16), -29);
    k.i0 = sc(r.s(32), -31) * kPi; k.crc = sc(r.s(16), -5); k.omega = sc(r.s(32), -31) * kPi;
    k.omegaDot = sc(r.s(24), -43) * kPi; k.tgd = sc(r.s(8), -31);
    k.health = (int)r.u(6); k.l2pFlag = (int)r.u(1); k.fitFlag = (int)r.u(1);
    m.kind = MsgKind::Kepler;
    return !r.bad;
}
bool decBds(Rd& r, Message& m) {
    Kepler& k = m.kepler; k.sys = Sys::BDS; k.type = 1042;
    r.u(12);
    k.prn = (int)r.u(6); k.week = (int)r.u(13); k.ura = (int)r.u(4);
    k.idot = sc(r.s(14), -43) * kPi;
    k.iode = (int)r.u(5); k.toc = (double)r.u(17) * 8;
    k.af2 = sc(r.s(11), -66); k.af1 = sc(r.s(22), -50); k.af0 = sc(r.s(24), -33);
    k.iodc = (int)r.u(5);
    k.crs = sc(r.s(18), -6); k.deltaN = sc(r.s(16), -43) * kPi; k.m0 = sc(r.s(32), -31) * kPi;
    k.cuc = sc(r.s(18), -31); k.e = std::ldexp((double)r.u(32), -33); k.cus = sc(r.s(18), -31);
    k.sqrtA = std::ldexp((double)r.u(32), -19); k.toe = (double)r.u(17) * 8;
    k.cic = sc(r.s(18), -31); k.omega0 = sc(r.s(32), -31) * kPi; k.cis = sc(r.s(18), -31);
    k.i0 = sc(r.s(32), -31) * kPi; k.crc = sc(r.s(18), -6); k.omega = sc(r.s(32), -31) * kPi;
    k.omegaDot = sc(r.s(24), -43) * kPi;
    k.tgd = (double)r.s(10) * 1e-10; k.tgd2 = (double)r.s(10) * 1e-10;
    k.health = (int)r.u(1);
    m.kind = MsgKind::Kepler;
    return !r.bad;
}
bool decGal(Rd& r, Message& m) {
    Kepler& k = m.kepler; k.sys = Sys::GAL; k.type = 1046;
    r.u(12);
    k.prn = (int)r.u(6); k.week = (int)r.u(12); k.iode = (int)r.u(10); k.ura = (int)r.u(8);
    k.idot = sc(r.s(14), -43) * kPi;
    k.toc = (double)r.u(14) * 60;
    k.af2 = sc(r.s(6), -59); k.af1 = sc(r.s(21), -46); k.af0 = sc(r.s(31), -34);
    k.crs = sc(r.s(16), -5); k.deltaN = sc(r.s(16), -43) * kPi; k.m0 = sc(r.s(32), -31) * kPi;
    k.cuc = sc(r.s(16), -29); k.e = std::ldexp((double)r.u(32), -33); k.cus = sc(r.s(16), -29);
    k.sqrtA = std::ldexp((double)r.u(32), -19); k.toe = (double)r.u(14) * 60;
    k.cic = sc(r.s(16), -29); k.omega0 = sc(r.s(32), -31) * kPi; k.cis = sc(r.s(16), -29);
    k.i0 = sc(r.s(32), -31) * kPi; k.crc = sc(r.s(16), -5); k.omega = sc(r.s(32), -31) * kPi;
    k.omegaDot = sc(r.s(24), -43) * kPi;
    k.tgd = sc(r.s(10), -32); k.tgd2 = sc(r.s(10), -32);
    k.e5bHealth = (int)r.u(2); k.e5bDvs = (int)r.u(1); k.e1bHealth = (int)r.u(2); k.e1bDvs = (int)r.u(1);
    m.kind = MsgKind::Kepler;
    return !r.bad;
}
bool decGlo(Rd& r, Message& m) {
    GloEph& g = m.glonass;
    r.u(12);
    g.prn = (int)r.u(6); g.channel = (int)r.u(5) - 7; g.almHealth = (int)r.u(1); g.almHealthAvail = (int)r.u(1); g.p1 = (int)r.u(2);
    { const int h = (int)r.u(5), mi = (int)r.u(6), s30 = (int)r.u(1); g.tk = h * 3600 + mi * 60 + s30 * 30; }
    g.bn = (int)r.u(1); g.p2 = (int)r.u(1); g.tb = (int)r.u(7) * 15;
    g.xnd = sc(r.sm(24), -20); g.xn = sc(r.sm(27), -11); g.xndd = sc(r.sm(5), -30);
    g.ynd = sc(r.sm(24), -20); g.yn = sc(r.sm(27), -11); g.yndd = sc(r.sm(5), -30);
    g.znd = sc(r.sm(24), -20); g.zn = sc(r.sm(27), -11); g.zndd = sc(r.sm(5), -30);
    g.p3 = (int)r.u(1); g.gamma = sc(r.sm(11), -40); g.p = (int)r.u(2); g.ln = (int)r.u(1);
    g.tau = sc(r.sm(22), -30); g.dtau = sc(r.sm(5), -30); g.en = (int)r.u(5); g.p4 = (int)r.u(1); g.ft = (int)r.u(4); g.nt = (int)r.u(11); g.m = (int)r.u(2);
    g.addAvail = (int)r.u(1); g.na = (int)r.u(11); g.tauC = sc(r.sm(32), -31); g.n4 = (int)r.u(5); g.tauGps = sc(r.sm(22), -30); g.ln2 = (int)r.u(1);
    m.kind = MsgKind::Glonass;
    return !r.bad;
}
bool decBias(Rd& r, Message& m) {
    GloBias& b = m.bias;
    r.u(12); b.stationId = (int)r.u(12); b.codePhaseBiasIndicator = r.u(1); r.u(3);
    b.mask = (int)r.u(4);
    double* f[4] = {&b.l1ca, &b.l1p, &b.l2ca, &b.l2p};
    for (int i = 0; i < 4; i++) {
        *f[i] = kNaN;
        if (b.mask & (8 >> i)) { const int64_t v = r.s(16); if (v != -32768) *f[i] = (double)v * 0.02; }
    }
    m.kind = MsgKind::GloBias;
    return !r.bad;
}

bool decMsm(Rd& r, Message& m, int type, Sys sys, int level) {
    ObsEpoch& o = m.obs; o.type = type; o.sys = sys; o.msm = level;
    r.u(12);
    o.stationId = (int)r.u(12);
    o.epochRaw = (uint32_t)r.u(30);
    if (sys == Sys::GLO) { o.glonassDow = (int)(o.epochRaw >> 27); o.towMs = (double)(o.epochRaw & 0x7FFFFFF); }
    else o.towMs = (double)o.epochRaw;
    o.multipleMessage = r.u(1); o.iods = (int)r.u(3); r.u(7);
    o.clockSteering = (int)r.u(2); o.externalClock = (int)r.u(2); o.smoothingDivergenceFree = r.u(1); o.smoothingInterval = (int)r.u(3);
    const uint64_t smask = r.u(64); const uint32_t gmask = (uint32_t)r.u(32);
    if (r.bad) return false;
    std::vector<int> sats, sigs;
    for (int i = 0; i < 64; i++) if ((smask >> (63 - i)) & 1u) sats.push_back(i + 1);
    for (int i = 0; i < 32; i++) if ((gmask >> (31 - i)) & 1u) sigs.push_back(i + 1);
    const size_t ns = sats.size(), ng = sigs.size();
    if (ns == 0 || ng == 0 || ns * ng > 64) return false;                  // RTCM limits the cell count to 64
    if (r.left() < ns * ng) return false;
    std::vector<std::pair<int, int>> cells;                                 // (sat index, signal index)
    for (size_t i = 0; i < ns; i++) for (size_t j = 0; j < ng; j++) if (r.u(1)) cells.emplace_back((int)i, (int)j);
    const size_t nc = cells.size();
    const size_t need = ns * (level == 7 ? 36 : 18) + nc * (level == 7 ? 80 : 48);
    if (r.left() < need) return false;

    std::vector<int> ri(ns), ext(ns, -1), rm(ns), rr(ns, -8192);
    for (size_t i = 0; i < ns; i++) ri[i] = (int)r.u(8);
    if (level == 7) for (size_t i = 0; i < ns; i++) ext[i] = (int)r.u(4);
    for (size_t i = 0; i < ns; i++) rm[i] = (int)r.u(10);
    if (level == 7) for (size_t i = 0; i < ns; i++) rr[i] = (int)r.s(14);
    o.sats.resize(ns);
    for (size_t i = 0; i < ns; i++) {
        ObsSat& s = o.sats[i];
        s.prn = sats[i];
        s.roughRangeM = ri[i] == 255 ? kNaN : ((double)ri[i] + rm[i] / 1024.0) * (kC / 1000.0);
        s.roughRateMps = (level == 7 && rr[i] != -8192) ? (double)rr[i] : kNaN;
        s.extInfo = level == 7 ? ext[i] : -1;
        if (sys == Sys::GLO && level == 7 && ext[i] <= 13) s.glonassChannel = ext[i] - 7;
    }
    std::vector<int64_t> fpr(nc), fph(nc), fpd(nc, -16384);
    std::vector<int> lock(nc), half(nc), cnr(nc);
    for (size_t c = 0; c < nc; c++) fpr[c] = level == 7 ? r.s(20) : r.s(15);
    for (size_t c = 0; c < nc; c++) fph[c] = level == 7 ? r.s(24) : r.s(22);
    for (size_t c = 0; c < nc; c++) lock[c] = (int)r.u(level == 7 ? 10 : 4);
    for (size_t c = 0; c < nc; c++) half[c] = (int)r.u(1);
    for (size_t c = 0; c < nc; c++) cnr[c] = (int)r.u(level == 7 ? 10 : 6);
    if (level == 7) for (size_t c = 0; c < nc; c++) fpd[c] = r.s(15);
    if (r.bad) return false;

    const double kms = kC / 1000.0;   // metres per millisecond of light travel
    const int64_t badPr = level == 7 ? -524288 : -16384, badPh = level == 7 ? -8388608 : -2097152;
    for (size_t c = 0; c < nc; c++) {
        ObsSat& s = o.sats[(size_t)cells[c].first];
        ObsSignal g;
        g.sigId = (uint8_t)sigs[(size_t)cells[c].second];
        msmSignal(sys, g.sigId, g.code, g.freqHz, s.glonassChannel);
        const bool roughOk = !std::isnan(s.roughRangeM);
        const double roughMs = s.roughRangeM / kms;
        g.pseudorangeM = (roughOk && fpr[c] != badPr) ? s.roughRangeM + sc(fpr[c], level == 7 ? -29 : -24) * kms : kNaN;
        g.phaseRangeM = (roughOk && fph[c] != badPh) ? (roughMs + sc(fph[c], level == 7 ? -31 : -29)) * kms : kNaN;
        g.carrierCycles = (g.freqHz > 0 && !std::isnan(g.phaseRangeM)) ? g.phaseRangeM * g.freqHz / kC : kNaN;
        g.rangeRateMps = kNaN; g.dopplerHz = kNaN;
        if (level == 7 && !std::isnan(s.roughRateMps) && fpd[c] != -16384) {
            g.rangeRateMps = s.roughRateMps + (double)fpd[c] * 1e-4;
            if (g.freqHz > 0) g.dopplerHz = -g.rangeRateMps * g.freqHz / kC;
        }
        g.lockMs = level == 7 ? lockTimeMs7(lock[c]) : lockTimeMs4(lock[c]);
        g.cn0 = level == 7 ? (double)cnr[c] / 16.0 : (double)cnr[c];
        g.halfCycle = half[c] != 0;
        s.sig.push_back(g);
    }
    m.kind = MsgKind::Obs;
    return true;
}
} // namespace

bool decodePayload(const uint8_t* p, size_t n, Message& out) {
    if (n < 2) return false;
    Rd r(p, n);
    const int type = (int)((p[0] << 4) | (p[1] >> 4));
    out = Message{};
    out.type = type;
    Sys sys; int level;
    bool ok = false;
    switch (type) {
        case 1005: case 1006: if (n * 8 >= (type == 1005 ? 152u : 168u)) ok = decStation(r, out, type); break;
        case 1033: ok = decAntenna(r, out); break;
        case 1019: if (n * 8 >= 488) ok = decGps(r, out); break;
        case 1020: if (n * 8 >= 360) ok = decGlo(r, out); break;
        case 1042: if (n * 8 >= 511) ok = decBds(r, out); break;
        case 1046: if (n * 8 >= 504) ok = decGal(r, out); break;
        case 1230: ok = decBias(r, out); break;
        default:
            if (msmInfo(type, sys, level)) ok = decMsm(r, out, type, sys, level);
            break;
    }
    return ok;
}

void Decoder::feed(const uint8_t* d, size_t n, std::vector<Message>& out) {
    st_.bytes += n;
    buf_.insert(buf_.end(), d, d + n);
    size_t i = 0;
    while (true) {
        while (i < buf_.size() && buf_[i] != 0xD3) { i++; st_.skippedBytes++; }
        if (buf_.size() - i < 3) break;
        if (buf_[i + 1] & 0xFC) { i++; st_.skippedBytes++; continue; }          // the six reserved bits are zero
        const size_t len = ((size_t)(buf_[i + 1] & 3) << 8) | buf_[i + 2], total = len + 6;
        if (buf_.size() - i < total) break;
        const uint8_t* f = buf_.data() + i;
        const uint32_t want = ((uint32_t)f[total - 3] << 16) | ((uint32_t)f[total - 2] << 8) | f[total - 1];
        if (crc24q(f, total - 3) != want) { st_.crcErrors++; i++; st_.skippedBytes++; continue; }
        st_.frames++;
        Message m;
        if (len < 2) st_.badPayload++;
        else {
            const int type = (f[3] << 4) | (f[4] >> 4);
            Sys sy; int lv;
            const bool known = type == 1005 || type == 1006 || type == 1033 || type == 1019 || type == 1020 || type == 1042 || type == 1046 || type == 1230 || msmInfo(type, sy, lv);
            if (!known) st_.unhandled++;
            else if (decodePayload(f + 3, len, m)) { st_.decoded++; out.push_back(std::move(m)); }
            else st_.badPayload++;
        }
        i += total;
    }
    buf_.erase(buf_.begin(), buf_.begin() + (std::ptrdiff_t)i);
}

} // namespace dect2::rtcm

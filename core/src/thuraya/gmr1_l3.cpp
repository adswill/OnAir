// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// GMR-1 layer 3: system information, CCCH messages, cell broadcast, dedicated signalling names. See gmr1_l3.h for the sources.
#include "dect2/thuraya/gmr1_l3.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace dect2::gmr1 {

namespace {

// bit reader, first bit = most significant bit of the first octet (compact notation, GMR-1 04.007 annex B)
struct Br {
    const uint8_t* b; int n, pos = 0;
    Br(const uint8_t* p, int bits, int start = 0) : b(p), n(bits), pos(start) {}
    unsigned u(int w) {
        unsigned v = 0;
        for (int i = 0; i < w; i++, pos++) v = (v << 1) | (pos < n ? (unsigned)((b[pos >> 3] >> (7 - (pos & 7))) & 1) : 0u);
        return v;
    }
    int s(int w) { const unsigned v = u(w); return (v & (1u << (w - 1))) ? (int)v - (1 << w) : (int)v; }
    std::string bits(int w) { std::string r; for (int i = 0; i < w; i++) r.push_back(u(1) ? '1' : '0'); return r; }
};

struct Sbr {   // the same over a '0'/'1' string
    const std::string& s; size_t pos = 0;
    explicit Sbr(const std::string& str) : s(str) {}
    bool more(int w) const { return pos + (size_t)w <= s.size(); }
    unsigned u(int w) { unsigned v = 0; for (int i = 0; i < w; i++) v = (v << 1) | (pos < s.size() && s[pos++] == '1' ? 1u : 0u); return v; }
};

double lonEast(double westDeg) {
    double e = -westDeg;
    while (e <= -180) e += 360;
    while (e > 180) e -= 360;
    return e;
}

// 4.2.2.1.4.1: sorted list of differences with prefixes 00 / 01 / 10 / 110 / 111
std::vector<int> diffList(const std::string& bits, int count) {
    std::vector<int> out;
    Sbr r(bits);
    int prev = 0;
    while ((int)out.size() < count && r.more(2)) {
        int d;
        const unsigned p = r.u(2);
        if (p == 0) d = 1 + (int)r.u(4);
        else if (p == 1) d = 17 + (int)r.u(5);
        else if (p == 2) d = 49 + (int)r.u(6);
        else d = r.u(1) == 0 ? 113 + (int)r.u(7) : 241 + (int)r.u(10);
        prev += d;
        if (prev > 1087) break;
        out.push_back(prev);
    }
    return out;
}

void readNeighbour(Br& r, Neighbour& nb) {
    const int a = (int)r.u(11), stn = (int)r.u(5), rel = (int)r.u(3);
    if (a == 2047 && stn == 31 && rel == 7) { nb.arfcn = -1; return; }
    nb.arfcn = a; nb.bcchStn = stn; nb.relFrame = rel;
}

void decodeLai(const uint8_t* o, int& mcc, int& mnc, int& lac) {
    const int m1 = o[0] & 15, m2 = o[0] >> 4, m3 = o[1] & 15, n3 = o[1] >> 4, n1 = o[2] & 15, n2 = o[2] >> 4;
    mcc = m1 * 100 + m2 * 10 + m3;
    mnc = n3 == 15 ? n1 * 10 + n2 : n1 * 100 + n2 * 10 + n3;
    lac = (o[3] << 8) | o[4];
}

enum Seg { S1A, S2A, S2B, S3A, S3B, S3C, S3D, S3E, S3F, S3G, S3H, S3I, S3J, S4A, S4B, S4C, S4D, S4E, S4F, SCount };
const char* kSegNames[SCount] = {"1A", "2A", "2B", "3A", "3B", "3C", "3D", "3E", "3F", "3G", "3H", "3I", "3J", "4A", "4B", "4C", "4D", "4E", "4F"};

void finishLists(SystemInfo& si) {
    if (si.nCcch > 0) {
        std::string all = si.ccchBits[0] + si.ccchBits[1] + si.ccchBits[2];
        si.ccchList = diffList(all, si.nCcch);
    }
    if (si.nAgch > 0) {
        std::string all = si.agchBits[0] + si.agchBits[1] + si.agchBits[2];
        si.agchList = diffList(all, si.nAgch);
    }
    if (si.nBcchFull > 0) {
        std::string all;
        for (auto& p : si.bcchFullBits) all += p;
        si.bcchFullList = diffList(all, si.nBcchFull);
    }
    if (si.nConcurrent > 0 && !si.concBits[0].empty()) {
        Sbr r(si.concBits[0] + si.concBits[1]);
        ConcurrentBcch prev{0, si.satId, si.mcc, si.mnc};
        si.concurrent.clear();
        for (int i = 0; i < si.nConcurrent && r.more(14); i++) {
            const unsigned h = r.u(3);
            ConcurrentBcch c = prev;
            if (h & 1) c.satId = (int)r.u(2);
            c.arfcn = (int)r.u(11);
            if (h & 2) c.mcc = (int)r.u(10);
            if (h & 4) c.mnc = (int)r.u(7);
            si.concurrent.push_back(c);
            prev = c;
        }
    }
}

std::string gsm7(const uint8_t* o, int nOct, int nChars) {
    // GSM 03.38 default alphabet, UTF-8 (0x1B, the escape, shown as a space)
    static const char* const tab[128] = {
        "@", "\u00A3", "$", "\u00A5", "\u00E8", "\u00E9", "\u00F9", "\u00EC", "\u00F2", "\u00C7", "\n", "\u00D8", "\u00F8", "\r", "\u00C5", "\u00E5",
        "\u0394", "_", "\u03A6", "\u0393", "\u039B", "\u03A9", "\u03A0", "\u03A8", "\u03A3", "\u0398", "\u039E", " ", "\u00C6", "\u00E6", "\u00DF", "\u00C9",
        " ", "!", "\"", "#", "\u00A4", "%", "&", "'", "(", ")", "*", "+", ",", "-", ".", "/",
        "0", "1", "2", "3", "4", "5", "6", "7", "8", "9", ":", ";", "<", "=", ">", "?",
        "\u00A1", "A", "B", "C", "D", "E", "F", "G", "H", "I", "J", "K", "L", "M", "N", "O",
        "P", "Q", "R", "S", "T", "U", "V", "W", "X", "Y", "Z", "\u00C4", "\u00D6", "\u00D1", "\u00DC", "\u00A7",
        "\u00BF", "a", "b", "c", "d", "e", "f", "g", "h", "i", "j", "k", "l", "m", "n", "o",
        "p", "q", "r", "s", "t", "u", "v", "w", "x", "y", "z", "\u00E4", "\u00F6", "\u00F1", "\u00FC", "\u00E0"};
    std::string out;
    for (int i = 0; i < nChars; i++) {
        const int bit = i * 7;
        const int byte = bit / 8, sh = bit % 8;
        if (byte >= nOct) break;
        unsigned v = (unsigned)o[byte] >> sh;
        if (sh > 1 && byte + 1 < nOct) v |= (unsigned)o[byte + 1] << (8 - sh);
        out += tab[v & 0x7F];
    }
    while (!out.empty() && (out.back() == '\r' || out.back() == '\n' || out.back() == ' ')) out.pop_back();
    return out;
}

} // namespace

const char* segmentName(int idx) { return idx >= 0 && idx < SCount ? kSegNames[idx] : "?"; }

int frameNumber(const SystemInfo& si) {
    if (!si.has2A) return -1;
    return si.superframe * 64 + si.multiframe * 16 + si.mffnHigh * 8 + (2 + si.sirfnDelay) % 8;
}

bool parseBcch(const uint8_t* b, SystemInfo& si) {
    Br r(b, 192);
    if (r.u(4) != 0) return false;   // protocol version "0000"
    const bool type1 = r.u(1) == 1;
    const int rand = (int)r.u(2);
    r.u(1);
    si.blocks++;
    si.block2A = false;
    si.unknownSegment.clear();
    if (type1) {
        static const int rp[4] = {7, 15, 23, 31};
        si.randomisationFrames = rp[rand];
        // segment 1A
        si.class2Version = (int)r.u(3); si.class3Version = (int)r.u(4);
        si.frameTsOffset = (int)r.u(5); si.symbolOffset = r.s(6); si.freqOffsetHz = r.s(8) * 5;
        si.maxRetrans = (int)r.u(2); si.accessClasses = (int)r.u(16); si.cellBarred = r.u(1);
        si.reselHystDb = r.u(4) * 0.5; r.u(1); si.priorityAccess = r.u(1);
        si.gbchPresent = r.u(1); si.testCell = r.u(1); r.u(11);
        si.has1A = true; si.segmentsSeen |= 1u << S1A;
    }
    const int segBits = type1 ? 120 : 184;
    const bool bis = type1;
    const int segStart = r.pos;
    // header: class 2 "10" + 4, class 3 "0" + 4, class 4 "110" + 4
    const unsigned c1 = r.u(1);
    if (c1 == 0) {
        const unsigned st = r.u(4);
        switch (st) {
        case 0: {   // 3A
            uint8_t lai[5];
            for (auto& o : lai) o = (uint8_t)r.u(8);
            decodeLai(lai, si.mcc, si.mnc, si.lac);
            si.satId = (int)r.u(2); si.systemId = (int)r.u(4);
            si.satLat = r.s(8) * 0.1; si.satLonEast = lonEast(r.u(12) * 0.1); si.satRadiusKm = 42162.0 + r.s(16) * 0.005;
            si.beamLat = r.s(11) * 0.1; si.beamLonEast = lonEast(r.u(12) * 0.1);
            si.reselTimerMin = (int)r.u(6) * 4;
            si.has3A = true; si.segmentsSeen |= 1u << S3A;
            break;
        }
        case 1:   // 3B / 3Bbis
            si.nConcurrent = (int)r.u(4);
            si.concBits[0] = r.bits(bis ? 91 : 155);
            si.sbMask = (int)r.u(8); si.implicitDetachMin = (int)r.u(12) * 6;
            si.segmentsSeen |= 1u << S3B;
            break;
        case 2: si.nCcch = (int)r.u(5); si.ccchBits[0] = r.bits(82); si.segmentsSeen |= 1u << S3C; break;
        case 3: si.ccchBits[1] = r.bits(82); si.segmentsSeen |= 1u << S3D; break;
        case 4:   // 3E / 3Ebis
            si.concBits[1] = r.bits(bis ? 50 : 61);
            if (!bis) si.ccchBits[2] = r.bits(70);
            si.segmentsSeen |= 1u << S3E;
            break;
        case 5: si.nAgch = (int)r.u(5); si.agchBits[0] = r.bits(82); si.segmentsSeen |= 1u << S3F; break;
        case 6: si.agchBits[1] = r.bits(bis ? 32 : 70); si.segmentsSeen |= 1u << S3G; break;
        case 7: si.agchBits[2] = r.bits(82); si.segmentsSeen |= 1u << S3H; break;
        case 9: {   // 3I
            r.u(2);
            si.cbchConfig = (int)r.u(4); si.cbchArfcn = (int)r.u(11); si.cbchTs = (int)r.u(5);
            si.pauseTimeSec = r.u(8) * 0.1; si.rachAccessTimerSec = r.u(8) * 0.1;
            si.alertTimerSec = (int)r.u(8); si.pageTimerSec = (int)r.u(8); si.almanacOnPch = r.u(1);
            si.periodicLuMin = (int)r.u(8) * 6; si.dualModeHoldMin = (int)r.u(3) * 15;
            si.rachPositionTimerSec = r.u(8) * 0.1; si.gpsUpdateTimerMin = (int)r.u(8) * 3; si.gpsUpdateDistKm = (int)r.u(8);
            si.gpsPositionAgeMin = (int)r.u(8) * 6; si.pageGpsPositionAgeMin = (int)r.u(8) * 6; r.u(1);
            si.positionReporting = (int)r.u(2);
            si.has3I = true; si.segmentsSeen |= 1u << S3I;
            break;
        }
        case 10: {   // 3J / 3Jbis
            si.neighbours.resize(6);
            for (auto& nb : si.neighbours) { nb.latOff = r.s(9) * 0.1; nb.lonOff = -r.s(9) * 0.1; nb.posKnown = true; }
            si.segmentsSeen |= 1u << S3J;
            break;
        }
        default: si.unknownSegment = "class 3 segment type " + std::to_string(st); return true;
        }
    } else if (r.u(1) == 0) {   // "10": class 2
        const unsigned st = r.u(4);
        si.neighbours.resize(6);
        if (st == 0) {
            si.class4Version = (int)r.u(3);
            si.sirfnDelay = (int)r.u(4); si.bcchStn = (int)r.u(5); si.superframe = (int)r.u(13); si.multiframe = (int)r.u(2); si.mffnHigh = (int)r.u(1);
            si.rxlevSelectMinDb = r.u(5) * 0.5; si.sbSelectionPowerDb = r.u(4) * 0.5;
            si.pchConfig = (int)r.u(2); si.bachConfig = (int)r.u(8); si.rachTsOffset = (int)r.u(5); si.nPageOccurrences = (int)r.u(2);
            si.imsiAttach = r.u(1); si.ecsc = r.u(1); si.siUpdate = r.u(1);
            const int n = bis ? 1 : 3;
            for (int i = 0; i < n; i++) readNeighbour(r, si.neighbours[(size_t)i]);
            si.has2A = true; si.block2A = true; si.hasNeighbours = true; si.segmentsSeen |= 1u << S2A;
        } else if (st == 1) {
            const int first = bis ? 1 : 3, n = bis ? 5 : 3;
            for (int i = 0; i < n; i++) readNeighbour(r, si.neighbours[(size_t)(first + i)]);
            si.hasNeighbours = true; si.segmentsSeen |= 1u << S2B;
        } else si.unknownSegment = "class 2 segment type " + std::to_string(st);
    } else if (r.u(1) == 0) {   // "110": class 4
        const unsigned st = r.u(4);
        switch (st) {
        case 0: si.radioLinkTimeout = (int)r.u(8); si.segmentsSeen |= 1u << S4A; break;
        case 1: si.nBcchFull = (int)r.u(6); si.bcchFullBits[0] = r.bits(60); si.segmentsSeen |= 1u << S4B; break;
        case 2: {
            static const char* nm[] = {"HHT SQT", "HHT data SQT", "VT SQT", "VT data SQT", "FT SQT", "FT data SQT"};
            si.powerControl.clear();
            for (auto* s : nm) si.powerControl.push_back({s, (int)r.u(7)});
            for (auto* s : {"PANinit", "PANmin", "PANmax"}) si.powerControl.push_back({s, (int)r.u(6)});
            for (auto* s : {"GainUp", "GainDn", "Olthresh", "OlupGain", "OldnGain", "VarUp", "VarDn", "SQIfactor"}) si.powerControl.push_back({s, (int)r.u(5)});
            for (auto* s : {"Mestep", "LQI-n1", "LQI-n2"}) si.powerControl.push_back({s, (int)r.u(4)});
            si.hasPowerControl = true; si.segmentsSeen |= 1u << S4C;
            break;
        }
        case 3: si.bcchFullBits[1] = r.bits(60); si.segmentsSeen |= 1u << S4D; break;
        case 4: si.bcchFullBits[2] = r.bits(60); si.segmentsSeen |= 1u << S4E; break;
        case 5: si.bcchFullBits[3] = r.bits(60); si.segmentsSeen |= 1u << S4F; break;
        default: si.unknownSegment = "class 4 segment type " + std::to_string(st); break;
        }
    } else si.unknownSegment = "segment class \"111\" (not decoded)";
    (void)segStart; (void)segBits;
    finishLists(si);
    return true;
}

// where a BCCH block's segment sits, and its name ("3A", "2B", "4C"...; "1A" is the header part of a type 1 block)
std::string bcchSegment(const uint8_t* b, bool& type1, int& start, int& len) {
    Br r(b, 192);
    r.u(4);
    type1 = r.u(1) == 1;
    start = type1 ? 72 : 8;
    len = type1 ? 120 : 184;
    r.pos = start;
    if (r.u(1) == 0) return "3" + std::string(1, (char)('A' + r.u(4)));
    if (r.u(1) == 0) return "2" + std::string(1, (char)('A' + r.u(4)));
    if (r.u(1) == 0) return "4" + std::string(1, (char)('A' + r.u(4)));
    return "class 111";
}

// ---- CCCH ----
const char* rrMessageName(int t) {
    switch (t) {
    case 0x3F: return "IMMEDIATE ASSIGNMENT";
    case 0x3A: return "IMMEDIATE ASSIGNMENT REJECT TYPE 1";
    case 0x3B: return "IMMEDIATE ASSIGNMENT REJECT TYPE 2";
    case 0x3E: return "EXTENDED IMMEDIATE ASSIGNMENT";
    case 0x3C: return "EXTENDED IMMEDIATE ASSIGNMENT REJECT";   // (0 0 1 1 1 0 1 1 would clash; the table's "0 1 1" row)
    case 0x39: return "POSITION VERIFICATION NOTIFY";
    case 0x35: return "CIPHERING MODE COMMAND";
    case 0x32: return "CIPHERING MODE COMPLETE";
    case 0x2E: return "ASSIGNMENT COMMAND 1";
    case 0x2A: return "ASSIGNMENT COMMAND 2";
    case 0x29: return "ASSIGNMENT COMPLETE";
    case 0x2F: return "ASSIGNMENT FAILURE";
    case 0x2B: return "HANDOVER COMMAND";
    case 0x2C: return "HANDOVER COMPLETE";
    case 0x0D: return "CHANNEL RELEASE";
    case 0x0E: return "TtT SIGNALLING LINK FAILURE";
    case 0x21: return "PAGING REQUEST TYPE 1";
    case 0x22: return "PAGING REQUEST TYPE 2";
    case 0x24: return "PAGING REQUEST TYPE 3";
    case 0x27: return "PAGING RESPONSE";
    case 0x10: return "CHANNEL MODE MODIFY";
    case 0x12: return "RR STATUS";
    case 0x17: return "CHANNEL MODE MODIFY ACKNOWLEDGE";
    case 0x16: return "CLASSMARK CHANGE";
    case 0x13: return "CLASSMARK ENQUIRY";
    case 0x14: return "POSITION UPDATE REQUEST";
    case 0x15: return "POSITION UPDATE ACCEPT";
    case 0x11: return "LINK CORRECTION";
    case 0x01: return "POWER CONTROL PARAMETERS UPDATE";
    case 0x02: return "GUARD TIME VIOLATION";
    case 0x04: return "EXTENDED CHANNEL REQUEST";
    case 0x40: return "INFORMATION REQUEST";
    case 0x41: return "INFORMATION RESPONSE POSITION";
    case 0x42: return "INFORMATION RESPONSE VERSION";
    case 0x43: return "INFORMATION RESPONSE SPOT BEAM SELECTION";
    case 0x44: return "INFORMATION RESPONSE POWER CONTROL";
    case 0x45: return "INFORMATION RESPONSE VENDOR SPECIFIC";
    case 0x46: return "INFORMATION RESPONSE CURRENT BEAM";
    case 0x4F: return "INFORMATION RESPONSE ERROR";
    default: return nullptr;
    }
}

const char* chanTypeName(int t) {
    switch (t) {
    case 1: return "TCH3 (voice)";
    case 3: return "TCH3 (voice), half-symbol offset";
    case 6: return "TCH6 (data)";
    case 7: return "TCH6 (data), half-symbol offset";
    case 4: return "TCH9 (data)";
    case 5: return "TCH9 (data), half-symbol offset";
    case 13: return "SDCCH (frames xx00)";
    case 14: return "SDCCH (frames xx01)";
    case 15: return "SDCCH (frames xx10)";
    case 16: return "SDCCH (frames xx11)";
    default: return "reserved";
    }
}

static const char* estCauseGroup(int g) {
    switch (g) {
    case 0: return "group 0";
    default: { static char b[8][12]; snprintf(b[g & 7], sizeof b[0], "group %d", g & 7); return b[g & 7]; }
    }
}

const char* rejectCauseName(int c) {
    switch (c) {
    case 0x00: return "lack of resources";
    case 0x11: return "invalid position for the selected location area";
    case 0x12: return "invalid position for the selected spot beam";
    case 0x13: return "invalid position";
    case 0x15: return "position too old";
    case 0x16: return "invalid position for the service provider";
    case 0x17: return "redirect to a new satellite";
    case 0x3F: return "reported position acceptable";
    default: return "reserved cause";
    }
}

CcchMessage parseCcch(const uint8_t* o) {
    CcchMessage m;
    // L2 pseudo length (bits 8..3, bits 2..1 = 01), then skip indicator / protocol discriminator 0110 (RR), then the message type
    if ((o[0] & 3) != 1) return m;
    const int l2len = o[0] >> 2;
    if ((o[1] & 0x0F) != 6 || l2len < 2 || l2len > 23) return m;
    m.type = o[2] & 0x7F;
    const char* nm = rrMessageName(m.type);
    if (!nm) return m;
    m.valid = true;
    m.name = nm;
    char b[256];
    switch (m.type) {
    case 0x21: m.pagedTerminals = 2; m.text = "paging: up to 2 terminals (identities not shown)"; break;
    case 0x22: case 0x24: {
        // page mode (octet 4 bits 1-2) and the TMSI availability mask (bits 5-8): a slot whose bit is 0 holds a GPS almanac word (5 octets)
        // instead of a TMSI (4 octets, never read here). Type 2 has two such slots and a third identity, type 3 four slots.
        const int slots = m.type == 0x22 ? 2 : 4;
        int p = 4, ids = m.type == 0x22 ? 1 : 0;
        for (int k = 0; k < slots; k++) {
            if ((o[3] >> (4 + k)) & 1) { ids++; p += 4; continue; }
            if (p + 5 > 24) break;
            const uint8_t* w = o + p;
            if ((w[0] >> 3) >= 1 && (w[0] >> 3) <= 25 && (w[4] & 0x3F) == 0) m.almanacWords.emplace_back(w, w + 5);
            p += 5;
        }
        m.pagedTerminals = ids;
        snprintf(b, sizeof b, "paging: %d terminal%s (identities not shown)%s", ids, ids == 1 ? "" : "s",
                 m.almanacWords.empty() ? "" : (", " + std::to_string(m.almanacWords.size()) + " GPS almanac word" + (m.almanacWords.size() > 1 ? "s" : "")).c_str());
        m.text = b;
        break;
    }
    case 0x3F: {
        // MES information flag (octet 4), request reference 1 (3 octets incl. IEI-less V: 2 octets per table: cause group / RA info / FN),
        // GPS discriminator (2, not shown), channel description (4), timing offset (2), frequency offset (2)
        const int flag = o[3];
        const int rr0 = o[4], rr1 = o[5];
        int p = 6;
        const int ab = flag & 3;              // 11.5.2.44: 00 / 01 channel assigned, 10 extended channel request required, 11 pause timer
        const int others = ((flag >> 4) & 1) + ((flag >> 5) & 1) + ((flag >> 6) & 1);
        if (ab == 3) {
            snprintf(b, sizeof b, "pause timer indication (no channel), %d other terminals answered", others);
            m.text = b;
            break;
        }
        if (ab != 2) p += 2;                  // the GPS discriminator (not shown)
        const int kab = o[p] >> 2;
        const int rxtn = ((o[p] & 3) << 3) | (o[p + 1] >> 5);
        const int arfcn = ((o[p + 1] & 0x1F) << 6) | (o[p + 2] >> 2);
        const int txtn = ((o[p + 2] & 3) << 3) | (o[p + 3] >> 5);
        const int ct = o[p + 3] & 0x1F;
        const int toRaw = ((o[p + 4] & 0x7F) << 8) | o[p + 5];
        const int to = (toRaw & 0x4000) ? toRaw - 0x8000 : toRaw;
        const bool toValid = o[p + 4] & 0x80;
        const int foRaw = ((o[p + 6] & 0x7F) << 5) | (o[p + 7] >> 3);
        const int fo = (foRaw & 0x800) ? foRaw - 0x1000 : foRaw;
        const bool foValid = o[p + 6] & 0x80;
        m.assignArfcn = arfcn; m.assignRxTn = rxtn; m.assignChanType = ct; m.kabLocation = kab;
        m.chanTypeName = chanTypeName(ct);
        snprintf(b, sizeof b, "%s on carrier %d (%.5f MHz), receive slot %d, transmit slot %d%s%s; request %s, frame %d",
                 m.chanTypeName.c_str(), arfcn, (1525.0e6 + 31250.0 * arfcn) / 1e6, rxtn, txtn,
                 toValid ? (std::string(", timing offset ") + std::to_string(to) + " Ts/40").c_str() : "",
                 foValid ? (std::string(", frequency offset ") + std::to_string(fo) + " Hz").c_str() : "",
                 estCauseGroup(rr0 >> 5), ((rr0 & 0x1F) << 8 | rr1) & 0x7FF);
        m.text = b;
        break;
    }
    case 0x3A: case 0x3B: {
        // 10.1.20.1 / 10.1.20.2: request reference (2), GPS discriminator (2, a hash of the terminal's reported position: never shown),
        // reject cause (11.5.2.56: cause in bits 8-3, "BCCH carrier present" in bit 1), then for type 1 the wait indication (only with
        // "lack of resources"), the other three terminals' references and waits, the idle mode position update information, and when
        // redirected a BCCH carrier and an MSC id. Type 2 has a country / region name instead (from the reported position: counted only).
        const int c = o[7] >> 2;
        const bool bcch = o[7] & 1;
        m.rejectCause = c;
        std::string s = std::string("access refused: ") + rejectCauseName(c);
        int p = 8;
        if (m.type == 0x3A) {
            if (c == 0) { snprintf(b, sizeof b, ", wait %d s", o[8]); s += b; p = 9; }
            // the other terminals' parts are mandatory in the table; the L2 pseudo length says whether they are there
            const int fixed = 2 + 2 + 2 + 1 + (c == 0) + 2 + (bcch ? 2 : 0) + (c == 0x17 ? 1 : 0);
            if (l2len >= fixed + 9) p += 9;
            if (p + 2 <= 24) {
                const int dist = o[p] >> 1, tmr = o[p + 1];
                if (!(o[p] & 1) && (dist || tmr)) { snprintf(b, sizeof b, "; position updates every %d min or %d km", tmr, dist); s += b; m.posTimerMin = tmr; m.posDistKm = dist; }
                p += 2;
            }
            if (bcch && p + 2 <= 24) {
                const int arfcn = (o[p] << 3) | (o[p + 1] >> 5);
                const bool other = (o[p + 1] >> 4) & 1, resel = (o[p + 1] >> 3) & 1;
                snprintf(b, sizeof b, "; go to broadcast carrier %d (%.5f MHz) on %s%s", arfcn, (1525.0e6 + 31250.0 * arfcn) / 1e6,
                         other ? "another satellite" : "this satellite", resel ? ", reselect spot beam" : "");
                s += b; m.redirectArfcn = arfcn; m.redirectOtherSat = other;
                p += 2;
            }
            if (c == 0x17 && p < 24) { snprintf(b, sizeof b, ", switching centre (MSC) %d", o[p] >> 2); s += b; m.redirectMsc = o[p] >> 2; }
        } else {
            if (p + 2 <= 24) {
                const int dist = o[p] >> 1, tmr = o[p + 1];
                if (!(o[p] & 1) && (dist || tmr)) { snprintf(b, sizeof b, "; position updates every %d min or %d km", tmr, dist); s += b; m.posTimerMin = tmr; m.posDistKm = dist; }
            }
            if (((o[10] >> 4) & 0xF) == 2) { s += "; a country / region name was sent (not shown)"; m.regionText = true; }
        }
        m.text = s;
        break;
    }
    case 0x39: {
        // 10.1.20.4: the network can serve the terminal at the position it reported (request reference, GPS discriminator, then the
        // country / region name from that position: counted only, never shown)
        m.rejectCause = 0x3F;
        m.text = "position accepted: the terminal may use the network where it is";
        if (((o[7] >> 4) & 0xF) == 2) { m.text += " (a country / region name was sent, not shown)"; m.regionText = true; }
        if (l2len > 2 + 2 + 2 + 11 && o[18] == 0x78) {
            const int dist = o[19] >> 1, tmr = o[20];
            if (!(o[19] & 1) && (dist || tmr)) { snprintf(b, sizeof b, "; position updates every %d min or %d km", tmr, dist); m.text += b; m.posTimerMin = tmr; m.posDistKm = dist; }
        }
        break;
    }
    default: m.text = ""; break;
    }
    return m;
}

bool CbchAssembler::push(const uint8_t* o, CbchPage& out, double tSec) {
    // block type (GSM 04.12): bits 7-6 LPD = 01, bit 5 last block, bits 4-1 sequence number 0 .. 3
    const int seq = o[0] & 0x0F;
    if (((o[0] >> 5) & 3) != 1 || seq > 3) return false;
    if (tSec >= 0) {
        if (tSec - last_ > 1.5) have_ = 0;
        last_ = tSec;
    }
    if (seq == 0) have_ = 0;
    if (seq != have_) { have_ = 0; return false; }
    std::memcpy(buf_ + seq * 22, o + 1, 22);
    have_++;
    if (have_ < 4) return false;
    have_ = 0;
    out = CbchPage();
    out.serial = (buf_[0] << 8) | buf_[1];
    out.messageId = (buf_[2] << 8) | buf_[3];
    out.dcs = buf_[4];
    out.page = buf_[5] >> 4; out.pages = buf_[5] & 15;
    if ((out.dcs & 0xF0) == 0x00 || (out.dcs & 0xF0) == 0x10 || (out.dcs & 0xF0) == 0x20 || (out.dcs & 0xF0) == 0x30)
        out.text = gsm7(buf_ + 6, 82, 93);
    else {
        // 8-bit / UCS2: show printable octets
        for (int i = 6; i < 88; i++) out.text.push_back(buf_[i] >= 0x20 && buf_[i] < 0x7F ? (char)buf_[i] : '.');
    }
    out.complete = true;
    return true;
}

// ---- dedicated channels (LAPSat, GMR-1 04.006 clause 5, format type A) ----
static const char* mmName(int t) {
    switch (t & 0x3F) {
    case 0x01: return "IMSI DETACH INDICATION"; case 0x02: return "LOCATION UPDATING ACCEPT"; case 0x04: return "LOCATION UPDATING REJECT";
    case 0x08: return "LOCATION UPDATING REQUEST"; case 0x11: return "AUTHENTICATION REJECT"; case 0x12: return "AUTHENTICATION REQUEST";
    case 0x14: return "AUTHENTICATION RESPONSE"; case 0x18: return "IDENTITY REQUEST"; case 0x19: return "IDENTITY RESPONSE";
    case 0x1A: return "TMSI REALLOCATION COMMAND"; case 0x1B: return "TMSI REALLOCATION COMPLETE"; case 0x21: return "CM SERVICE ACCEPT";
    case 0x22: return "CM SERVICE REJECT"; case 0x23: return "CM SERVICE ABORT"; case 0x24: return "CM SERVICE REQUEST";
    case 0x29: return "ABORT"; case 0x31: return "MM STATUS"; case 0x32: return "MM INFORMATION";
    default: return nullptr;
    }
}

static const char* ccName(int t) {
    switch (t & 0x3F) {
    case 0x01: return "ALERTING"; case 0x02: return "CALL PROCEEDING"; case 0x03: return "PROGRESS"; case 0x05: return "SETUP";
    case 0x07: return "CONNECT"; case 0x08: return "CALL CONFIRMED"; case 0x0E: return "EMERGENCY SETUP"; case 0x0F: return "CONNECT ACKNOWLEDGE";
    case 0x10: return "USER INFORMATION"; case 0x17: return "MODIFY"; case 0x1F: return "MODIFY COMPLETE"; case 0x25: return "DISCONNECT";
    case 0x2A: return "RELEASE COMPLETE"; case 0x2D: return "RELEASE"; case 0x31: return "STOP DTMF"; case 0x35: return "START DTMF";
    case 0x34: return "STATUS ENQUIRY"; case 0x3D: return "STATUS"; case 0x3E: return "NOTIFY"; case 0x3A: return "FACILITY";
    default: return nullptr;
    }
}

static const char* causeName(int c) {
    switch (c) {
    case 1: return "unassigned number"; case 16: return "normal call clearing"; case 17: return "user busy";
    case 18: return "no user responding"; case 19: return "no answer"; case 21: return "call rejected"; case 22: return "number changed";
    case 27: return "destination out of order"; case 28: return "invalid number format"; case 31: return "normal, unspecified";
    case 34: return "no circuit available"; case 38: return "network out of order"; case 41: return "temporary failure";
    case 42: return "switching equipment congestion"; case 47: return "resource unavailable"; case 57: return "bearer capability not authorised";
    case 63: return "service not available"; case 65: return "bearer service not implemented"; case 102: return "recovery on timer expiry";
    case 111: return "protocol error"; case 127: return "interworking";
    default: return nullptr;
    }
}

std::string describeDcch(const std::vector<uint8_t>& o, int nBits) {
    char b[200];
    if (o.size() < 4) return "";
    const int addr = o[0];
    const int sapi = (addr >> 2) & 3, seg = (addr >> 4) & 1, lfi = (addr >> 7) & 1;
    const int ctrl = (o[1] << 4) | (o[2] >> 4);
    std::string kind;
    if ((ctrl & 1) == 0) kind = "I";
    else if ((ctrl & 3) == 1) kind = "S";
    else kind = "U";
    std::string s;
    snprintf(b, sizeof b, "LAPSat %s frame, SAPI %d%s", kind.c_str(), sapi, seg ? ", segment" : "");
    s = b;
    if (sapi == 3) return s + ": short message (content not shown)";
    if (kind != "I") {
        if (kind == "U") {
            const int u = ctrl & 0xEF;
            const char* un = u == 0x2F ? "SABM" : u == 0x63 ? "UA" : u == 0x43 ? "DISC" : u == 0x0F ? "DM" : u == 0x03 ? "UI" : nullptr;
            if (un) s += std::string(" (") + un + ")";
        }
        return s;
    }
    // information field: after the length octet when LFI is set; the last octet's two nibbles sit in octet 3 low and at the end
    size_t p = lfi ? 4 : 3;
    size_t len = lfi ? (size_t)o[3] : (size_t)(nBits / 8) - 3;
    if (p + 2 > o.size() || len < 2) return s;
    const int pd = o[p] & 0x0F, mt = o[p + 1];
    const char* nm = nullptr;
    const char* grp = "";
    if (pd == 6) { nm = rrMessageName(mt & 0x7F); grp = "RR"; }
    else if (pd == 5) { nm = mmName(mt); grp = "MM"; }
    else if (pd == 3) { nm = ccName(mt); grp = "CC"; }
    else if (pd == 0xB) { grp = "SS"; nm = "supplementary service"; }
    if (!nm) { snprintf(b, sizeof b, ": protocol %d message 0x%02X", pd, mt); return s + b; }
    s += std::string(": ") + grp + " " + nm;
    // causes (no identities, no numbers)
    if (pd == 3 && ((mt & 0x3F) == 0x25 || (mt & 0x3F) == 0x2D || (mt & 0x3F) == 0x2A) && p + 5 < o.size()) {
        size_t q = p + 2;
        if ((mt & 0x3F) != 0x25) { if (q < o.size() && o[q] == 0x08) q++; else return s; }
        if (q + 2 < o.size()) {
            const int clen = o[q];
            const int oct3 = o[q + 1];
            const int ci = (oct3 & 0x80) ? q + 2 : q + 3;
            if (clen >= 2 && (size_t)ci < o.size()) {
                const int c = o[(size_t)ci] & 0x7F;
                const char* cn = causeName(c);
                snprintf(b, sizeof b, ", cause %d%s%s", c, cn ? " " : "", cn ? cn : "");
                s += b;
            }
        }
    }
    if (pd == 5 && (mt & 0x3F) == 0x04 && p + 2 < o.size()) {
        snprintf(b, sizeof b, ", reject cause %d", o[p + 2]);
        s += b;
    }
    return s;
}

// ---- GBCH (04.008 clause 10.1.46): header escape 1, sequence 2, message number 5, then 100 bits of one of nine types (table 4.4) ----
namespace {
void gbchPosition(GpsSat& s) {
    if (!s.hasT8 || !s.hasT9) return;
    const double r = std::sqrt(s.x0 * s.x0 + s.y0 * s.y0 + s.z0 * s.z0);
    if (r < 1e6) return;
    s.posKnown = true;
    s.latDeg = std::asin(s.z0 / r) * 180 / 3.14159265358979;   // geocentric
    s.lonEastDeg = std::atan2(s.y0, s.x0) * 180 / 3.14159265358979;
    s.altKm = (r - 6371000.0) / 1000;
    s.speedKms = std::sqrt(s.vx0 * s.vx0 + s.vy0 * s.vy0 + s.vz0 * s.vz0) / 1000;
}
}

bool parseGbch(const uint8_t* o, GpsBroadcast& g) {
    uint8_t b[14];   // fields read most significant bit first, as in the other blocks; the half octet at the end: see halfHigh
    std::memcpy(b, o, 14);
    b[13] = g.halfHigh ? (uint8_t)(b[13] & 0xF0) : (uint8_t)(b[13] << 4);
    Br r(b, 108);
    if (r.u(1)) return false;   // escape: another (later) format
    const int seq = (int)r.u(2), msg = (int)r.u(5);
    // the last field of T2 (satellite 5) and T3 (satellite 11) is a Doppler: keep both readings of it
    auto lastDoppler = [&](int idx) {
        auto sx = [](int v) { return (v & 0x80 ? v - 256 : v) * 40.0; };
        g.dopLow[idx] = sx(((o[12] & 15) << 4) | (o[13] & 15)); g.dopHigh[idx] = sx(((o[12] & 15) << 4) | (o[13] >> 4)); g.dopPend[idx] = true;
    };
    // a Doppler of the same satellite in the middle of another message decides (both readings the same: nothing learnt)
    auto check = [&](int idx, double dop) {
        if (!g.dopPend[idx] || g.dopLow[idx] == g.dopHigh[idx]) return;
        g.dopPend[idx] = false;
        const bool lo = std::fabs(g.dopLow[idx] - dop) <= 80, hi = std::fabs(g.dopHigh[idx] - dop) <= 80;
        if (lo == hi) return;
        g.halfVotes[hi ? 1 : 0]++;
        const int a = g.halfVotes[1], b2 = g.halfVotes[0];
        if (!g.halfHigh && a >= 3 && a >= 3 * b2) g.halfHigh = true;
        else if (g.halfHigh && b2 >= 3 && b2 >= 3 * a) g.halfHigh = false;
    };
    if (msg == 1) lastDoppler(4);
    if (msg == 17) lastDoppler(10);
    if (g.sequence >= 0 && seq != g.sequence) {   // a new data set: the old satellite list no longer holds
        for (auto& s : g.sats) s = GpsSat{};
        g.messagesSeen = 0;
    }
    g.sequence = seq;
    g.blocks++;
    g.messagesSeen |= 1u << msg;
    auto vis = [&](int first, int n) { for (int i = 0; i < n; i++) g.sats[(first + i - 1) % 12].prn = (int)r.u(6); };
    auto dop = [&](int first, int n) {
        for (int i = 0; i < n; i++) { GpsSat& s = g.sats[(first + i - 1) % 12]; s.dopplerHz = r.s(8) * 40.0; s.hasDoppler = true; }
    };
    auto cph = [&](int first, int n) {
        for (int i = 0; i < n; i++) { GpsSat& s = g.sats[(first + i - 1) % 12]; s.codePhaseUs = r.s(22) * std::ldexp(1.0, -28) * 1e6; s.hasCodePhase = true; }
    };
    auto time40 = [&]() { const double i = r.u(20); return i + r.u(20) * std::ldexp(1.0, -20); };
    if (msg >= 4 && msg != 16 && msg != 17 && msg != 18 && msg != 19) {   // T8 / T9: ephemeris polynomials of one satellite
        const int k = msg < 16 ? msg - 4 : msg - 20 + 12;
        GpsSat& s = g.sats[k / 2];
        if (k % 2 == 0) {
            s.x0 = r.s(24) * 4.0; s.vx0 = r.s(18) * std::ldexp(1.0, -5); s.vx2 = r.s(8) * std::ldexp(1.0, -19);
            s.y0 = r.s(24) * 4.0; s.vy0 = r.s(18) * std::ldexp(1.0, -5); s.vy2 = r.s(8) * std::ldexp(1.0, -19);
            s.hasT8 = true;
        } else {
            s.vx1 = r.s(13) * std::ldexp(1.0, -12); s.vy1 = r.s(13) * std::ldexp(1.0, -12);
            s.z0 = r.s(24) * 4.0; s.vz0 = r.s(18) * std::ldexp(1.0, -5); s.vz1 = r.s(13) * std::ldexp(1.0, -12); s.vz2 = r.s(8) * std::ldexp(1.0, -19);
            s.af1 = r.s(11) * std::ldexp(1.0, -38);
            s.hasT9 = true;
        }
        gbchPosition(s);
        return true;
    }
    switch (msg) {
    case 0: case 16:   // T1: time
        g.towSec = time40(); g.fitTowSec = time40(); r.u(1); g.frameNumber = (int)r.u(19); g.hasTime = true; break;
    case 1: vis(1, 10); dop(1, 5); break;                 // T2
    case 17: vis(7, 6); vis(1, 4); dop(7, 5); break;      // T3: repeats
    case 2: dop(6, 7); cph(1, 2); check(10, g.sats[10].dopplerHz); break;   // T4
    case 3: vis(11, 2); cph(3, 4); break;                 // T5
    case 18: dop(12, 1); dop(1, 6); cph(7, 2); check(4, g.sats[4].dopplerHz); break;   // T6
    case 19: vis(5, 2); cph(9, 4); break;                 // T7
    default: break;
    }
    return true;
}

// ---- GPS almanac (ICD-GPS-200 20.3.3.5.1.2: almanac pages, words 3 to 10, 24 data bits each) ----
void GpsAlmanac::push(const uint8_t* w) {
    const int page = w[0] >> 3, word = w[0] & 7, sf = w[4] >> 7, co = (w[4] >> 6) & 1;
    if (page < 1 || page > 25) return;
    if (cutover >= 0 && co != cutover) {   // a new almanac starts
        std::memset(have, 0, sizeof have);
        for (auto& s : sats) s = AlmanacSat{};
        toaSec = -1; weekNumber = -1;
    }
    cutover = co;
    wordsReceived++;
    words[sf][page][word] = (uint32_t)w[1] << 16 | (uint32_t)w[2] << 8 | w[3];
    have[sf][page] |= (uint8_t)(1u << word);
    if (have[sf][page] != 0xFF) return;
    uint8_t b[24];
    for (int i = 0; i < 8; i++) { const uint32_t v = words[sf][page][i]; b[3 * i] = (uint8_t)(v >> 16); b[3 * i + 1] = (uint8_t)(v >> 8); b[3 * i + 2] = (uint8_t)v; }
    Br r(b, 192);
    r.u(2);   // data ID
    const int sv = (int)r.u(6);
    const double sc = 3.14159265358979;   // semicircles to radians
    if (sv >= 1 && sv <= 32) {
        AlmanacSat& a = sats[sv - 1];
        a.prn = sv;
        a.e = r.u(16) * std::ldexp(1.0, -21);
        a.toaSec = (int)r.u(8) << 12;
        a.inclDeg = (0.3 + r.s(16) * std::ldexp(1.0, -19)) * 180;
        a.omegaDotRad = r.s(16) * std::ldexp(1.0, -38) * sc;
        a.health = (int)r.u(8);
        a.sqrtA = r.u(24) * std::ldexp(1.0, -11);
        a.omega0Rad = r.s(24) * std::ldexp(1.0, -23) * sc;
        a.argPerigeeRad = r.s(24) * std::ldexp(1.0, -23) * sc;
        a.m0Rad = r.s(24) * std::ldexp(1.0, -23) * sc;
        const unsigned af0h = r.u(8);
        const int af1 = r.s(11);
        const unsigned af0l = r.u(3);
        int af0 = (int)(af0h << 3 | af0l);
        if (af0 & 0x400) af0 -= 0x800;
        a.af0 = af0 * std::ldexp(1.0, -20);
        a.af1 = af1 * std::ldexp(1.0, -38);
        a.valid = a.sqrtA > 1000;   // a GPS orbit (sqrt(26560 km) = 5154)
    } else if (sv == 51) {          // subframe 5 page 25: reference time and week of the almanac
        toaSec = (int)r.u(8) << 12;
        weekNumber = (int)r.u(8);
    }
}

bool almanacPosition(const AlmanacSat& a, double tow, double& lat, double& lon, double& altKm) {
    if (!a.valid) return false;
    const double mu = 3.986005e14, we = 7.2921151467e-5, A = a.sqrtA * a.sqrtA;
    double tk = tow - a.toaSec;
    if (tk > 302400) tk -= 604800;
    if (tk < -302400) tk += 604800;
    const double M = a.m0Rad + std::sqrt(mu / (A * A * A)) * tk;
    double E = M;
    for (int i = 0; i < 10; i++) E = M + a.e * std::sin(E);
    const double nu = std::atan2(std::sqrt(1 - a.e * a.e) * std::sin(E), std::cos(E) - a.e);
    const double phi = nu + a.argPerigeeRad, rr = A * (1 - a.e * std::cos(E));
    const double xo = rr * std::cos(phi), yo = rr * std::sin(phi);
    const double om = a.omega0Rad + (a.omegaDotRad - we) * tk - we * a.toaSec, inc = a.inclDeg * 3.14159265358979 / 180;
    const double x = xo * std::cos(om) - yo * std::cos(inc) * std::sin(om), y = xo * std::sin(om) + yo * std::cos(inc) * std::cos(om), z = yo * std::sin(inc);
    const double r = std::sqrt(x * x + y * y + z * z);
    lat = std::asin(z / r) * 180 / 3.14159265358979;
    lon = std::atan2(y, x) * 180 / 3.14159265358979;
    altKm = (r - 6371000.0) / 1000;
    return true;
}

std::string gpsWeekTime(double tow) {
    static const char* d[7] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    if (tow < 0 || tow >= 604800) return "-";
    const int day = (int)(tow / 86400);
    const double sec = tow - day * 86400.0;
    char b[40];
    snprintf(b, sizeof b, "%s %02d:%02d:%06.3f", d[day], (int)(sec / 3600), (int)std::fmod(sec / 60, 60), std::fmod(sec, 60));
    return b;
}

} // namespace dect2::gmr1

namespace dect2::gmr1 {
// the GBCH orbit polynomial's position (at its curve fit time) against the almanac's position of the same satellite at the same time,
// both earth-fixed: km apart. A fresh almanac is good to a few km; a large difference means stale, wrong or altered GPS assistance.
bool gpsCrossCheck(const GpsSat& s, const AlmanacSat& a, double fitTowSec, double& diffKm) {
    if (!s.posKnown || !a.valid || s.prn != a.prn) return false;
    double lat, lon, alt;
    if (!almanacPosition(a, fitTowSec, lat, lon, alt)) return false;
    const double d2r = 3.14159265358979 / 180, ra = 6371.0 + alt;
    const double xa = ra * std::cos(lat * d2r) * std::cos(lon * d2r), ya = ra * std::cos(lat * d2r) * std::sin(lon * d2r), za = ra * std::sin(lat * d2r);
    const double dx = s.x0 / 1000 - xa, dy = s.y0 / 1000 - ya, dz = s.z0 / 1000 - za;
    diffKm = std::sqrt(dx * dx + dy * dy + dz * dz);
    return true;
}
} // namespace dect2::gmr1

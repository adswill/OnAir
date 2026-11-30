// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// ETSI C-ITS messages beyond CAM: SPATEM, MAPEM (SAE J2735 / ETSI TS 103 301), IVIM (ISO 19321), CPM (TS 103 324) and VAM (TS 103 300-3).
// UPER, read field by field from the ASN.1; only the leading, fixed-layout part of each message is decoded. Payloads are read as plain data: a signed message
// carries its payload in the clear, an encrypted one does not match and shows its header only. Signatures are never checked and never treated as decryption.
#include "dect2/avroad/avroad_proto.h"
#include <cstdarg>
#include <cstdio>

namespace dect2::avroad {

namespace {
struct Uper {
    const uint8_t* p; size_t n; size_t pos = 0; bool bad = false;
    uint64_t get(int k) {
        uint64_t v = 0;
        for (int i = 0; i < k; i++) {
            if (pos >= n * 8) { bad = true; return 0; }
            v = v << 1 | ((p[pos / 8] >> (7 - pos % 8)) & 1u); pos++;
        }
        return v;
    }
    void skip(int k) { get(k); }
};
std::string txt(const char* f, ...) {
    char b[240]; va_list a; va_start(a, f); vsnprintf(b, sizeof b, f, a); va_end(a); return b;
}
const char* stationName(int t) {
    static const char* k[16] = {"unknown", "pedestrian", "cyclist", "moped", "motorcycle", "car", "bus", "light truck", "heavy truck", "trailer", "special vehicle", "tram", "", "", "", "roadside unit"};
    return t >= 0 && t < 16 && k[t][0] ? k[t] : "other";
}
void descName(Uper& u) { const int l = (int)u.get(6) + 1; u.skip(7 * l); }       // DescriptiveName, IA5String (1..63)

// SPATEM: the first intersection, with its first signal groups
std::string spat(Uper& u) {
    static const char* ph[10] = {"unavailable", "dark", "stop then proceed", "stop", "pre-movement", "permissive", "protected", "permissive clearance", "protected clearance", "caution"};
    if (u.get(1)) return "";                                                   // SPAT extension: layout unknown
    const bool hasTs = u.get(1), hasName = u.get(1); u.skip(1);                // timeStamp, name, regional
    if (hasTs) u.skip(20);
    if (hasName) descName(u);
    const int count = (int)u.get(5) + 1;
    if (u.get(1)) return "";                                                   // IntersectionState extension
    const bool oName = u.get(1), oMoy = u.get(1), oTs = u.get(1), oLanes = u.get(1); u.skip(2);   // ... maneuverAssist, regional
    if (oName) descName(u);
    if (u.get(1)) u.skip(16);                                                  // IntersectionReferenceID: region
    const unsigned id = (unsigned)u.get(16);
    u.skip(7); u.skip(16);                                                     // revision, status
    if (oMoy) u.skip(20);
    if (oTs) u.skip(16);
    if (oLanes) { const int l = (int)u.get(4) + 1; u.skip(8 * l); }
    const int groups = (int)u.get(8) + 1;
    if (u.bad) return "";
    std::string s = txt("intersection %u, %d groups", id, groups);
    if (count > 1) s += txt(" (+%d more)", count - 1);
    for (int g = 0; g < groups && g < 3; g++) {
        if (u.get(1)) break;                                                   // MovementState extension
        const bool oN = u.get(1), oM = u.get(1), oR = u.get(1);
        if (oN) descName(u);
        const int sg = (int)u.get(8);
        const int ev = (int)u.get(4) + 1; (void)ev;
        if (u.get(1)) break;                                                   // MovementEvent extension
        const bool oTiming = u.get(1), oSpeeds = u.get(1), oReg = u.get(1);
        const int st = (int)u.get(4);
        if (u.bad || st > 9) break;
        s += txt("; sg%d %s", sg, ph[st]);
        if (!oTiming) { if (oSpeeds || oReg || oM || oR) break; continue; }
        const bool oStart = u.get(1), oMax = u.get(1), oLikely = u.get(1), oConf = u.get(1), oNext = u.get(1);
        if (oStart) u.skip(16);
        const unsigned mn = (unsigned)u.get(16);
        unsigned mx = 36001; if (oMax) mx = (unsigned)u.get(16);
        if (u.bad) break;
        s += txt(" min %.1fs", (mn % 36001) * 0.1);
        if (mx != 36001) s += txt(" max %.1fs", (mx % 36001) * 0.1);
        if (oLikely) u.skip(16);
        if (oConf) u.skip(4);
        if (oNext) u.skip(16);
        if (oSpeeds || oReg || oM || oR || ev > 1) break;                      // the rest of this group is not decoded
    }
    return s;
}

// MAPEM: the first intersection's reference position and lane count
std::string mapData(Uper& u, ItsMsg& o) {
    if (u.get(1)) return "";
    const bool oTs = u.get(1), oLayerType = u.get(1), oLayerId = u.get(1), oInter = u.get(1);
    u.skip(4);                                                                 // roadSegments, dataParameters, restrictionList, regional
    if (oTs) u.skip(20);
    u.skip(7);                                                                 // msgIssueRevision
    if (oLayerType) u.skip(3);
    if (oLayerId) u.skip(7);
    if (!oInter) return "no intersections";
    const int count = (int)u.get(5) + 1;
    if (u.get(1)) return "";                                                   // IntersectionGeometry extension
    const bool oName = u.get(1), oWidth = u.get(1), oLimits = u.get(1); u.skip(2);  // preemptPriorityData, regional
    if (oName) descName(u);
    if (u.get(1)) u.skip(16);
    const unsigned id = (unsigned)u.get(16);
    u.skip(7);                                                                 // revision
    if (u.get(1)) return "";                                                   // Position3D extension
    const bool oElev = u.get(1), oPosReg = u.get(1);
    const int64_t la = (int64_t)u.get(31) - 900000000, lo = (int64_t)u.get(32) - 1799999999;
    if (oElev) u.skip(16);
    if (u.bad) return "";
    o.lat = (double)la * 1e-7; o.lon = (double)lo * 1e-7; o.hasPos = la != 900000001 && lo != 1800000001;
    std::string s = txt("intersection %u", id);
    if (count > 1) s += txt(" (+%d more)", count - 1);
    if (oPosReg) return s;
    if (oWidth) u.skip(15);
    if (oLimits) { const int l = (int)u.get(4) + 1; u.skip(17 * l); }
    const int lanes = (int)u.get(8) + 1;
    if (!u.bad) s += txt(", %d lanes", lanes);
    return s;
}

// IVIM: the management container and the kind of the first container
std::string ivi(Uper& u) {
    static const char* kind[5] = {"general", "vehicle info", "road config", "traffic sign", "layout"};
    if (u.get(1)) return "";
    const bool oCont = u.get(1);
    if (u.get(1)) return "";                                                   // IviManagementContainer extension
    const bool oTs = u.get(1), oFrom = u.get(1), oTo = u.get(1), oConn = u.get(1);
    const unsigned prov = (unsigned)u.get(18), num = (unsigned)u.get(15);
    if (oTs) u.skip(42);
    if (oFrom) u.skip(42);
    if (oTo) u.skip(42);
    if (oConn) u.skip(3);
    const int status = (int)u.get(2);
    if (u.bad) return "";
    static const char* st[4] = {"new", "update", "cancel", "negation"};
    std::string s = txt("IVI %u %s, provider %u", num, st[status], prov & 0xFF);
    if (oCont) {
        const int n = (int)u.get(3) + 1;
        s += txt(", %d container%s", n, n > 1 ? "s" : "");
        if (!u.get(1)) { const int k = (int)u.get(3); if (!u.bad && k < 5) s += txt(", first %s", kind[k]); }
    }
    return s;
}

// CPM and VAM both open with a basic part (station type, reference position); the CPM management container has an extension and two optional parts
std::string cpmVam(Uper& u, int type, ItsMsg& o) {
    u.skip(16);                                                                // generationDeltaTime
    std::string present;
    if (type == 14) {
        if (u.get(1)) return "";                                               // CpmParameters extension
        const bool oSt = u.get(1), oSe = u.get(1), oPo = u.get(1), oFs = u.get(1);
        if (u.get(1)) return "";                                               // CpmManagementContainer extension
        u.skip(2);                                                             // segmentationInfo, messageRateRange
        present = std::string(oSt ? " station" : "") + (oSe ? " sensors" : "") + (oPo ? " objects" : "") + (oFs ? " free-space" : "");
    } else {
        if (u.get(1)) return "";                                               // VamParameters extension
        const bool oLow = u.get(1), oCl = u.get(1), oCo = u.get(1), oMo = u.get(1);
        if (u.get(1)) return "";                                               // BasicContainer extension
        present = std::string(oLow ? " low-freq" : "") + (oCl ? " cluster" : "") + (oCo ? " cluster-op" : "") + (oMo ? " prediction" : "");
    }
    const int st = (int)u.get(8);
    const int64_t la = (int64_t)u.get(31) - 900000000, lo = (int64_t)u.get(32) - 1800000000;
    if (u.bad) return "";
    o.lat = (double)la * 1e-7; o.lon = (double)lo * 1e-7; o.hasPos = la != 900000001 && lo != 1800000001;
    std::string s = txt("station type %s", stationName(st));
    if (!present.empty()) s += "; has" + present;
    return s;
}
} // namespace

bool itsMessageParse(const uint8_t* p, size_t n, ItsMsg& o) {
    if (n < 6) return false;
    Uper u{p, n};
    const int proto = (int)u.get(8), msg = (int)u.get(8); o.station = (uint32_t)u.get(32);
    if (proto < 1 || proto > 3) return false;
    const char* kind = nullptr;
    switch (msg) { case 4: kind = "SPATEM"; break; case 5: kind = "MAPEM"; break; case 6: kind = "IVIM"; break; case 14: kind = "CPM"; break; case 16: kind = "VAM"; break; default: return false; }
    o.kind = kind; o.hasPos = false; o.lat = o.lon = 0; o.headerOnly = false;
    std::string s;
    switch (msg) {
        case 4: s = spat(u); break;
        case 5: s = mapData(u, o); break;
        case 6: s = ivi(u); break;
        default: s = cpmVam(u, msg, o); break;
    }
    if (s.empty() || u.bad) { o.headerOnly = true; o.hasPos = false; s = "header only (payload not readable)"; }
    o.text = s;
    return true;
}

} // namespace dect2::avroad

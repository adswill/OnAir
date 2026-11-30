// PMT signalling for conditional access and system software update, read from the raw PMT section (signalling only, nothing is descrambled):
//  - CA_descriptor (tag 0x09): CA_system_ID 16 bits, reserved 3 bits, CA_PID 13 bits (the ECM PID), in the programme info loop (esPid -1) or an
//    elementary stream loop. Layout as given in the task brief; ISO/IEC 13818-1 is not in the local spec library.
//  - data_broadcast_id_descriptor (tag 0x66, EN 300 468 table 32) with data_broadcast_id 0x000A: the system_software_update_info of
//    ETSI TS 102 006 table 4 (OUI, update_type table 5, version, selector bytes whose meaning belongs to the OUI owner).
//  - the header of an update notification table (table_id 0x4B, ETSI TS 102 006 table 11), carried on the PID of that stream.
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace dect2 {

struct PmtCaEntry { int caSystemId = 0; int caPid = 0; int esPid = -1; };   // esPid -1: the programme info loop (the service's ECM PID)

struct PmtSsu { int esPid = 0; uint32_t oui = 0; int updateType = 0; bool versioned = false; int version = 0; std::vector<uint8_t> selector; };

struct PmtUnt { int actionType = 0, version = 0, section = 0, lastSection = 0; uint32_t oui = 0; };   // action 0x01 = system software update

struct PmtSignalling { std::vector<PmtCaEntry> ca; std::vector<PmtSsu> ssu; };

// update_type names of ETSI TS 102 006 table 5
inline const char* ssuUpdateTypeName(int t) {
    switch (t) {
        case 0: return "proprietary";
        case 1: return "carousel";
        case 2: return "carousel + UNT";
        case 3: return "UNT, return channel";
        case 4: return "UNT, internet";
        default: return "reserved";
    }
}

namespace pmtsig {
// a descriptor loop of n bytes: every CA_descriptor (tag 0x09, length at least 4) is added with its elementary PID
inline void caDescriptors(const uint8_t* p, int n, int esPid, std::vector<PmtCaEntry>& ca) {
    for (int i = 0; i + 2 <= n;) {
        const int tag = p[i], len = p[i + 1];
        if (i + 2 + len > n) break;
        if (tag == 0x09 && len >= 4) {
            PmtCaEntry e;
            e.caSystemId = p[i + 2] << 8 | p[i + 3];
            e.caPid = (p[i + 4] & 0x1F) << 8 | p[i + 5];
            e.esPid = esPid;
            ca.push_back(e);
        }
        i += 2 + len;
    }
}

// system_software_update_info (ETSI TS 102 006 table 4): the first OUI entry of the loop is taken; false when the lengths do not fit
inline bool ssuSelector(const uint8_t* s, int n, PmtSsu& out) {
    if (n < 1) return false;
    const int ol = s[0];
    if (ol < 6 || 1 + ol > n) return false;
    const uint8_t* e = s + 1;
    const int sl = e[5];
    if (6 + sl > ol) return false;
    out.oui = (uint32_t)e[0] << 16 | (uint32_t)e[1] << 8 | e[2];
    out.updateType = e[3] & 0x0F;
    out.versioned = ((e[4] >> 5) & 1) != 0;
    out.version = e[4] & 0x1F;
    out.selector.assign(e + 6, e + 6 + sl);
    return true;
}
} // namespace pmtsig

// The PMT section (table_id 0x02, ISO/IEC 13818-1 2.4.4.8): the CA descriptors and the software update streams of its loops. False when the
// section is too short, is not a PMT, or its loops do not fit. The CRC is not checked here (the caller checks it).
inline bool parsePmtSignalling(const uint8_t* s, int len, PmtSignalling& out) {
    out = PmtSignalling();
    if (len < 16 || s[0] != 0x02) return false;
    const int end = 3 + ((s[1] & 0x0F) << 8 | s[2]) - 4;   // the CRC_32 is the last 4 bytes
    if (end > len || end < 12) return false;
    const int pil = (s[10] & 0x0F) << 8 | s[11];
    if (12 + pil > end) return false;
    pmtsig::caDescriptors(s + 12, pil, -1, out.ca);
    for (int i = 12 + pil; i + 5 <= end;) {
        const int pid = (s[i + 1] & 0x1F) << 8 | s[i + 2];
        const int esl = (s[i + 3] & 0x0F) << 8 | s[i + 4];
        const int d = i + 5;
        if (d + esl > end) break;
        pmtsig::caDescriptors(s + d, esl, pid, out.ca);
        for (int j = 0; j + 2 <= esl;) {
            const int tag = s[d + j], n = s[d + j + 1];
            if (j + 2 + n > esl) break;
            if (tag == 0x66 && n >= 3 && (s[d + j + 2] << 8 | s[d + j + 3]) == 0x000A) {   // data_broadcast_id 0x000A: system software update
                PmtSsu u;
                u.esPid = pid;
                if (pmtsig::ssuSelector(s + d + j + 4, n - 2, u)) out.ssu.push_back(u);
            }
            j += 2 + n;
        }
        i = d + esl;
    }
    return true;
}

// the header of an update notification section (ETSI TS 102 006 table 11): table_id 0x4B, action_type, OUI, version and section numbers
inline bool parseUntHeader(const uint8_t* s, int len, PmtUnt& out) {
    if (len < 12 || s[0] != 0x4B) return false;
    out.actionType = s[3];
    out.oui = (uint32_t)s[8] << 16 | (uint32_t)s[9] << 8 | s[10];
    out.version = (s[5] >> 1) & 0x1F;
    out.section = s[6];
    out.lastSection = s[7];
    return true;
}

} // namespace dect2

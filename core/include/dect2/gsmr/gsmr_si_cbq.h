// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// GSM / GSM-R cell reselection parameters and the SI13 rest octets, read from the raw octets of a system information frame (TS 44.018).
// Pure functions, no state: the caller passes the 23 octets of a frame as received.
#pragma once
#include <cstdint>

namespace dect2::gsmr {

// The rest octets of SI3 (from octet 19) and SI4 (from octet 13): the cell reselection offset, the temporary offset and the penalty time
struct CellRest {
    bool present = false;         // the rest octets carry the CBQ and the offsets
    bool cbq = false;             // cell bar qualify
    int reselOffset = 0;          // CELL_RESELECT_OFFSET, 6 bits, 2 dB steps
    int tempOffset = 0;           // TEMPORARY_OFFSET, 3 bits, 10 dB steps
    int penaltyTime = 0;          // PENALTY_TIME, 5 bits (the code as sent)
};

inline CellRest parseCellRest(const uint8_t* m, int at) {
    CellRest r;
    if (!(m[at] & 0x80)) return r;
    r.present = true;
    r.cbq = (m[at] & 0x40) != 0;
    r.reselOffset = m[at] & 0x3F;
    r.tempOffset = (m[at + 1] >> 5) & 7;
    r.penaltyTime = m[at + 1] & 0x1F;
    return r;
}

// The SI13 rest octets (10.5.2.37b), from octet 3 of the frame. When the GPRS mobile allocation or the PBCCH is present the rest is not
// decoded (decoded = false): the caller shows the octets as hex.
struct Si13Rest {
    bool decoded = false;
    bool lh = false;              // L/H bit
    int bcchChangeMark = 0;       // 3 bits
    int siChangeField = 0;        // 4 bits
    int rac = 0;                  // routing area code, 8 bits
    bool spgcCcchSup = false;     // SPLIT PG CYCLE and CCCH support
    int priorityAccessThr = 0;    // 3 bits
    int networkControlOrder = 0;  // 2 bits
};

inline Si13Rest parseSi13Rest(const uint8_t* m) {
    Si13Rest r;
    r.lh = (m[3] & 0x80) != 0;
    r.bcchChangeMark = (m[3] >> 4) & 7;
    r.siChangeField = m[3] & 0x0F;
    if (m[4] & 0x80) return r;    // GPRS mobile allocation present: not decoded
    if (m[4] & 0x40) return r;    // PBCCH present: not decoded
    r.decoded = true;
    r.rac = ((m[4] & 0x3F) << 2) | (m[5] >> 6);
    r.spgcCcchSup = ((m[5] >> 5) & 1) != 0;
    r.priorityAccessThr = (m[5] >> 2) & 7;
    r.networkControlOrder = m[5] & 3;
    return r;
}

} // namespace dect2::gsmr

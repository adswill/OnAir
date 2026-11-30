// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// GSM / GSM-R: the CBQ, reselection offsets and penalty time of SI3 and SI4 rest octets, and the RAC, change marks and SPGC / priority
// fields of the SI13 rest octets, read from hand-built frames. No signal.
#include "dect2/gsmr/gsmr_si.h"
#include "dect2/gsmr/gsmr_si_cbq.h"
using namespace dect2::gsmr;
#include "../common/test_util.h"

int main() {
    // SI3 rest octets from index 19: CBQ set, CELL_RESELECT_OFFSET 21 (42 dB), TEMPORARY_OFFSET 5 (50 dB), PENALTY_TIME 11
    {
        Frame23 f{};
        f[0] = 0x01; f[1] = 0x06; f[2] = kSi3;
        f[19] = (uint8_t)(0x80 | 0x40 | 21);
        f[20] = (uint8_t)((5 << 5) | 11);
        CellRest r = parseCellRest(f.data(), 19);
        CHECK(r.present && r.cbq, "SI3 rest octets present, CBQ set");
        CHECK(r.reselOffset == 21 && r.tempOffset == 5 && r.penaltyTime == 11, "SI3 offsets 21 / 5 / 11 read back (%d / %d / %d)", r.reselOffset, r.tempOffset, r.penaltyTime);
    }
    // SI3 rest octets not present (bit 8 of index 19 clear): nothing is read, even with other bits set
    {
        Frame23 f{};
        f[19] = 0x7F; f[20] = 0xFF;
        CellRest r = parseCellRest(f.data(), 19);
        CHECK(!r.present && !r.cbq && r.reselOffset == 0 && r.tempOffset == 0 && r.penaltyTime == 0, "SI3 rest octets absent: no fields");
    }
    // SI4 rest octets from index 13: CBQ clear, CELL_RESELECT_OFFSET 63 (the top of the 6 bit field), TEMPORARY_OFFSET 7, PENALTY_TIME 31
    {
        Frame23 f{};
        f[13] = (uint8_t)(0x80 | 63);
        f[14] = (uint8_t)((7 << 5) | 31);
        CellRest r = parseCellRest(f.data(), 13);
        CHECK(r.present && !r.cbq, "SI4 rest octets present, CBQ clear");
        CHECK(r.reselOffset == 63 && r.tempOffset == 7 && r.penaltyTime == 31, "SI4 offsets 63 / 7 / 31 read back (%d / %d / %d)", r.reselOffset, r.tempOffset, r.penaltyTime);
    }
    // SI13 rest octets: L/H set, BCCH_CHANGE_MARK 5, SI_CHANGE_FIELD 10, no GPRS mobile allocation, no PBCCH.
    // Octet 4 = 0x2A (RAC high 6 bits 42), octet 5 = 0xBA: RAC low 2 bits 2, SPGC_CCCH_SUP 1, PRIORITY_ACCESS_THR 6, NETWORK_CONTROL_ORDER 2.
    // RAC = 42 * 4 + 2 = 170.
    {
        Frame23 f{};
        f[2] = kSi13; f[3] = (uint8_t)(0x80 | (5 << 4) | 10); f[4] = 0x2A; f[5] = 0xBA;
        Si13Rest r = parseSi13Rest(f.data());
        CHECK(r.decoded, "SI13 without GPRS allocation or PBCCH is decoded");
        CHECK(r.lh && r.bcchChangeMark == 5 && r.siChangeField == 10, "SI13 L/H, BCCH change mark 5, SI change field 10 read back (%d, %d)", r.bcchChangeMark, r.siChangeField);
        CHECK(r.rac == 170, "SI13 RAC 170 read back (%d)", r.rac);
        CHECK(r.spgcCcchSup, "SI13 SPGC CCCH support set");
        CHECK(r.priorityAccessThr == 6 && r.networkControlOrder == 2, "SI13 priority access threshold 6, network control order 2 read back (%d, %d)", r.priorityAccessThr, r.networkControlOrder);
    }
    // SI13 with the GPRS mobile allocation present (octet 4 bit 8): not decoded
    {
        Frame23 f{};
        f[3] = 0x35; f[4] = 0x80 | 0x2A; f[5] = 0xBA;
        Si13Rest r = parseSi13Rest(f.data());
        CHECK(!r.decoded, "SI13 with GPRS mobile allocation: not decoded");
        CHECK(r.bcchChangeMark == 3 && r.siChangeField == 5, "SI13 change marks still read when the rest is not decoded");
    }
    // SI13 with the PBCCH present (octet 4 bit 7): not decoded
    {
        Frame23 f{};
        f[4] = 0x40 | 0x2A; f[5] = 0xBA;
        Si13Rest r = parseSi13Rest(f.data());
        CHECK(!r.decoded, "SI13 with PBCCH present: not decoded");
    }
    return testSummary("gsmr si cbq");
}

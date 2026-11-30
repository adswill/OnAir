// Hand-built ADS-B frames for the fields the aircraft panel shows: TC 31 NIC supplement-A, NIC baro, GVA, SIL,
// and TC 29 autopilot mode bits. Bit numbers are the frame positions the Rust decoder reads (rust/onair_adsb/src/msg.rs,
// tc 29 and tc 31 branches), the same numbering adsb_encode.cpp writes.
#include "dect2/adsb/adsb_msg.h"
#include "dect2/adsb/adsb_encode.h"
#include "../common/test_util.h"
#include <cstdio>

namespace A = dect2::adsb;

static void refreshParity(A::Frame& f) {   // parity over the 88 bits before the last 24
    A::setBits(f.b, 89, 24, 0);
    A::setBits(f.b, 89, 24, A::crcParity(f.b, f.bits));
}

int main() {
    int fails = 0;

    // TC 31 subtype 0, version 2: SIL = 3 (bits 83-84), NIC supplement-A = 1 (bit 76), GVA = 2 (bits 81-82), NIC baro = 1 (bit 85)
    A::Frame op = A::encodeOperationalStatus(0x484FDE, 5, 2, 9, 2);
    A::setBits(op.b, 76, 1, 1);
    A::setBits(op.b, 81, 2, 2);
    A::setBits(op.b, 83, 2, 3);
    A::setBits(op.b, 85, 1, 1);
    refreshParity(op);
    A::Msg mo;
    CHECK(A::decodeMsg(op.b, op.bits, mo) && mo.tc == 31, "TC 31 frame did not decode");
    CHECK(mo.sil == 3, "SIL %d, want 3", mo.sil);
    CHECK(mo.nicSuppA == 1, "NIC supplement-A %d, want 1", mo.nicSuppA);
    CHECK(mo.gva == 2, "GVA %d, want 2", mo.gva);
    CHECK(mo.nicBaro == 1, "NIC baro %d, want 1", mo.nicBaro);

    // TC 29 subtype 1: mode valid (bit 79), autopilot on (80), VNAV off (81), altitude hold on (82), approach off (84), LNAV on (86)
    A::Frame ts = A::encodeTargetState(0x484FDE, 5, 12000, 1013.2, 90, 7);
    A::setBits(ts.b, 79, 1, 1);
    A::setBits(ts.b, 80, 1, 1);
    A::setBits(ts.b, 81, 1, 0);
    A::setBits(ts.b, 82, 1, 1);
    A::setBits(ts.b, 84, 1, 0);
    A::setBits(ts.b, 86, 1, 1);
    refreshParity(ts);
    A::Msg mt;
    CHECK(A::decodeMsg(ts.b, ts.bits, mt) && mt.tc == 29, "TC 29 frame did not decode");
    CHECK(mt.tsModeValid, "target state modes not valid");
    CHECK(mt.autopilot && !mt.vnav && mt.altHold && !mt.approach && mt.lnav, "modes ap %d vnav %d althold %d appr %d lnav %d",
          (int)mt.autopilot, (int)mt.vnav, (int)mt.altHold, (int)mt.approach, (int)mt.lnav);

    printf(fails ? "adsb_gap: %d FAILED\n" : "adsb_gap: all passed\n", fails);
    return fails ? 1 : 0;
}

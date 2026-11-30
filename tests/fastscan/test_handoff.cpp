// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The hunt hand-off state machine: hit, proof, hold, carrier gone, hang, resume; a false candidate continues within its deadline.
#include "dect2/fastscan/handoff.h"
#include <cstdio>

using namespace dect2::fastscan;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

int main() {
    {   // proven hit: park with the pre-roll, hold while the carrier stays, hang, resume
        Handoff h; h.hangSec = 3; h.start();
        CHECK(h.state() == Handoff::Sweeping);
        h.candidate(1.0, 450.1e6, 0.12);
        CHECK(h.state() == Handoff::Confirming);
        CHECK(h.tick(1.05, true) == Handoff::None);
        CHECK(h.proof(1.08, "dmr", std::vector<std::complex<float>>(100)) == Handoff::Park);
        CHECK(h.state() == Handoff::Parked && h.mode() == "dmr" && h.freqHz() == 450.1e6);
        CHECK(h.takePreroll().size() == 100);
        CHECK(h.tick(2.0, true) == Handoff::None && h.state() == Handoff::Parked);
        CHECK(h.tick(3.0, false) == Handoff::None && h.state() == Handoff::Hang);   // carrier gone
        CHECK(h.tick(5.0, true) == Handoff::None && h.state() == Handoff::Parked);   // back inside the hang: keeps holding
        CHECK(h.tick(6.0, false) == Handoff::None && h.state() == Handoff::Hang);
        CHECK(h.tick(8.9, false) == Handoff::None && h.state() == Handoff::Hang);
        CHECK(h.tick(9.0, false) == Handoff::Resume && h.state() == Handoff::Sweeping);   // hang time over
    }
    {   // false candidate: no proof by the deadline, the sweep goes on, never parked
        Handoff h; h.start();
        h.candidate(1.0, 460e6, 0.12);
        CHECK(h.tick(1.10, false) == Handoff::None && h.state() == Handoff::Confirming);
        CHECK(h.tick(1.13, false) == Handoff::Resume && h.state() == Handoff::Sweeping);
        CHECK(h.falseCandidates() == 1);
        CHECK(h.proof(1.2, "dmr", {}) == Handoff::None);   // a late proof after the deadline parks nothing
        CHECK(h.state() == Handoff::Sweeping);
        h.candidate(2.0, 461e6, 0.12);                     // the next candidate works as before
        CHECK(h.proof(2.05, "am", {}) == Handoff::Park && h.state() == Handoff::Parked);
    }
    {   // stop is always allowed; a candidate while parked is ignored
        Handoff h; h.start(); h.candidate(0, 1e6, 0.1); h.proof(0.01, "p25", {});
        h.candidate(0.5, 2e6, 0.1);
        CHECK(h.state() == Handoff::Parked && h.freqHz() == 1e6);
        h.stop();
        CHECK(h.state() == Handoff::Idle);
    }
    CHECK(Handoff::decoderKey("pocsag") == "pocsag" && Handoff::decoderKey("am") == "am" && Handoff::decoderKey("xx").empty());
    CHECK(Handoff::decoderKey("acars") == "acars" && Handoff::decoderKey("vdl2") == "vdl2" && Handoff::decoderKey("hfdl") == "hfdl");
    // every hunt id maps to the engine mode key of its decoder (scanner_ui.cpp modeKey)
    CHECK(Handoff::decoderKey("dmr") == "dmr");
    CHECK(Handoff::decoderKey("p25") == "p25");
    CHECK(Handoff::decoderKey("nxdn") == "nxdn");
    CHECK(Handoff::decoderKey("aprs") == "packet");
    CHECK(Handoff::decoderKey("ais") == "ais");
    CHECK(Handoff::decoderKey("m17") == "m17");
    CHECK(Handoff::decoderKey("ysf") == "fusion");
    CHECK(Handoff::decoderKey("dstar") == "dstar");
    CHECK(Handoff::decoderKey("flex") == "flex");
    CHECK(Handoff::decoderKey("tetra") == "tetra");
    CHECK(Handoff::decoderKey("dpmr") == "dpmr");
    CHECK(Handoff::decoderKey("ble") == "ble");
    CHECK(Handoff::decoderKey("adsb") == "adsb");
    CHECK(Handoff::decoderKey("lora") == "loraraw" && Handoff::decoderKey("meshtastic") == "meshtastic");
    if (fails == 0) printf("handoff: all passed\n");
    return fails ? 1 : 0;
}

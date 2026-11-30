// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Mode S only aircraft: an address / parity reply (DF4 / DF5 / DF20) is accepted only for an address heard cleanly first (DF11 with no interrogator code, or DF17 / DF18), built with the real encoders and tracker.
#include "dect2/adsb/adsb_encode.h"
#include "dect2/adsb/adsb_filter.h"
#include "dect2/adsb/adsb_msg.h"
#include "dect2/adsb/adsb_track.h"
#include <cstdio>
#include <cstring>
#include <random>
using namespace dect2;
#include "../common/test_util.h"

static AdsbRaw raw(const adsb::Frame& f, double t, float level = -60) {
    AdsbRaw r; std::memcpy(r.bytes, f.b, 14); r.bits = f.bits; r.levelDbfs = level; r.timeSec = t; return r;
}
static bool feed(AdsbTracker& tr, const adsb::Frame& f, double t, float level = -60) {
    AdsbRaw r = raw(f, t, level); AdsbFrame o; return tr.accept(r, o, true);
}
static const AdsbAircraft* find(const AdsbTelemetry& t, uint32_t icao) { for (const auto& a : t.aircraft) if (a.icao == icao) return &a; return nullptr; }

int main() {
    {   // replies alone never create an aircraft, however consistent; once the address is heard cleanly, its replies are accepted
        AdsbTracker tr; const uint32_t id = 0x43A123;
        CHECK(!feed(tr, adsb::encodeAltitudeReply(id, 0, 2000, false), 1.0), "first reply not accepted");
        CHECK(!feed(tr, adsb::encodeIdentityReply(id, 0, 7000), 3.0), "second reply not accepted");
        CHECK(!feed(tr, adsb::encodeAltitudeReply(id, 0, 2100, false), 5.0), "third consistent reply not accepted");
        CHECK(tr.aircraftCount() == 0, "no aircraft from replies alone");
        CHECK(feed(tr, adsb::encodeAllCall(id, 5), 6.0), "an ADS-B all-call creates the aircraft");
        CHECK(feed(tr, adsb::encodeIdentityReply(id, 0, 7000), 7.0), "a reply from the now known address is accepted");
        AdsbTelemetry t; tr.snapshot(t, 7.0);
        const AdsbAircraft* a = find(t, id);
        CHECK(a && !a->modeSOnly && !a->hasPos, "table row: heard cleanly, no position");
        CHECK(a && a->hasSquawk && a->squawk == 7000, "squawk from DF5");
    }
    {   // inconsistent altitudes never accept
        AdsbTracker tr; const uint32_t id = 0x43A124;
        feed(tr, adsb::encodeAltitudeReply(id, 0, 2000, false), 1.0);
        feed(tr, adsb::encodeAltitudeReply(id, 0, 30000, false), 2.0);
        feed(tr, adsb::encodeAltitudeReply(id, 0, 1000, false), 3.0);
        CHECK(tr.aircraftCount() == 0, "jumping altitudes rejected");
        feed(tr, adsb::encodeIdentityReply(id, 0, 1200), 4.0);
        feed(tr, adsb::encodeIdentityReply(id, 0, 2200), 5.0);
        feed(tr, adsb::encodeIdentityReply(id, 0, 3300), 6.0);
        CHECK(tr.aircraftCount() == 0, "changing squawks rejected");
    }
    {   // the filter
        AdsbAircraft ac; ac.modeSOnly = true; AdsbFilter f; AdsbFilterInfo in;
        CHECK(adsbFilterMatch(f, ac, in), "shown by default");
        f.hideModeS = true;
        CHECK(!adsbFilterMatch(f, ac, in) && f.active(), "hidden by the toggle");
        CHECK(adsbFilterFromText(adsbFilterToText(f)).hideModeS, "toggle persists");
    }
    {   // random address / parity frames: no false accepts
        AdsbTracker tr; std::mt19937 rng(11); int accepted = 0;
        for (int i = 0; i < 10000; i++) {
            AdsbRaw r; for (int k = 0; k < 14; k++) r.bytes[k] = (uint8_t)rng();
            static const int dfs[] = {0, 4, 5, 16, 20, 21};
            r.bytes[0] = (uint8_t)((r.bytes[0] & 7) | (dfs[rng() % 6] << 3));
            r.levelDbfs = -60; r.timeSec = i * 0.01;
            AdsbFrame o; if (tr.accept(r, o, true)) accepted++;
        }
        printf("false accepts %d / 10000\n", accepted);
        CHECK(accepted == 0, "false accepts: %d", accepted);
        CHECK(tr.aircraftCount() == 0, "table empty after noise");
    }
    return testSummary("adsb_modes_only");
}

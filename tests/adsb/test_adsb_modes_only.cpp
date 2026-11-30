// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Mode S only aircraft (the learnModeS option, default off): an address / parity reply (DF4 / DF5 / DF20) counts only with data, and 3 agreeing replies in 10 s accept it. Built with the real encoders and tracker.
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
    AdsbOptions on; on.learnModeS = true;
    {   // the option is off by default: replies from an unknown address never create an aircraft
        AdsbTracker tr; const uint32_t id = 0x43A120;
        for (int i = 0; i < 5; i++) feed(tr, adsb::encodeAltitudeReply(id, 0, 2000, false), 1.0 + 2 * i);
        CHECK(tr.aircraftCount() == 0, "off by default: nothing accepted");
    }
    {   // consistent altitudes: the first two are not enough, the third accepts
        AdsbTracker tr; tr.setOptions(on); const uint32_t id = 0x43A123;
        CHECK(!feed(tr, adsb::encodeAltitudeReply(id, 0, 2000, false), 1.0), "first reply not accepted");
        CHECK(!feed(tr, adsb::encodeAltitudeReply(id, 0, 2050, false), 3.0), "second reply not accepted");
        CHECK(feed(tr, adsb::encodeAltitudeReply(id, 0, 2100, false), 5.0), "third consistent reply accepts");
        AdsbTelemetry t; tr.snapshot(t, 5.0);
        const AdsbAircraft* a = find(t, id);
        CHECK(a && a->modeSOnly && a->hasAlt && a->altFt == 2100 && !a->hasPos, "table row: Mode S only, altitude, no position");
        CHECK(feed(tr, adsb::encodeIdentityReply(id, 0, 7000), 7.0), "later replies pass as a known address");
        tr.snapshot(t, 7.0);
        a = find(t, id); CHECK(a && a->hasSquawk && a->squawk == 7000, "squawk from DF5");
        CHECK(feed(tr, adsb::encodeAllCall(id, 5), 8.0), "an ADS-B all-call arrives");
        tr.snapshot(t, 8.0); a = find(t, id); CHECK(a && !a->modeSOnly, "heard cleanly: no longer Mode S only");
    }
    {   // consistent squawks accept after 3 as well
        AdsbTracker tr; tr.setOptions(on); const uint32_t id = 0x43A129;
        feed(tr, adsb::encodeIdentityReply(id, 0, 1200), 1.0);
        feed(tr, adsb::encodeIdentityReply(id, 0, 1200), 3.0);
        CHECK(tr.aircraftCount() == 0, "two squawks: not yet");
        CHECK(feed(tr, adsb::encodeIdentityReply(id, 0, 1200), 5.0), "three equal squawks accept");
    }
    {   // inconsistent altitudes never accept
        AdsbTracker tr; tr.setOptions(on); const uint32_t id = 0x43A124;
        feed(tr, adsb::encodeAltitudeReply(id, 0, 1000, false), 1.0);
        feed(tr, adsb::encodeAltitudeReply(id, 0, 4000, false), 3.0);
        feed(tr, adsb::encodeAltitudeReply(id, 0, 7000, false), 5.0);
        CHECK(tr.aircraftCount() == 0, "jumping altitudes rejected");
    }
    {   // replies without data never count, however many arrive
        AdsbTracker tr; tr.setOptions(on); const uint32_t id = 0x43A127;
        for (int i = 0; i < 6; i++) feed(tr, adsb::encodeAltitudeReply(id, 0, 2000, false), 1.0 + 2 * i, -60);
        CHECK(tr.aircraftCount() == 1, "control: the altitude replies alone do accept");
        AdsbTracker blank; blank.setOptions(on); std::mt19937 rng(5); int accepted = 0;
        for (int i = 0; i < 3000; i++) {   // DF4 / DF5 / DF20 / DF21 with random bits: random altitude and identity fields
            AdsbRaw r; for (int k = 0; k < 14; k++) r.bytes[k] = (uint8_t)rng();
            static const int dfs[] = {4, 5, 20, 21};
            r.bytes[0] = (uint8_t)((r.bytes[0] & 7) | (dfs[i % 4] << 3));
            r.levelDbfs = -60; r.timeSec = 1.0 + i * 0.5;
            AdsbFrame o; if (blank.accept(r, o, true)) accepted++;
        }
        CHECK(accepted == 0 && blank.aircraftCount() == 0, "random data replies create no aircraft (%d accepted)", accepted);
    }
    {   // replies too far apart in time do not add up
        AdsbTracker tr; tr.setOptions(on); const uint32_t id = 0x43A125;
        feed(tr, adsb::encodeAltitudeReply(id, 0, 2000, false), 1.0);
        feed(tr, adsb::encodeAltitudeReply(id, 0, 2000, false), 7.0);
        feed(tr, adsb::encodeAltitudeReply(id, 0, 2000, false), 14.0);
        CHECK(tr.aircraftCount() == 0, "3 replies spread over 13 s are not accepted");
    }
    {   // the filter
        AdsbAircraft ac; ac.modeSOnly = true; AdsbFilter f; AdsbFilterInfo in;
        CHECK(adsbFilterMatch(f, ac, in), "shown by default");
        f.hideModeS = true;
        CHECK(!adsbFilterMatch(f, ac, in) && f.active(), "hidden by the toggle");
        CHECK(adsbFilterFromText(adsbFilterToText(f)).hideModeS, "toggle persists");
    }
    {   // random address / parity frames with the option on: no false accepts
        AdsbTracker tr; tr.setOptions(on); std::mt19937 rng(11); int accepted = 0;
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

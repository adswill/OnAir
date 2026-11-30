// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// APRS telemetry definitions (aprs_telemetry.h): PARM., UNIT., EQNS., BITS. parsing, the T# frame, and scaling.
#include "dect2/packet/aprs_telemetry.h"
#include "dect2/packet/aprs_trend.h"
#include <cmath>
#include <cstdio>
using namespace dect2;
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

static void defsParse() {
    TelemetryDefs d;
    CHECK(aprsTelemetryParseParm("PARM.Volt,Temp,Hum,Press,Rain,Door,Fan,Lamp,Alarm,A10,A11,A12,A13", d), "PARM parses");
    CHECK(d.names[0] == "Volt" && d.names[4] == "Rain", "analog names");
    CHECK(d.bitNames[0] == "Door" && d.bitNames[7] == "A13", "digital names are the fields 6-13");
    CHECK(!aprsTelemetryParseParm("PARM.a,b,c,d,e,f,g,h,i,j,k,l,m,n", d), "more than 13 names is refused");
    CHECK(!aprsTelemetryParseParm("UNIT.V,C", d), "a UNIT message is not a PARM");

    CHECK(aprsTelemetryParseUnit("UNIT.V,C,%,hPa,mm", d), "UNIT parses");
    CHECK(d.units[1] == "C" && d.units[4] == "mm", "units");

    // EQNS: channel 1 is x*0.1 - 0.5 (a=0 b=0.1 c=-0.5); channel 2 is x*x/100 (a=0.01); the rest are identity
    CHECK(aprsTelemetryParseEqns("EQNS.0,0.1,-0.5,0.01,0,0,0,1,0,0,1,0,0,1,0", d), "EQNS with 15 numbers parses");
    CHECK(d.eqns[0][1] == 0.1 && d.eqns[0][2] == -0.5 && d.eqns[1][0] == 0.01, "EQNS coefficients per channel");
    CHECK(!aprsTelemetryParseEqns("EQNS.0,1,0,0,1,0", d), "EQNS with fewer than 15 numbers is refused");
    CHECK(!aprsTelemetryParseEqns("EQNS.0,1,0,0,1,0,0,1,0,0,1,0,0,1,x", d), "EQNS with a bad number is refused");
    CHECK(d.eqns[0][1] == 0.1, "a refused EQNS leaves the definitions as they were");

    CHECK(aprsTelemetryParseBits("BITS.10101010,Test, Project 1", d), "BITS parses");
    CHECK(d.bitsSense == "10101010" && d.project == "Test, Project 1", "bit sense and project title (title keeps its commas)");
    CHECK(aprsTelemetryParseBits("BITS.00000000", d) && d.project.empty(), "BITS without a title");
    CHECK(!aprsTelemetryParseBits("BITS.1010101,X", d), "seven bit digits are refused");
    CHECK(!aprsTelemetryParseBits("BITS.1010101x,X", d), "a bit that is not 0 or 1 is refused");
}

static void frameParse() {
    TelemetryFrame f;
    CHECK(aprsTelemetryParseT("T#123,001,255,000,999,512,10101010", f), "full frame parses");
    CHECK(f.seq == 123 && f.raw[0] == 1 && f.raw[1] == 255 && f.raw[3] == 999 && f.raw[4] == 512, "seq and raw values");
    CHECK(f.bits[0] && !f.bits[1] && f.bits[2] && !f.bits[3] && !f.bits[7], "bits: bit 1 first, 10101010");
    CHECK(aprsTelemetryParseT("T#007,0,0,0,0,0,11111111", f) && f.seq == 7 && f.bits[0] && f.bits[7], "all bits set");
    CHECK(!aprsTelemetryParseT("T#007,1,,3,4,5,00000000", f), "an empty analog field is refused");
    CHECK(!aprsTelemetryParseT("T#MIC,1,2,3,4,5,00000000", f), "a non-number sequence is refused");
    CHECK(!aprsTelemetryParseT("T#001,1,2,3,4,5,1111111x", f), "a bad bit is refused");
    CHECK(!aprsTelemetryParseT("T#1,2,3,4,5,6,7,8", f), "more fields than seven is refused");
    CHECK(!aprsTelemetryParseT("PARM.a,b", f), "a non-T# message is refused");
}

static void scaling() {
    TelemetryDefs d;
    CHECK(aprsTelemetryParseEqns("EQNS.0,0.1,-0.5,0.01,0,0,0,1,0,0,1,0,0,1,0", d), "EQNS for scaling");
    TelemetryFrame f;
    CHECK(aprsTelemetryParseT("T#001,100,200,3,0,7,00000000", f), "frame for scaling");
    const auto v = aprsTelemetryApply(d, f.raw);
    // ch1: 100*0.1 - 0.5 = 9.5; ch2: 200*200*0.01 = 400; ch3: identity = 3
    CHECK(std::fabs(v[0] - 9.5) < 1e-9, "channel 1 scaled to 9.5, got %g", v[0]);
    CHECK(std::fabs(v[1] - 400.0) < 1e-9, "channel 2 scaled to 400, got %g", v[1]);
    CHECK(std::fabs(v[2] - 3.0) < 1e-9 && std::fabs(v[4] - 7.0) < 1e-9, "identity channels pass the raw value");
    TelemetryDefs none;   // no EQNS: identity everywhere
    const auto w = aprsTelemetryApply(none, f.raw);
    CHECK(w[0] == 100 && w[1] == 200, "default EQNS is the identity");
}

// End to end: a station sends its definitions to itself, then a T# frame; the scaled values come out named and in units, and the trend series take them
static void endToEnd() {
    TelemetryDefs d;
    CHECK(aprsTelemetryFeedDefs("PARM.Volt,Temp,Hum,Press,Rain,Door,Fan,Lamp,Alarm", d), "PARM fed");
    CHECK(aprsTelemetryFeedDefs("UNIT.V,C,%,hPa,mm", d), "UNIT fed");
    CHECK(aprsTelemetryFeedDefs("EQNS.0,0.1,0,0,1,-40,0,1,0,0,1,0,0,1,0", d), "EQNS fed");
    CHECK(aprsTelemetryFeedDefs("BITS.10000000,Lab Station", d), "BITS fed");
    CHECK(!aprsTelemetryFeedDefs("T#042,250,050,120,007,009,10100000", d), "a T# frame is not a definition");
    TelemetryFrame f;
    CHECK(aprsTelemetryParseT("T#042,250,050,120,007,009,10100000", f), "T# frame parses");
    const auto v = aprsTelemetryApply(d, f.raw);
    CHECK(std::fabs(v[0] - 25) < 1e-9 && std::fabs(v[1] - 10) < 1e-9 && v[2] == 120, "scaled values: volt 25, temp 10, hum 120");
    CHECK(d.names[0] == "Volt" && d.units[0] == "V" && d.units[1] == "C" && d.bitNames[0] == "Door", "names and units per channel");
    CHECK(d.project == "Lab Station" && d.bitsSense == "10000000" && f.bits[0] && !f.bits[1], "project title and bits");
    AprsTrendStore st;
    aprsTrendAddTelemetry(st, "LY4WX", 100, d, f.raw);
    CHECK(st.get("LY4WX", "Volt").size() == 1 && std::fabs(st.get("LY4WX", "Volt")[0].value - 25) < 1e-9, "trend series named Volt");
    TelemetryDefs blank;   // no PARM.: the series are named CH1 to CH5
    aprsTrendAddTelemetry(st, "LY4WX", 200, blank, f.raw);
    CHECK(st.get("LY4WX", "CH3").size() == 1 && std::fabs(st.get("LY4WX", "CH3")[0].value - 120) < 1e-9, "an unnamed channel is CH3 in the trend store");
}

int main() {
    defsParse();
    frameParse();
    scaling();
    endToEnd();
    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}

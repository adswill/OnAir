// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// D-ATIS replies in datalink text (acars_datis.h): arrival, departure, combined, multi-block, newest kept, requests ignored.
#include "dect2/acars/acars_datis.h"
#include "dect2/acars/acars_metar.h"
#include "../common/test_util.h"
using namespace dect2;

int main() {
    {   // arrival, one block, with the closing phrase
        DatisReport r;
        const std::string t = "KJFK ARR ATIS INFO C 1453Z\nJFK ARRIVAL INFORMATION C 1453Z WIND 220 AT 12 VISIBILITY 10 CLOUDS BKN045 TEMP 08 DEW 03 ALTIMETER 30.12\nADVISE ON INITIAL CONTACT YOU HAVE INFORMATION C";
        CHECK(parseDatisHeader(t, r), "arrival parsed");
        CHECK(r.airport == "KJFK" && r.type == "ARR" && r.letter == 'C' && r.hhmm == 1453, "arrival fields %s %s %c %d", r.airport.c_str(), r.type.c_str(), r.letter, r.hhmm);
        CHECK(r.text.find("WIND 220") != std::string::npos, "arrival keeps the body");
    }
    {   // departure, letter without INFO and time without Z
        DatisReport r;
        CHECK(parseDatisHeader("EGLL DEP ATIS B 1250\nLONDON HEATHROW DEPARTURE INFORMATION B\nWIND 250 AT 8 VISIBILITY 9999", r), "departure parsed");
        CHECK(r.airport == "EGLL" && r.type == "DEP" && r.letter == 'B' && r.hhmm == 1250, "departure fields %s %s %c %d", r.airport.c_str(), r.type.c_str(), r.letter, r.hhmm);
    }
    {   // combined, D-ATIS spelling
        DatisReport r;
        CHECK(parseDatisHeader("EDDF D-ATIS INFO H 0950Z\nFRANKFURT INFORMATION H 0950Z", r), "combined parsed");
        CHECK(r.airport == "EDDF" && r.type == "COMB" && r.letter == 'H' && r.hhmm == 950, "combined fields %s %s %c %d", r.airport.c_str(), r.type.c_str(), r.letter, r.hhmm);
    }
    {   // requests and texts without an airport are not replies
        DatisReport r;
        CHECK(!parseDatisHeader("/KJFK.TI2/REQUEST ATIS", r), "request is not a reply");
        CHECK(!parseDatisHeader("KJFK ATIS REQUEST", r), "plain request is not a reply");
        CHECK(!parseDatisHeader("ARR ATIS INFO C 1453Z", r), "no airport, no reply");
    }
    {   // multi-block: the body is joined until the closing phrase
        DatisBook b;
        CHECK(b.addText("LFPG ARR ATIS INFO D 0620Z\nCHARLES DE GAULLE ARRIVAL INFORMATION D\nWIND 270 AT 10 VISIBILITY 6000", 100, "ACARS"), "block 1 taken");
        CHECK(b.rows().count("LFPG|ARR") == 1 && !b.rows().at("LFPG|ARR").complete, "open after block 1");
        CHECK(b.addText("TEMPO 4000 BR\nADVISE ON INITIAL CONTACT YOU HAVE INFORMATION D", 101, "ACARS"), "block 2 joined");
        const auto& row = b.rows().at("LFPG|ARR");
        CHECK(row.complete && row.blocks == 2, "closed after block 2, blocks %d", row.blocks);
        CHECK(row.rep.text.find("WIND 270") != std::string::npos && row.rep.text.find("TEMPO 4000") != std::string::npos, "both blocks kept");
        CHECK(row.rep.hhmm == 620 && row.rep.letter == 'D', "fields of the joined reply");
        CHECK(!b.addText("UNRELATED WEATHER TEXT", 102, "ACARS"), "a closed reply takes no more blocks");
    }
    {   // newest per airport and type is kept; an older reply does not replace it
        DatisBook b;
        b.addText("EGLL DEP ATIS INFO B 1100Z\nDEPARTURE INFORMATION B\nADVISE ON INITIAL CONTACT YOU HAVE INFORMATION B", 100, "VDL2");
        b.addText("EGLL DEP ATIS INFO C 1200Z\nDEPARTURE INFORMATION C\nADVISE ON INITIAL CONTACT YOU HAVE INFORMATION C", 200, "HFDL");
        b.addText("EGLL DEP ATIS INFO A 1000Z\nDEPARTURE INFORMATION A\nADVISE ON INITIAL CONTACT YOU HAVE INFORMATION A", 50, "ACARS");
        CHECK(b.rows().size() == 1 && b.rows().at("EGLL|DEP").rep.letter == 'C', "newest letter kept");
        b.addText("EGLL ARR ATIS INFO E 1205Z\nARRIVAL INFORMATION E\nADVISE ON INITIAL CONTACT YOU HAVE INFORMATION E", 210, "ACARS");
        CHECK(b.rows().size() == 2 && b.rows().count("EGLL|ARR") == 1, "arrival kept apart from departure");
    }
    {   // a body that never closes is still shown, and a non-reply text with nothing open is ignored
        DatisBook b;
        CHECK(!b.addText("/KJFK.TI2/REQUEST", 10, "ACARS"), "request with nothing open");
        b.addText("KJFK ARR ATIS INFO C 1453Z\nWIND 220 AT 12", 20, "ACARS");
        CHECK(b.rows().count("KJFK|ARR") == 1 && !b.rows().at("KJFK|ARR").complete, "open reply shown");
    }
    {   // the weather parser is unchanged: an ATIS body with a METAR still gives the METAR
        const auto v = parseWxReports("KJFK ARR ATIS INFO C 1453Z\nMETAR KJFK 301453Z 22012KT 10SM BKN045 08/03 A3012 RMK AO2=");
        CHECK(v.size() == 1 && v[0].station == "KJFK" && v[0].kind == "METAR", "metar in an ATIS body");
    }
    return testSummary("acars_datis");
}

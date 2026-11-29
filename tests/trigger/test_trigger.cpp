// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Record on decode: every rule kind against sample events, the pre/post window (extension, merge, split), the disk limit and the SigMF annotation.
#include "dect2/trigger/trigger.h"
#include "../common/test_util.h"
#include <cmath>
#include <cstring>

using namespace dect2::trigger;
using dect2::automation::Event;

namespace {
Event adsb(const char* hex, const char* call) { Event e("adsb.aircraft"); e.at(1000, "ADS-B", 1090e6); e.str("hex", hex).str("callsign", call).num("squawk", 7700); return e; }
Event pager(const char* msg, double ric) { Event e("pager.message"); e.at(1000, "POCSAG", 152e6); e.str("text", msg).num("capcode", ric); return e; }
Rule R(Kind k, const char* pat, const char* mode = "", const char* col = "") { Rule r; r.id = "r"; r.name = "r"; r.kind = k; r.pattern = pat; r.mode = mode; r.column = col; return r; }
}

int main() {
    std::string m;
    // text, any case, text fields only
    CHECK(matchEvent(R(Kind::Text, "fire"), pager("Big FIRE at the mill", 1234), m) && m.find("text") == 0, "text contains (any case): %s", m.c_str());
    CHECK(!matchEvent(R(Kind::Text, "flood"), pager("Big FIRE", 1), m), "text no match");
    CHECK(!matchEvent(R(Kind::Text, "1234"), pager("hello", 1234), m), "text rule ignores numeric fields");
    CHECK(!matchEvent(R(Kind::Text, "fire", "", "other"), pager("fire", 1), m), "text with a column looks only there");
    // regex
    CHECK(matchEvent(R(Kind::Regex, "fi[rx]e\\s+at"), pager("fire at the mill", 1), m), "regex match");
    CHECK(!matchEvent(R(Kind::Regex, "^mill"), pager("fire at the mill", 1), m), "regex anchored no match");
    CHECK(!ruleProblem(R(Kind::Regex, "(")).empty() && !matchEvent(R(Kind::Regex, "("), pager("(", 1), m), "bad regex is a problem and never matches");
    // call sign
    CHECK(matchEvent(R(Kind::CallSign, "ba-123"), adsb("406A12", "BA123"), m), "call sign without dashes/case");
    CHECK(matchEvent(R(Kind::CallSign, "BA*"), adsb("406A12", "BA123"), m), "call sign prefix");
    CHECK(!matchEvent(R(Kind::CallSign, "BA12"), adsb("406A12", "BA123"), m), "call sign is equality, not contains");
    // id: usual fields and an explicit column
    CHECK(matchEvent(R(Kind::Id, "406a12"), adsb("406A12", "X"), m), "ICAO hex equality");
    CHECK(matchEvent(R(Kind::Id, "1234", "POCSAG"), pager("x", 1234), m), "capcode equality, numeric field");
    CHECK(!matchEvent(R(Kind::Id, "123"), pager("x", 1234), m), "id is exact");
    CHECK(!matchEvent(R(Kind::Id, "7700"), adsb("1", "X"), m), "squawk is not a usual id field");
    CHECK(matchEvent(R(Kind::Id, "7700", "", "squawk"), adsb("1", "X"), m), "explicit column");
    // per mode, disabled, any decode
    CHECK(!matchEvent(R(Kind::Text, "fire", "ADS-B"), pager("fire", 1), m), "other mode filtered");
    CHECK(matchEvent(R(Kind::Text, "fire", "pocsag"), pager("fire", 1), m), "mode name any case");
    Rule off = R(Kind::AnyDecode, ""); off.enabled = false;
    CHECK(!matchEvent(off, pager("x", 1), m), "disabled rule");
    CHECK(matchEvent(R(Kind::AnyDecode, ""), pager("x", 1), m) && ruleProblem(R(Kind::AnyDecode, "")).empty(), "any decode");
    CHECK(!ruleProblem(R(Kind::Text, "")).empty(), "empty pattern is a problem");
    Kind k; CHECK(kindFromName("regex", k) && k == Kind::Regex && !kindFromName("zz", k), "kind names");

    // planner: pre/post window
    Planner p; Settings s; s.preSec = 5; s.postSec = 10; p.setSettings(s);
    p.onMatch(100, "r1", "a", "ADS-B", 1090e6);
    CHECK(p.poll(109.9).empty(), "window still open before t+post");
    std::vector<Clip> c = p.poll(110);
    CHECK(c.size() == 1 && std::fabs(c[0].start - 95) < 1e-9 && std::fabs(c[0].end - 110) < 1e-9 && c[0].mode == "ADS-B", "clip is 5 s before to 10 s after");
    CHECK(p.poll(200).empty() && !p.open(), "nothing left");
    // extension while matches keep coming, merge of overlapping triggers
    p.onMatch(100, "r1", "a", "POCSAG", 152e6);
    p.onMatch(108, "r2", "b", "POCSAG", 152e6);
    p.onMatch(116, "r1", "c", "POCSAG", 152e6);   // its pre-window (111) is still inside the open end (118)
    CHECK(p.poll(125).empty(), "extended: still open at 125");
    c = p.poll(126);
    CHECK(c.size() == 1 && c[0].matches.size() == 3 && std::fabs(c[0].start - 95) < 1e-9 && std::fabs(c[0].end - 126) < 1e-9, "three matches merge into one clip (%zu)", c.empty() ? 0 : c[0].matches.size());
    // two apart stay apart
    p.onMatch(100, "r", "a", "X", 1); p.onMatch(130, "r", "b", "X", 1);
    c = p.poll(200);
    CHECK(c.size() == 2 && c[0].end <= c[1].start, "separate triggers make two clips");
    // touching windows merge (pre == previous post end)
    p.onMatch(100, "r", "a", "X", 1); p.onMatch(115, "r", "b", "X", 1);
    c = p.poll(300);
    CHECK(c.size() == 1, "windows that touch merge (%zu)", c.size());
    // ring limit cuts the pre-trigger
    s.ringSec = 3; p.setSettings(s);
    p.onMatch(100, "r", "a", "X", 1);
    c = p.poll(300);
    CHECK(c.size() == 1 && std::fabs(c[0].start - 97) < 1e-9, "pre-trigger bounded by the ring");
    // length limit splits a long run
    s.ringSec = 0; s.maxClipSec = 40; p.setSettings(s);
    for (int t = 100; t <= 200; t += 8) p.onMatch(t, "r", "a", "X", 1);
    c = p.poll(1000);
    bool ok = c.size() >= 3;
    for (size_t i = 0; i < c.size(); i++) { if (c[i].end - c[i].start > 40 + 1e-9) ok = false; if (i && c[i].start < c[i - 1].end - 1e-9) ok = false; }
    CHECK(ok, "a long run is split into clips of at most 40 s, none overlapping (%zu clips)", c.size());

    // eviction
    std::vector<ClipFile> f = {{"c", 10, 3}, {"a", 10, 1}, {"b", 10, 2}, {"d", 10, 4}};
    std::vector<std::string> ev = planEviction(f, 2, 0);
    CHECK(ev.size() == 2 && ev[0] == "a" && ev[1] == "b", "oldest first by count");
    ev = planEviction(f, 0, 25);
    CHECK(ev.size() == 2 && ev[0] == "a", "by bytes: 40 -> 20 <= 25 after two");
    ev = planEviction(f, 0, 1);
    CHECK(ev.size() == 3 && ev.back() == "c", "the newest clip always stays");
    CHECK(planEviction(f, 0, 0).empty() && planEviction({}, 1, 1).empty(), "no limits, no files");

    // SigMF annotation
    Clip cl; cl.start = 95; cl.end = 110; cl.matches.push_back({100, "Fire \"rule\"", "text: fire at mill"});
    const std::string meta = "{\"global\":{\"core:sample_rate\":1000},\"captures\":[],\"annotations\":[]}";
    std::string o = sigmfAddTriggerAnnotations(meta, cl, 1000, 15000);
    CHECK(o.find("\"core:sample_start\":5000") != std::string::npos && o.find("\"core:label\":\"trigger\"") != std::string::npos, "annotation at the match sample: %s", o.c_str());
    CHECK(o.find("Fire \\\"rule\\\": text: fire at mill") != std::string::npos, "comment holds rule and matched text, escaped");
    CHECK(o.find("[{") != std::string::npos && o.back() == '}' && o.find("\"annotations\":[{") != std::string::npos && o.find("}]}") != std::string::npos, "empty array filled");
    std::string o2 = sigmfAddTriggerAnnotations(o, cl, 1000, 15000);
    CHECK(o2.find("},{\"core:sample_start\"") != std::string::npos, "second annotation appended with a comma");
    std::string o3 = sigmfAddTriggerAnnotations("{\"global\":{}}", cl, 1000, 15000);
    CHECK(o3.find(",\"annotations\":[{") != std::string::npos && o3.back() == '}', "array created when missing: %s", o3.c_str());
    CHECK(sigmfAddTriggerAnnotations("not json", cl, 1000, 15000) == "not json", "non-JSON unchanged");
    return testSummary("trigger");
}

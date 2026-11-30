// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The ATSC 3.0 programme guide (A/332 ESG): SGDU units built here (Service, Content and Schedule fragments of an invented multiplex) are read
// into EsgStore, and the programmes come out per SLT service with UTC times; newer versions replace older ones, damaged units are refused.
#include "dect2/atsc3/atsc3_esg.h"
#include "dect2/tv/epg.h"
#include <cstdio>
#include <cstring>
#include <string>
#include <tuple>
#include <vector>

using namespace dect2;
using namespace dect2::atsc3;

static int fails = 0;
#define CHECK(c, m) do { if (!(c)) { printf("FAIL: %s\n", m); fails++; } } while (0)

static void put32(std::vector<uint8_t>& v, uint32_t x) { for (int s = 24; s >= 0; s -= 8) v.push_back((uint8_t)(x >> s)); }

// An SGDU (OMA BCAST SG 5.4.1.4): header, fragment table, payload of XML fragments (encoding 0, type, string)
static std::vector<uint8_t> sgdu(const std::vector<std::pair<int, std::string>>& frags) {
    std::vector<uint8_t> pay;
    std::vector<uint32_t> offs;
    for (auto& f : frags) {
        offs.push_back((uint32_t)pay.size());
        pay.push_back(0);
        pay.push_back((uint8_t)f.first);
        pay.insert(pay.end(), f.second.begin(), f.second.end());
        pay.push_back(0);
    }
    std::vector<uint8_t> u;
    put32(u, 0);
    u.push_back(0); u.push_back(0);
    u.push_back(0); u.push_back(0); u.push_back((uint8_t)frags.size());
    for (size_t i = 0; i < frags.size(); i++) { put32(u, 1000 + (uint32_t)i); put32(u, 0); put32(u, offs[i]); }
    u.insert(u.end(), pay.begin(), pay.end());
    return u;
}

static const char* NS = "xmlns=\"urn:oma:xml:bcast:sg:fragments:1.0\" xmlns:sa=\"tag:atsc.org,2016:XMLSchemas/ATSC3/SA/1.0/\"";

static std::string service(const char* id, const char* gsid, int major, int minor) {
    char b[1024];
    snprintf(b, sizeof b, "<?xml version=\"1.0\"?><Service %s id=\"%s\" version=\"0\" globalServiceID=\"%s\"><ServiceType>228</ServiceType><Name text=\"X\"/>"
             "<PrivateExt><sa:ATSC3ServiceExtension><sa:MajorChannelNum>%d</sa:MajorChannelNum><sa:MinorChannelNum>%d</sa:MinorChannelNum>"
             "</sa:ATSC3ServiceExtension></PrivateExt></Service>", NS, id, gsid, major, minor);
    return b;
}
static std::string content(const char* id, int ver, const std::string& names, const char* desc) {
    char b[2048];
    snprintf(b, sizeof b, "<Content %s id=\"%s\" version=\"%d\"><ServiceReference idRef=\"x\"/>%s<Description xml:lang=\"en\" text=\"%s\"/></Content>", NS, id, ver, names.c_str(), desc);
    return b;
}
// start, end: NTP seconds
static std::string schedule(const char* id, const char* svc, const std::vector<std::tuple<const char*, int64_t, int64_t>>& w) {
    std::string s = std::string("<Schedule ") + NS + " id=\"" + id + "\" version=\"0\"><ServiceReference idRef=\"" + svc + "\"/>";
    for (auto& x : w) {
        char b[256];
        snprintf(b, sizeof b, "<ContentReference idRef=\"%s\"><PresentationWindow startTime=\"%lld\" endTime=\"%lld\" duration=\"%lld\"/></ContentReference>",
                 std::get<0>(x), (long long)std::get<1>(x), (long long)std::get<2>(x), (long long)(std::get<2>(x) - std::get<1>(x)));
        s += b;
    }
    return s + "</Schedule>";
}

int main() {
    const int64_t ntp = 2208988800LL;
    const int64_t t0 = 1786021200;   // 2026-08-06 13:00:00 UTC
    std::vector<SltService> slt(3);
    slt[0].serviceId = 5; slt[0].category = 1; slt[0].majorChannel = 7; slt[0].minorChannel = 1; slt[0].globalId = "https://example.org/a";
    slt[1].serviceId = 9; slt[1].category = 1; slt[1].majorChannel = 30; slt[1].minorChannel = 2;   // no global id: found by its channel number
    slt[2].serviceId = 65024; slt[2].category = 4;

    EsgStore st;
    const auto u1 = sgdu({{1, service("svc-1", "https://example.org/a", 99, 9)}, {1, service("svc-2", "", 30, 2)},
                          {2, content("c-1", 0, "<Name xml:lang=\"en\" text=\"Morning News\"/>", "The day&#39;s news &amp; weather")},
                          {2, content("c-2", 0, "<Name xml:lang=\"en\" text=\"Quiz Hour\"/><Name xml:lang=\"spa\" text=\"La hora del concurso\"/>", "Questions")},
                          {3, schedule("s-1", "svc-1", {{"c-1", t0 + ntp, t0 + 3600 + ntp}, {"c-2", t0 + 3600 + ntp, t0 + 5400 + ntp}})},
                          {3, schedule("s-2", "svc-2", {{"c-2", t0 + ntp, t0 + 1800 + ntp}, {"c-missing", t0 + 1800 + ntp, t0 + 3600 + ntp}})}});
    std::vector<SgFragment> fr;
    CHECK(parseSgdu(u1.data(), u1.size(), fr) && fr.size() == 6 && fr[2].type == 2, "an SGDU with six fragments is read");
    CHECK(st.pushObject(u1) == 6, "six new fragments");
    auto ev = st.events(slt);
    printf("  guide: %zu services, %zu + %zu programmes\n", ev.size(), ev[5].size(), ev[9].size());
    CHECK(ev.size() == 2 && ev.count(5) && ev.count(9), "both services found, one by its global id, one by its channel number");
    CHECK(ev[5].size() == 2 && ev[5][0].title == "Morning News" && ev[5][0].start == t0 && ev[5][0].duration == 3600, "the first programme, its time in UTC");
    CHECK(ev[5][0].text == "The day's news & weather", "the description, entities decoded");
    CHECK(ev[5][1].title == "Quiz Hour" && ev[5][1].start == t0 + 3600 && ev[5][1].duration == 1800, "the second programme follows it");
    CHECK(ev[9].size() == 1, "a programme whose Content has not arrived is left out");
    CHECK(ev[5][0].eventId != ev[5][1].eventId && ev[5][1].eventId != ev[9][0].eventId, "every showing has an event number of its own");

    // the delivery descriptor (SGDD) lists every fragment: the guide is whole when all of them are here
    {
        auto sgdd = [](const std::vector<const char*>& ids) {
            std::string x = "<?xml version=\"1.0\"?><ServiceGuideDeliveryDescriptor xmlns=\"tag:atsc.org,2016:XMLSchemas/ATSC3/SA/1.0/\" id=\"sgdd-g0\" version=\"1\"><DescriptorEntry>"
                            "<ServiceGuideDeliveryUnit contentLocation=\"u\" transportObjectID=\"7\">";
            int n = 0;
            for (const char* id : ids) x += std::string("<Fragment transportID=\"") + std::to_string(++n) + "\" id=\"" + id + "\" version=\"0\" fragmentEncoding=\"0\" fragmentType=\"" + (id[0] == 'c' ? "2" : id[1] == 'v' ? "1" : "3") + "\"/>";
            x += "</ServiceGuideDeliveryUnit></DescriptorEntry></ServiceGuideDeliveryDescriptor>";
            return std::vector<uint8_t>(x.begin(), x.end());
        };
        EsgStore w;
        CHECK(!w.complete(), "no descriptor yet: not known to be whole");
        w.pushObject(u1);
        CHECK(!w.complete(), "fragments without a descriptor: still not known");
        w.pushObject(sgdd({"svc-1", "svc-2", "c-1", "c-2", "s-1", "s-2", "c-3"}));
        CHECK(!w.complete(), "a listed fragment is missing: not whole");
        w.pushObject(sgdu({{2, content("c-3", 0, "<Name xml:lang=\"en\" text=\"Late Film\"/>", "")}}));
        CHECK(w.complete(), "every listed fragment is here: whole");
    }

    // the same unit again changes nothing; a newer version of a Content replaces it
    CHECK(st.pushObject(u1) == 0, "a repeat is not new");
    const auto u2 = sgdu({{2, content("c-1", 3, "<Name xml:lang=\"en\" text=\"Morning News Extra\"/>", "Longer today")}});
    CHECK(st.pushObject(u2) == 1 && st.events(slt)[5][0].title == "Morning News Extra", "a newer version replaces the programme's name");
    const auto u3 = sgdu({{2, content("c-1", 1, "<Name xml:lang=\"en\" text=\"Old\"/>", "")}});
    CHECK(st.pushObject(u3) == 0 && st.events(slt)[5][0].title == "Morning News Extra", "an older version does not");

    // the preferred guide language picks the Spanish name where there is one
    epgSetPreferredLanguage("spa");
    EsgStore es;
    es.pushObject(u1);
    auto ev2 = es.events(slt);
    CHECK(ev2[5][1].title == "La hora del concurso" && ev2[5][1].lang == "spa", "the preferred language");
    CHECK(ev2[5][0].title == "Morning News", "a programme without that language keeps its own");
    epgSetPreferredLanguage("");

    // damaged units: cut short, an offset beyond the end, a fragment count too large
    for (size_t cut : {size_t(5), size_t(20), u1.size() / 2}) {
        std::vector<uint8_t> d(u1.begin(), u1.begin() + cut);
        std::vector<SgFragment> f2;
        const bool ok = parseSgdu(d.data(), d.size(), f2);
        CHECK(!ok, "a unit cut short is refused");
    }
    std::vector<uint8_t> bad = u1;
    bad[8] = 0xff;
    std::vector<SgFragment> f3;
    CHECK(!parseSgdu(bad.data(), bad.size(), f3), "a fragment count beyond the unit is refused");
    CHECK(EsgStore().pushObject(std::vector<uint8_t>{0x1f, 0x8b, 1, 2, 3}) == 0, "broken gzip is refused");
    CHECK(EsgStore().pushObject(std::vector<uint8_t>{'<', '?', 'x'}) == 0, "the SGDD (XML) is not a unit");

    printf("atsc3 esg: %s\n", fails ? "FAILED" : "ok");
    return fails ? 1 : 0;
}

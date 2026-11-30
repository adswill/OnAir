// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// DVB-T2 delivery descriptor (every cell and frequency, with and without TFS) read from a NIT, and the following-event title of
// other-transport present/following EIT (table 0x4F). Sections are hand-built; field positions follow the parsers in si_tables.cpp.
#include "dect2/tv/si_tables.h"
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace dect2::dvbsi { // names are not under test: the stub returns the raw bytes
std::string dvbText(const unsigned char* p, int n, const TextContext&) { return std::string((const char*)p, (size_t)n); }
}

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static void put32(std::vector<uint8_t>& v, uint32_t x) { v.push_back(x >> 24); v.push_back(x >> 16); v.push_back(x >> 8); v.push_back(x); }

// NIT (table 0x40) carrying one transport stream whose descriptor loop is d
static std::vector<uint8_t> nitWith(const std::vector<uint8_t>& d) {
    std::vector<uint8_t> s = {0x40, 0xF0, 0x00, 0x00, 0x01, 0xC1, 0x00, 0x00, 0xF0, 0x00};   // network descriptor loop length 0
    const size_t tll = 6 + d.size();
    s.push_back(0xF0 | (uint8_t)(tll >> 8)); s.push_back((uint8_t)tll);                     // transport_stream_loop_length
    s.push_back(0x00); s.push_back(0x42); s.push_back(0x00); s.push_back(0x01);            // tsid 0x0042, onid 0x0001
    s.push_back(0xF0 | (uint8_t)(d.size() >> 8)); s.push_back((uint8_t)d.size());          // transport_descriptors_length
    s.insert(s.end(), d.begin(), d.end());
    s.insert(s.end(), 4, 0);                                                                // CRC (checked by the caller)
    return s;
}

// present/following or schedule EIT section for service 0x0101 on transport 0x0202, original network 0x0203, one short event
static std::vector<uint8_t> eitSection(uint8_t tid, uint8_t sectionNo, int running, const char* name4) {
    std::vector<uint8_t> s = {tid, 0xF0, 0x00, 0x01, 0x01, 0xC1, sectionNo, 0x01, 0x02, 0x02, 0x02, 0x03, 0x00, 0x00};
    s.push_back(0x00); s.push_back(0x01);                                                   // event_id
    s.push_back(0xC0); s.push_back(0x79); s.push_back(0x12); s.push_back(0x00); s.push_back(0x00);   // start (MJD + time)
    s.push_back(0x01); s.push_back(0x00); s.push_back(0x00);                                // duration
    const uint8_t dl = 10;                                                                  // one short event descriptor: 2 + 8 bytes
    s.push_back((uint8_t)((running << 5) | 0x00)); s.push_back(dl);
    s.push_back(0x4D); s.push_back(8); s.push_back('e'); s.push_back('n'); s.push_back('g'); s.push_back(4);
    for (int k = 0; k < 4; k++) s.push_back((uint8_t)name4[k]);
    s.insert(s.end(), 4, 0);                                                                // CRC
    return s;
}

int main() {
    using namespace dect2;

    // 1. T2 delivery descriptor, tfs 0: two cells, one centre frequency each (units of 10 Hz on the wire: 47400000 = 474.0 MHz)
    {
        std::vector<uint8_t> d = {0x7F, 20, 0x04, 0x07, 0x12, 0x34, 0x00, 0x00};              // ext tag, plp 7, T2_system_id 0x1234, bw/flags, tfs 0
        d.push_back(0x00); d.push_back(0x10); put32(d, 47400000); d.push_back(0x00);          // cell 0x0010, no subcells
        d.push_back(0x00); d.push_back(0x11); put32(d, 47800000); d.push_back(0x00);          // cell 0x0011
        SiCollector c;
        const std::vector<uint8_t> nit = nitWith(d);
        c.section(0x10, nit.data(), (int)nit.size());
        SiSnapshot snap = c.snapshot();
        CHECK(snap.networks.size() == 1);
        if (snap.networks.size() == 1 && snap.networks[0].transponders.size() == 1) {
            const SiTransponder& t = snap.networks[0].transponders[0];
            CHECK(t.kind == 4);
            CHECK(t.t2PlpId == 7);
            CHECK(t.t2SystemId == 0x1234);
            CHECK(t.t2Cells.size() == 2);
            if (t.t2Cells.size() == 2) {
                CHECK(t.t2Cells[0].cellId == 0x10 && t.t2Cells[0].freqMhz.size() == 1 && std::fabs(t.t2Cells[0].freqMhz[0] - 474.0) < 1e-6);
                CHECK(t.t2Cells[1].cellId == 0x11 && t.t2Cells[1].freqMhz.size() == 1 && std::fabs(t.t2Cells[1].freqMhz[0] - 478.0) < 1e-6);
            }
            CHECK(std::fabs(t.freqMhz - 474.0) < 1e-6);
        }
    }

    // 2. T2 delivery descriptor, tfs 1: one cell with a frequency loop of two frequencies and one subcell
    {
        std::vector<uint8_t> d = {0x7F, 23, 0x04, 0x07, 0x12, 0x34, 0x00, 0x01};              // tfs 1
        d.push_back(0x00); d.push_back(0x20); d.push_back(8); put32(d, 47400000); put32(d, 47800000);   // frequency_loop_length 8
        d.push_back(5); d.push_back(0x01); put32(d, 48000000);                                  // subcell: cell_id_extension, transposer
        SiCollector c;
        c.section(0x10, nitWith(d).data(), (int)nitWith(d).size());
        SiSnapshot snap = c.snapshot();
        if (snap.networks.size() == 1 && snap.networks[0].transponders.size() == 1) {
            const SiTransponder& t = snap.networks[0].transponders[0];
            CHECK(t.t2Cells.size() == 1);
            if (t.t2Cells.size() == 1) {
                CHECK(t.t2Cells[0].cellId == 0x20);
                CHECK(t.t2Cells[0].freqMhz.size() == 2);
                if (t.t2Cells[0].freqMhz.size() == 2) {
                    CHECK(std::fabs(t.t2Cells[0].freqMhz[0] - 474.0) < 1e-6);
                    CHECK(std::fabs(t.t2Cells[0].freqMhz[1] - 478.0) < 1e-6);
                }
            }
        } else CHECK(false);
    }

    // 3. Other-transport present/following: section 0 gives the now title, section 1 the following title
    {
        SiCollector c;
        std::vector<uint8_t> now = eitSection(0x4F, 0, 4, "Now1");
        std::vector<uint8_t> next = eitSection(0x4F, 1, 1, "Next");
        c.section(0x12, now.data(), (int)now.size());
        c.section(0x12, next.data(), (int)next.size());
        SiSnapshot snap = c.snapshot();
        CHECK(snap.eitOther.size() == 1);
        if (snap.eitOther.size() == 1) {
            CHECK(snap.eitOther[0].sid == 0x0101 && snap.eitOther[0].tsid == 0x0202);
            CHECK(snap.eitOther[0].nowTitle == "Now1");
            CHECK(snap.eitOther[0].nextTitle == "Next");
            CHECK(snap.eitOther[0].events == 2);
        }
    }

    // 4. A following event in a section 1 that is not present/following (schedule table 0x60) does not become the next title
    {
        SiCollector c;
        std::vector<uint8_t> sched = eitSection(0x60, 1, 1, "Sched");
        c.section(0x12, sched.data(), (int)sched.size());
        SiSnapshot snap = c.snapshot();
        CHECK(snap.eitOther.size() == 1);
        if (snap.eitOther.size() == 1) CHECK(snap.eitOther[0].nextTitle.empty());
    }

    if (fails == 0) std::printf("test_gap_dvbt: all checks passed\n");
    return fails == 0 ? 0 : 1;
}

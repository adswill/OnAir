// PMT CA descriptors (tag 0x09), the system software update selector (data_broadcast_id 0x000A) and the UNT header. Hand-built sections.
#include "dect2/tv/pmt_ca_ssu.h"
#include "dect2/tv/ts.h"
#include <cstdio>
#include <cstring>
#include <vector>

using namespace dect2;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

// one section (body from table_id, without CRC) in a single TS packet on pid, PUSI set, pointer field 0
static void feedSection(TsDemux& d, int pid, std::vector<uint8_t> body, int& cc) {
    const uint32_t crc = mpegCrc32(body.data(), (int)body.size());
    body.push_back(crc >> 24); body.push_back(crc >> 16); body.push_back(crc >> 8); body.push_back(crc);
    uint8_t p[188];
    std::memset(p, 0xFF, sizeof p);
    p[0] = 0x47; p[1] = (uint8_t)(0x40 | (pid >> 8)); p[2] = (uint8_t)(pid & 0xFF); p[3] = (uint8_t)(0x10 | (cc++ & 15)); p[4] = 0;
    std::memcpy(p + 5, body.data(), body.size());
    d.feed(p);
}

int main() {
    // programme CA 0x0B00 (ECM 0x0123); video ES 0x0100 with CA 0x1702 (ECM 0x0456); data ES 0x0200 with a software update selector
    std::vector<uint8_t> p = {
        0x02, 0xB0, 0x00,                                   // table_id, section_length (patched below)
        0x00, 0x01, 0xC1, 0x00, 0x00,                       // programme 1, version, section numbers
        0xE1, 0x00,                                         // PCR PID 0x0100
        0xF0, 0x06, 0x09, 0x04, 0x0B, 0x00, 0xE1, 0x23,     // program_info: CA 0x0B00, CA_PID 0x0123
        0x02, 0xE1, 0x00, 0xF0, 0x06, 0x09, 0x04, 0x17, 0x02, 0xE4, 0x56,   // ES 0x0100: CA 0x1702, CA_PID 0x0456
        0x0B, 0xE2, 0x00, 0xF0, 0x0D,                       // ES 0x0200 (DSM-CC), ES_info 13 bytes:
        0x66, 0x0B, 0x00, 0x0A,                             //   data_broadcast_id 0x000A
        0x08, 0xAB, 0xCD, 0x12, 0xF2, 0xE5, 0x02, 0x12, 0x34   //   OUI loop 8 bytes: OUI ABCD12, type 2, version 5, selector 1234
    };
    for (int k = 0; k < 4; ++k) p.push_back(0);             // CRC_32
    const int sl = (int)p.size() - 3;
    p[1] = (uint8_t)(0xB0 | ((sl >> 8) & 0x0F));
    p[2] = (uint8_t)(sl & 0xFF);

    PmtSignalling g;
    CHECK(parsePmtSignalling(p.data(), (int)p.size(), g));
    CHECK(g.ca.size() == 2);
    if (g.ca.size() == 2) {
        CHECK(g.ca[0].caSystemId == 0x0B00 && g.ca[0].caPid == 0x0123 && g.ca[0].esPid == -1);
        CHECK(g.ca[1].caSystemId == 0x1702 && g.ca[1].caPid == 0x0456 && g.ca[1].esPid == 0x0100);
    }
    CHECK(g.ssu.size() == 1);
    if (g.ssu.size() == 1) {
        const PmtSsu& s = g.ssu[0];
        CHECK(s.esPid == 0x0200 && s.oui == 0xABCD12 && s.updateType == 2 && s.versioned && s.version == 5);
        CHECK(s.selector.size() == 2 && s.selector[0] == 0x12 && s.selector[1] == 0x34);
        CHECK(std::strcmp(ssuUpdateTypeName(s.updateType), "carousel + UNT") == 0);
    }

    // data_broadcast_id other than 0x000A: no software update entry, the CA entries stay
    std::vector<uint8_t> q = p;
    q[37] = 0x0B;                                           // the 0x66 descriptor starts at index 34: data_broadcast_id low byte
    PmtSignalling h;
    CHECK(parsePmtSignalling(q.data(), (int)q.size(), h));
    CHECK(h.ssu.empty() && h.ca.size() == 2);

    // too short, or not a PMT: rejected
    CHECK(!parsePmtSignalling(p.data(), 8, h));
    std::vector<uint8_t> r = p;
    r[0] = 0x42;
    CHECK(!parsePmtSignalling(r.data(), (int)r.size(), h));

    // UNT header: action 0x01 (system software update), OUI ABCD12, version 3, section 0 of 2
    std::vector<uint8_t> u = {0x4B, 0x70, 0x0E, 0x01, 0x00, 0xC7, 0x00, 0x02, 0xAB, 0xCD, 0x12, 0x00};
    PmtUnt t;
    CHECK(parseUntHeader(u.data(), (int)u.size(), t));
    CHECK(t.actionType == 1 && t.oui == 0xABCD12 && t.version == 3 && t.section == 0 && t.lastSection == 2);
    u[0] = 0x4A;
    CHECK(!parseUntHeader(u.data(), (int)u.size(), t));

    // through TsDemux: PAT (program 1 -> PMT 0x100), then the PMT with a CA_descriptor in the programme loop (CA 0x0B00, ECM 0x0123), one in the
    // video loop (CA 0x1702, ECM 0x0456) and the software update selector on the DSM-CC ES 0x0200; the service record carries all of them
    {
        TsDemux d;
        int cc = 0;
        feedSection(d, 0, {0x00, 0xB0, 13, 0x00, 0x01, 0xC1, 0, 0, 0x00, 0x01, 0xE1, 0x00}, cc);
        std::vector<uint8_t> pmt = {0x02, 0xB0, 0, 0x00, 0x01, 0xC1, 0, 0, 0xE1, 0x01, 0xF0, 0x06, 0x09, 0x04, 0x0B, 0x00, 0xE1, 0x23,   // programme CA
                                    0x02, 0xE1, 0x00, 0xF0, 0x06, 0x09, 0x04, 0x17, 0x02, 0xE4, 0x56,                                   // video ES 0x0100: CA 0x1702
                                    0x0B, 0xE2, 0x00, 0xF0, 0x0D, 0x66, 0x0B, 0x00, 0x0A, 0x08, 0xAB, 0xCD, 0x12, 0xF2, 0xE5, 0x02, 0x12, 0x34};   // ES 0x0200: update
        pmt[2] = (uint8_t)(pmt.size() - 3 + 4);
        feedSection(d, 0x100, pmt, cc);
        const TsSnapshot sn = d.snapshot();
        CHECK(sn.services.size() == 1);
        if (sn.services.size() == 1) {
            const TsService& sv = sn.services[0];
            CHECK(sv.havePmt && sv.ca.size() == 2 && sv.ssu.size() == 1);
            if (sv.ca.size() == 2) {
                CHECK(sv.ca[0].caSystemId == 0x0B00 && sv.ca[0].caPid == 0x0123 && sv.ca[0].esPid == -1);
                CHECK(sv.ca[1].caSystemId == 0x1702 && sv.ca[1].caPid == 0x0456 && sv.ca[1].esPid == 0x0100);
            }
            if (sv.ssu.size() == 1) CHECK(sv.ssu[0].esPid == 0x0200 && sv.ssu[0].oui == 0xABCD12 && sv.ssu[0].version == 5);
        }
    }

    if (fails) std::printf("w4_dvbssu FAIL (%d)\n", fails); else std::printf("w4_dvbssu PASS\n");
    return fails ? 1 : 0;
}

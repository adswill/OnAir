// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// GSM cell broadcast on the CBCH: blocks, pages, multi page messages in the 7 bit alphabet (with an extension character) and in UCS-2, the null and
// schedule blocks, a wrong LPD, the serial number and message id categories, read from hand-built blocks. No signal.
#include "dect2/gsmr/gsmr_cbch.h"
#include <array>
#include <cstring>
using namespace dect2::gsmr;
#include "../common/test_util.h"

using Blk = std::array<uint8_t, 23>;

static Blk block(int seq, bool last, const uint8_t* payload22) {
    Blk b{};
    b[0] = (uint8_t)(0x20 | (last ? 0x10 : 0) | seq);
    std::memcpy(&b[1], payload22, 22);
    return b;
}

// the four blocks of a page
static std::array<Blk, 4> page(uint16_t serial, uint16_t id, uint8_t dcs, int no, int total, const uint8_t* content82) {
    uint8_t raw[88] = {0};
    raw[0] = (uint8_t)(serial >> 8); raw[1] = (uint8_t)serial; raw[2] = (uint8_t)(id >> 8); raw[3] = (uint8_t)id;
    raw[4] = dcs; raw[5] = (uint8_t)(no << 4 | total);
    std::memcpy(&raw[6], content82, 82);
    std::array<Blk, 4> out;
    for (int i = 0; i < 4; i++) out[(size_t)i] = block(i, i == 3, &raw[i * 22]);
    return out;
}

// septets (already alphabet indices) packed LSB first, padded with CR (0x0D) to 93 septets
static void pack7(const std::vector<uint8_t>& sept, uint8_t* out82) {
    std::memset(out82, 0, 82);
    for (int i = 0; i < 93; i++) {
        const unsigned v = i < (int)sept.size() ? sept[(size_t)i] : 0x0D;
        const int bit = i * 7, o = bit >> 3, sh = bit & 7;
        out82[o] |= (uint8_t)(v << sh);
        if (sh > 1 && o + 1 < 82) out82[o + 1] |= (uint8_t)(v >> (8 - sh));
    }
}

static std::vector<uint8_t> ascii7(const char* s) {   // plain ASCII letters, digits and space are the same in the default alphabet
    std::vector<uint8_t> v;
    for (; *s; s++) v.push_back((uint8_t)*s);
    return v;
}

using Result = CbchState::Result;
static Result feedAll(CbchState& st, const std::array<Blk, 4>& p, int64_t t) {
    CbchState::Result r = CbchState::Result::None;
    for (const auto& b : p) r = st.feed(b.data(), t);
    return r;
}

int main() {
    // block header: LPD 01, last flag, sequence
    {
        uint8_t b[23] = {0x33};   // 01 1 0011: LPD 1, last, seq 3
        CbchHdr h = parseCbchHdr(b);
        CHECK(h.type == CbchType::Data && h.seq == 3 && h.last, "data block 3 with the last flag");
        b[0] = 0x2F; h = parseCbchHdr(b); CHECK(h.type == CbchType::Null, "0x2F is the null block");
        b[0] = 0x28; h = parseCbchHdr(b); CHECK(h.type == CbchType::Schedule && !h.last, "0x28 is a schedule block");
        b[0] = 0x2B + 1; h = parseCbchHdr(b); CHECK(h.type == CbchType::Reserved, "sequence 12 is reserved");
        b[0] = 0x40; h = parseCbchHdr(b); CHECK(h.type == CbchType::Bad, "LPD 10 is rejected");
        b[0] = 0x00; h = parseCbchHdr(b); CHECK(h.type == CbchType::Bad, "LPD 00 is rejected");
    }
    // serial number and message id categories
    {
        const CbSerial s = splitSerial(0xC000 | (0x2A5 << 4) | 7);
        CHECK(s.scope == 3 && s.code == 0x2A5 && s.update == 7, "serial split %d / %d / %d", s.scope, s.code, s.update);
        CHECK(splitSerial(0x4000).scope == 1 && splitSerial(0x8000).scope == 2 && splitSerial(0).scope == 0, "scopes 0 - 2");
        CHECK(std::strstr(cbCategory(4352), "ETWS") && std::strstr(cbCategory(4359), "ETWS"), "4352 - 4359 are ETWS");
        CHECK(*cbCategory(4370) && *cbCategory(4399) && std::strstr(cbCategory(4399), "warning"), "4370 - 4399 are public warnings");
        CHECK(*cbCategory(4360) == 0 && *cbCategory(4400) == 0 && *cbCategory(50) == 0, "other ids have no category");
    }
    // 7 bit, two pages, the euro sign (0x1B 0x65) and a CR line break, DCS 0x01 (English)
    {
        CbchState st;
        std::vector<uint8_t> a = ascii7("ALERT: flood warning for the river valley. Move to higher ground now and stay away from");
        a.push_back(0x20);   // trailing spaces are text, only CR is padding
        a.push_back(0x20);
        CHECK(a.size() <= 93, "page 1 fits (%zu septets)", a.size());
        uint8_t c1[82], c2[82];
        pack7(a, c1);
        std::vector<uint8_t> b = ascii7("the water. Aid: ");
        b.push_back(0x1B); b.push_back(0x65);   // euro
        b.push_back(0x35);                      // 5
        b.push_back(0x0D);                      // CR inside the text
        for (char ch : std::string("ok")) b.push_back((uint8_t)ch);
        pack7(b, c2);
        const uint16_t serial = (uint16_t)(0xC000 | (123 << 4) | 2), id = 4371;
        CHECK(feedAll(st, page(serial, id, 0x01, 1, 2, c1), 100) == Result::Page && st.messages.empty(), "first of two pages: no message yet");
        CHECK(feedAll(st, page(serial, id, 0x01, 2, 2, c2), 101) == Result::Message && st.messages.size() == 1, "second page completes the message");
        const CbMessage& m = st.messages[0];
        const std::string want = std::string(a.begin(), a.end()) + "the water. Aid: \xE2\x82\xAC" "5\rok";
        CHECK(m.text == want, "7 bit text with the euro sign: '%s'", m.text.c_str());
        CHECK(m.msgId == 4371 && m.serial == serial && m.pages == 2 && m.lang == "en", "id, serial, pages, language en");
        // the same serial again: no new message, a count
        CHECK(feedAll(st, page(serial, id, 0x01, 1, 2, c1), 110) == Result::Page && feedAll(st, page(serial, id, 0x01, 2, 2, c2), 111) == Result::Page, "repeat is not a new message");
        CHECK(st.messages.size() == 1 && st.messages[0].count == 2 && st.messages[0].wall == 111, "repeat counted");
        // update number 3: a new message
        const uint16_t s2 = (uint16_t)((serial & 0xFFF0) | 3);
        CHECK(feedAll(st, page(s2, id, 0x01, 1, 2, c1), 120) == Result::Page && feedAll(st, page(s2, id, 0x01, 2, 2, c2), 121) == Result::Message, "new update number is a new message");
        CHECK(st.messages.size() == 2 && st.messages[0].serial == s2, "newest first");
    }
    // pages in the wrong order still assemble
    {
        CbchState st;
        uint8_t c1[82], c2[82];
        pack7(ascii7("PAGE ONE "), c1); pack7(ascii7("PAGE TWO"), c2);
        feedAll(st, page(0x1230, 1000, 0x0F, 2, 2, c2), 1);
        CHECK(feedAll(st, page(0x1230, 1000, 0x0F, 1, 2, c1), 2) == Result::Message, "page 2 then page 1 completes");
        CHECK(st.messages[0].text.find("PAGE ONE ") == 0 && st.messages[0].text.size() > 9, "pages joined in order: '%s'", st.messages[0].text.c_str());
    }
    // UCS-2, one page: Greek and a Cyrillic letter, padded with CR, DCS 0x48
    {
        CbchState st;
        uint8_t c[82];
        std::memset(c, 0, 82);
        const uint16_t chars[] = {0x039A, 0x03B1, 0x03BB, 0x03B7, 0x0020, 0x0416};
        int n = 0;
        for (uint16_t u : chars) { c[n++] = (uint8_t)(u >> 8); c[n++] = (uint8_t)u; }
        while (n < 82) { c[n++] = 0x00; c[n++] = 0x0D; }
        CHECK(feedAll(st, page(0x0010, 4379, 0x48, 1, 1, c), 5) == Result::Message, "single UCS-2 page");
        CHECK(st.messages[0].text == "\xCE\x9A\xCE\xB1\xCE\xBB\xCE\xB7 \xD0\x96", "UCS-2 text in UTF-8: '%s'", st.messages[0].text.c_str());
    }
    // language indication: DCS 0x10, first three characters "DE" CR are dropped
    {
        std::vector<uint8_t> s = {'D', 'E', 0x0D, 'H', 'a', 'l', 'l', 'o'};
        uint8_t c[82];
        pack7(s, c);
        std::string lang;
        const std::string t = cbDecodeText(0x10, c, 82, true, &lang);
        CHECK(t == "Hallo" && lang == "de", "language indication skipped: '%s' (%s)", t.c_str(), lang.c_str());
    }
    // null block, a wrong LPD and a block out of sequence
    {
        CbchState st;
        uint8_t nul[23]; std::memset(nul, 0x2B, 23); nul[0] = 0x2F;
        CHECK(st.feed(nul, 1) == Result::Null && st.nulls == 1, "null block counted");
        uint8_t bad[23]; std::memset(bad, 0, 23); bad[0] = 0x40;
        CHECK(st.feed(bad, 1) == Result::Rejected && st.rejected == 1, "wrong LPD rejected");
        uint8_t c[82]; pack7(ascii7("X"), c);
        auto p = page(1, 1, 0x01, 1, 1, c);
        CHECK(st.feed(p[2].data(), 1) == Result::Rejected, "block 2 without blocks 0 and 1 rejected");
        CHECK(st.feed(p[0].data(), 1) == Result::None && st.feed(p[2].data(), 1) == Result::Rejected, "a skipped block drops the page");
        CHECK(st.messages.empty() && st.blocks == 5, "no message from broken pages, 5 blocks seen");
    }
    // schedule message: period 1 - 3, slots 1 and 2 new (message 4370 and a free slot), slot 3 repeats slot 1
    {
        CbchState st;
        uint8_t p[22] = {0};
        p[0] = 1; p[1] = 3;
        p[2] = 0xC0;                        // new messages in slots 1 and 2
        p[8] = (uint8_t)(0x80 | (4370 >> 8)); p[9] = (uint8_t)(4370 & 0xFF);
        p[10] = 0x41;                       // slot 2: free, reading advised
        p[11] = 0x01;                       // slot 3: repeat of slot 1
        Blk b = block(8, true, p);
        CHECK(st.feed(b.data(), 7) == Result::Schedule, "schedule block accepted");
        const CbSchedule& s = st.schedule;
        CHECK(s.ok && s.begin == 1 && s.end == 3 && s.slots.size() == 3, "schedule period 1 - 3 with 3 slots");
        CHECK(s.slots[0].slot == 1 && s.slots[0].kind == 0 && s.slots[0].msgId == 4370, "slot 1 carries 4370");
        CHECK(s.slots[1].slot == 2 && s.slots[1].kind == 3, "slot 2 free, advised");
        CHECK(s.slots[2].slot == 3 && s.slots[2].kind == 1 && s.slots[2].msgId == 4370, "slot 3 repeats slot 1");
        uint8_t bad[22] = {0}; bad[0] = 0x40;   // not a schedule message type
        Blk bb = block(8, true, bad);
        CHECK(st.feed(bb.data(), 8) == Result::Rejected, "schedule of an unknown type rejected");
    }
    // extension table and padding at the unpacking level
    {
        uint8_t c[82];
        pack7({0x1B, 0x3C, 'a', 0x1B, 0x3E, 0x1B, 0x40}, c);   // [a]|
        CHECK(gsm7ToUtf8(c, 82) == "[a]|", "extension characters [ ] |: '%s'", gsm7ToUtf8(c, 82).c_str());
        pack7({0x00, 0x01, 0x02, 0x1F}, c);   // @ pound $ E-acute
        CHECK(gsm7ToUtf8(c, 82) == "@\xC2\xA3$\xC3\x89", "default alphabet @ £ $ É");
    }
    return testSummary("gsmr_cbch");
}

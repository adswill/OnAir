// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// GSM cell broadcast (SMSCB) on the CBCH: the public messages a cell sends to every mobile (warnings, area information).
// Block format of 3GPP TS 44.012 / 44.006, page and message layout of TS 23.041, character sets of TS 23.038.
// A CBCH block is 23 octets: block type, then 22 payload octets. Four blocks make one 88 octet page.
// Read only on a combined BCCH + SDCCH/4 cell (the CBCH is SDCCH/4 sub-channel 2, frames 32 - 35 of the 51 multiframe).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace dect2::gsmr {

enum class CbchType { Bad, Data, Schedule, Null, Reserved };
struct CbchHdr { CbchType type = CbchType::Bad; int seq = 0; bool last = false; };
// Octet 0: bits 6 - 5 the LPD (must be 01), bit 4 the last block flag, bits 3 - 0 the sequence (0 - 3 data, 8 schedule, 0xF null)
CbchHdr parseCbchHdr(const uint8_t* m23);

constexpr int kCbPageOctets = 82;      // content octets of a page: 93 GSM 7 bit characters or 41 UCS-2 characters

struct CbSerial { int scope = 0, code = 0, update = 0; };   // TS 23.041 9.4.1.2.1
CbSerial splitSerial(uint16_t serial);
const char* cbScopeName(int scope);
// Category of a message identifier: ETWS 4352 - 4359, CMAS / EU-Alert / public warning 4370 - 4399, "" for any other (shown as a number)
const char* cbCategory(uint16_t msgId);

// TS 23.038 alphabets
std::string gsm7ToUtf8(const uint8_t* packed, int octets, int skipChars = 0);   // packed septets, default alphabet with the 0x1B extension table
std::string ucs2ToUtf8(const uint8_t* be, int octets, int skipChars = 0);       // UCS-2 big endian
// The text of one page by its data coding scheme; lang gets the language (ISO code, "" if none). first: the page may start with a language indication
std::string cbDecodeText(uint8_t dcs, const uint8_t* content, int octets, bool first, std::string* lang = nullptr);

struct CbPage {
    uint16_t serial = 0, msgId = 0;
    uint8_t dcs = 0;
    int pageNo = 1, pageTotal = 1;     // 1 based, as sent
    uint8_t content[kCbPageOctets] = {0};
};

struct CbMessage {
    int64_t wall = 0;
    uint16_t serial = 0, msgId = 0;
    uint8_t dcs = 0;
    int pages = 1;
    std::string lang;
    std::string text;                  // UTF-8
    int count = 1;                     // how often it was received
};

struct CbSlot { int slot = 0; int kind = 0; int msgId = -1; };   // kind: 0 first transmission (msgId set), 1 repeat of msgId's slot, 2 free slot, 3 free slot advised, 4 reserved
struct CbSchedule {
    bool ok = false;
    int begin = 0, end = 0;            // first and last slot of the schedule period (1 - 48)
    std::vector<CbSlot> slots;
};
// The schedule message from the concatenated payload of its blocks (TS 44.012 3.5)
CbSchedule parseCbSchedule(const uint8_t* payload, int len);

// All the state of one cell's CBCH: the block to page assembly, the multi page reassembly, the message list and the counters
struct CbchState {
    enum class Result { None, Page, Message, Schedule, Null, Rejected };
    uint64_t blocks = 0, nulls = 0, rejected = 0, pages = 0;
    std::vector<CbMessage> messages;   // newest first, de-duplicated by serial + message id (the serial carries the update number)
    CbSchedule schedule;
    static constexpr size_t kMax = 100;

    // One 23 octet block, in the order received. Returns what it completed: a page (Page), a whole message (Message, newest = messages[0]), a schedule
    Result feed(const uint8_t* m23, int64_t wall);

    // assembly state (public: the struct is a plain aggregate so that the results file can save it)
    int next_ = -1;                    // sequence expected next, -1 none
    bool sched_ = false;
    std::vector<uint8_t> buf_;
    struct Pending { uint16_t serial = 0, msgId = 0; uint8_t dcs = 0; int total = 1; int64_t wall = 0; std::vector<CbPage> pages; };
    std::vector<Pending> pending_;
    Result addPage(const CbPage& p, int64_t wall);
};

} // namespace dect2::gsmr

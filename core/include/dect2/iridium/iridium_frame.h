// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Iridium frame layer (no radio): classify and decode the bits of one demodulated burst, assemble pager messages,
// and build burst bits for the test signal.
// Facts: iridium-toolkit (github.com/muccc/iridium-toolkit: bitsparser.py, bch.py, FORMAT.md, tests/test_parser.py) and gr-iridium
// (lib/iridium_qpsk_demod_impl.cc for the symbol to bit mapping).
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace dect2 {

// One demodulated burst. bits: one bit per byte (0/1) after DQPSK demodulation, beginning with the first bit AFTER the
// unique word, in the order iridium-toolkit's input lists them (the bit string of its "RAW:" lines after the unique word).
// That is gr-iridium's order: per symbol the delta code d = (s - s_prev) mod 4 (s = counter-clockwise quadrant, Q1 = 0)
// goes through {0->0, 1->2, 2->3, 3->1} and is written as (code bit 1, code bit 0); see iridiumStepsToBits. The decoder swaps
// the two bits of every symbol first, as the toolkit does, so everything below works in the toolkit's own order.
struct IridiumBurstBits {
    std::vector<uint8_t> bits;
    bool downlink = true;
    double freqHz = 0, timeSec = 0, levelDb = 0, confidence = 0;
    double snrDb = 0;                   // Es/N0 of the symbols (the noise figure of the .bits lines)
    double refUnixTime = 0;             // wall clock the Iridium time of IBC frames is read against; 0 = this computer's clock
    // 4.1: reliability of each bit (same order and size as bits, >= 0, larger = surer); empty = hard bits only. With it, a ring alert, broadcast or
    // pager frame whose BCH blocks all decode but one is repaired by a Chase search over the least reliable bits of the failing blocks.
    std::vector<float> rel;
};

enum class IridiumType { Unknown, IRA, IBC, ISY, ITL, MSG, IDA, IIP, IIQ, IIR, IIU, IMS, Voice, I38, I36, IAQ };

// One used slot of the 8-slot table that "empty" IDA frames (length 0) carry instead of zeros. Found in community recordings (2026-12-05):
// the same table goes out on many channels at once and lasts minutes, so it is network information. What A, B and C mean is not known.
// Each slot is 20 bits: valid flag, 3-bit slot number, 7-bit A, a 1 marker, 4-bit B, a 0, 3-bit C; an unused slot is 0, its number, A = 127, zeros.
struct IridiumIdleSlot { int slot = 0, a = 0, b = 0, c = 0; };

// One channel assignment of a broadcast frame (IBC). The random id is a short number the phone picked for its request; it is not an identity.
struct IridiumAssignment {
    bool empty = false;
    int type = 0;                       // 0 = classic assignment; other types are kept raw in raw
    int randomId = -1, timeslot = 0, ulSubband = 0, dlSubband = 0, access = 0, dtoa = 0, dfoa = 0;
    std::string raw;                    // 39 data bits as 0/1 text for types the toolkit does not decode
};

struct IridiumFrame {
    IridiumType type = IridiumType::Unknown;
    std::string typeName;               // "IRA", "IBC", ... ("VOC" for voice: counted, never decoded)
    bool ok = false;                    // the error-correcting codes of the frame checked out
    int corrected = 0;                  // bits corrected by the BCH codes
    int satId = -1, beamId = -1;
    bool hasPosition = false;           // IRA: position as the ring alert carries it (geocentric latitude, like the toolkit)
    double lat = 0, lon = 0, altKm = 0;
    int paged = 0;                      // IRA: number of TMSIs paged
    std::vector<uint32_t> tmsis;        // IRA: the paged temporary identities, in the order sent (at most 12)
    bool hasTime = false;               // IBC/ITL: time as UTC seconds since 1970
    double unixTime = 0;
    int ric = -1, msgSeq = -1, block = -1, blocks = -1;   // MSG (pager): block = part number (from 0), blocks = number of parts
    std::string msgText;                // MSG: text of this part (control characters shown as '?', ETX padding removed)
    std::string hex;                    // payload as hex for data/unknown frames (empty for voice); MSG: the toolkit's "msg:" field
    // added by the frame layer
    int lcw2 = -1;                      // LCW second field (6 bits) when the word was read, -1 otherwise
    int64_t lcw3 = -1;                  // LCW third field (21 bits)
    int lcwFt = -1;                     // frame type of the link control word (0 voice, 1 IP, 2 data, 3.., 7 sync), -1 without LCW
    bool crcOk = false;                 // IDA/IIP: the frame check sequence matches
    int idaCtr = -1, idaLen = -1;       // IDA: counter and number of payload bytes
    bool idaCont = false;               // IDA: another part follows
    bool idaIdle = false;               // IDA: length 0, and its 20 bytes hold the 8-slot table (idleSlots; hex = the 20 bytes)
    std::vector<IridiumIdleSlot> idleSlots;   // IDA idle table: the used slots, in slot order
    bool pagerData = false;             // a full-length downlink burst on a pager (messaging) channel without the pager header: an unknown
                                        // format (Global Data Broadcast is the likely candidate); hex = its bits as sent
    int msgFmt = -1;                    // MSG: 5 ASCII, 3 BCD
    int msgChecksum = -1;               // MSG: 7-bit checksum of the whole text, as sent in every part
    std::string msgRaw;                 // MSG: the 7-bit characters of this part as sent
    int lbfc = -1;                      // IBC: raw frame counter ("Iridium time") when this frame carries it
    bool uplink = false;
    // IBC in full (hasBc is set when block type 0 was read)
    bool hasBc = false;
    int bcSlot = 0, svBlocking = 0;
    uint32_t acqClasses = 0;            // 16 access-class bits as sent (bit 15 = first)
    int acqSubband = 0, acqChannels = 0;
    int bcInfoType = -1;                // 0 max uplink power, 1 time, 2 TMSI expiry, other raw
    int maxUlPower = -1;
    bool hasTmsiExpiry = false; double tmsiExpiryUnix = 0;
    std::string bcUnknown;              // the unknown bits of the info block, as 0/1 text
    std::vector<IridiumAssignment> assignments;
    // IAQ (uplink acquisition request): 4 flag bits, random id, CRC
    int aqFlags = -1, aqRid = -1;
    // link control word meaning
    std::string lcwName;                // "sync", "switch", "geoloc", "maint", "acchl", "handoff_cand", "handoff_resp", "silent", ... empty without LCW
    int lcwLqi = -1, lcwPower = -1;     // link quality 0..3 and power 0..7 (maint)
    bool lcwSyncCorr = false;           // sync or switch word: a timing/frequency correction was carried
    int lcwDtoa = 0, lcwDfoa = 0;
    bool hoDenied = false;              // handoff response
    int hoSlot = 0, hoSbUp = 0, hoSbDown = 0, hoAccess = 0; bool hoSecondary = false;
    // Reed-Solomon state of IIQ/IIR/I38/I36: 0 not used, 1 clean, 2 repaired
    int rsState = 0;
    int iiqFlags = -1, iiqCounter = -1;
    std::string vtype;                  // Voice slot content: "VOC" vocoder frame (the only kind for the codec), "VO6"/"VOD"/"VOZ" data in a voice slot (toolkit)
};

IridiumFrame decodeIridiumBurst(const IridiumBurstBits& b);

struct IridiumPagerMessage {
    int ric = -1, seq = -1;
    std::string text;
    bool complete = false;              // all parts received and the checksum of the whole text matches
    int fmt = -1;                       // 5 alphanumeric (ASCII), 3 numeric (BCD)
    double timeSec = 0;
    bool burst = false;                 // Iridium Burst (toolkit "GDB"): the text is base64 (with * for / and - for =) of bytes that end in a CRC-16/XMODEM
    std::vector<uint8_t> burstBytes;    // the decoded bytes, CRC included, when burst
};

// The Iridium Burst test of the pager text: '*' -> '/', '-' -> '=', base64 decode, CRC-16/XMODEM over all decoded bytes is 0.
// Needs at least 3 decoded bytes. Returns true and the bytes when it is one.
bool iridiumDecodeBurstText(const std::string& text, std::vector<uint8_t>& bytes);
// Test signal: the pager text of an Iridium Burst carrying payload (the XMODEM CRC is appended before the base64).
std::string iridiumBuildBurstText(const std::vector<uint8_t>& payload);

// Joins the parts of pager messages; returns the messages that completed (or timed out incomplete) with this frame.
class IridiumMsgAssembler {
public:
    IridiumMsgAssembler();
    ~IridiumMsgAssembler();
    std::vector<IridiumPagerMessage> feed(const IridiumFrame& f, double timeSec);
    // Gives up on messages that have waited longer than 2000 s (as the toolkit does) and returns them as incomplete.
    std::vector<IridiumPagerMessage> expire(double timeSec);
    void reset();
private:
    struct State;
    std::unique_ptr<State> s_;
};

// Builders for the test signal: bits after the unique word, same convention as IridiumBurstBits::bits (downlink).
// lat is the geocentric latitude (what the ring alert carries; the decoder returns the same kind).
std::vector<uint8_t> iridiumBuildIra(int satId, int beamId, double lat, double lon, double altKm, const std::vector<uint32_t>& tmsis);
std::vector<uint8_t> iridiumBuildIbc(int satId, int beamId, double unixTime);
// Full broadcast frame. info: 0 max uplink power (maxPwr), 1 time (unixTime), 2 TMSI expiry (unixTime). Up to 2 assignments.
std::vector<uint8_t> iridiumBuildIbcFull(int satId, int beamId, int slot, int svBlocking, uint32_t acqClasses, int acqSubband, int acqChannels,
                                         int info, double unixTime, int maxPwr, const std::vector<IridiumAssignment>& assignments);
// Uplink acquisition request: 4 flag bits, an 8-bit random id, CRC; in the bit order of IridiumBurstBits (uplink).
std::vector<uint8_t> iridiumBuildIaq(int flags, int randomId);
// Reed-Solomon of the data slot: 31 message bytes + 8 check bytes (RS8, 39 bytes) or 42 + 10 six-bit symbols (RS6, 52 symbols as 312 bits).
std::vector<uint8_t> iridiumRs8Encode(const std::vector<uint8_t>& msg31);   // returns the 39 bytes
std::vector<uint8_t> iridiumRs6Encode(const std::vector<uint8_t>& sym42);   // 6-bit symbols; returns the 312 bits (one per byte)
// Sets bytes 29 and 30 of a 31-byte RS8 message so that the toolkit's checksum_16 of it is 0 (an IIR frame).
std::vector<uint8_t> iridiumRs8Seal(std::vector<uint8_t> msg31);

std::vector<uint8_t> iridiumBuildIsy();
// One part of a pager message with the checksum computed over textPart: right for a one-part message (block 0 of 1).
// For several parts use iridiumBuildMsgParts, which splits the text and puts the checksum of the whole text in every part.
std::vector<uint8_t> iridiumBuildMsg(int ric, int seq, int block, int blocks, const std::string& textPart);
std::vector<uint8_t> iridiumBuildVoiceLike(uint32_t seed);   // random payload that classifies as voice

// ---- additions of the frame layer ----
// All parts of one pager message (at most 3 parts of at most 60 characters; longer text is cut), in the order to send them.
std::vector<std::vector<uint8_t>> iridiumBuildMsgParts(int ric, int seq, const std::string& text);
// Numeric pager message (format 3, BCD); digits 0 to 9, at most about 100.
std::vector<uint8_t> iridiumBuildMsgBcd(int ric, int seq, const std::string& digits);
// Ring alert from the raw fields: position in units of 4 km (12 bit signed each), interval (48 in the live system), the two
// unknown bits, the broadcast sub-band. tmsis are the paged identities, msc_id is carried per page. A ring alert is always
// 864 bits (432 symbols): pages (up to 12) plus an end page plus filler.
struct IridiumPage { uint32_t tmsi = 0; int mscId = 2; };
std::vector<uint8_t> iridiumBuildIraRaw(int satId, int beamId, int x, int y, int z, int interval, int ts, int eip, int bcSubband,
                                        const std::vector<IridiumPage>& pages);
// Short burst data frame (IDA): payload up to 20 bytes, counter 0..7.
std::vector<uint8_t> iridiumBuildIda(const std::vector<uint8_t>& payload, int ctr, bool cont);
// The same with the length field set apart from the 20 payload bytes (len 0 with a non-zero payload = an idle-table frame).
std::vector<uint8_t> iridiumBuildIdaRaw(const std::vector<uint8_t>& payload20, int len, int ctr, bool cont);
// Link control word: 46 bits in the toolkit's order (ft 3 bits, lcw2 6 bits, lcw3 21 bits), then 312 payload bits. Returns the 358 bits.
std::vector<uint8_t> iridiumBuildLcwFrame(int ft, int lcw2, int lcw3, const std::vector<uint8_t>& payload312);

// Iridium time. A frame counter of 32 bits counts 90 ms; the epoch changed twice (1996/2007 first, 2014-05-11 14:23:55 until
// 2026-01-14, 2025-02-14 18:14:17 since). The era closest to refUnix wins (refUnix <= 0: this computer's clock).
double iridiumTimeFromLbfc(uint32_t lbfc, double refUnix = 0);
uint32_t iridiumLbfcFromTime(double unixTime);   // era that was active at unixTime

// Symbol mapping of gr-iridium: delta step 0..3 (counter-clockwise quarter turns between two symbols) <-> the two bits of the RAW order.
void iridiumStepsToBits(const std::vector<uint8_t>& steps, std::vector<uint8_t>& bits);
void iridiumBitsToSteps(const std::vector<uint8_t>& bits, std::vector<uint8_t>& steps);
// The 24 bits (12 symbols) of the unique word as the toolkit lists them (identical in RAW order), downlink or uplink.
const std::vector<uint8_t>& iridiumUniqueWordBits(bool downlink);

} // namespace dect2

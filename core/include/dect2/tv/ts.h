// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// MPEG transport-stream analysis: PSI/SI parsing (PAT, PMT, SDT, NIT, EIT now/next, TDT), per-PID statistics.
#pragma once
#include "dect2/tv/psip.h"
#include "dect2/tv/pmt_ca_ssu.h"
#include "dect2/tv/ca_state.h"
#include "dect2/tv/dsmcc.h"
#include "dect2/tv/si_tables.h"
#include "dect2/tv/rcs.h"
#include "dect2/tv/ts_data.h"
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace dect2 {

// One language/page entry of a DVB subtitling descriptor (0x59) or teletext descriptor (0x56)
struct TsSubEntry {
    bool teletext = false;
    std::string lang;
    int type = 0;            // subtitling_type (EN 300 468 table 26), or the teletext_type (2 subtitle page, 5 hearing impaired subtitles)
    int page = 0;            // DVB: composition_page_id; teletext: page number 100..899
    int ancPage = 0;         // DVB: ancillary_page_id
};

// ISO 639-2 code (either the bibliographic or the terminology one, any case) to an English language name; "" for no code, the upper-case code
// itself when it is not in the table. Chinese is split the way DTMB broadcasters use it: CHS simplified, CHT traditional, CHI/ZHO plain.
std::string isoLanguageName(const std::string& code);
// What a subtitle entry is, in a few words ("DVB subtitles", "DVB subtitles, 16:9", "Teletext subtitles"); hearingImpaired is set for the
// hard-of-hearing types (DVB subtitling_type 0x20..0x24, teletext_type 5).
std::string subtitleTypeName(const TsSubEntry& e, bool* hearingImpaired = nullptr);
// The one-line label of a subtitle track for a menu: "Chinese (traditional) - DVB subtitles (hearing impaired)". English: the UI shows it as data.
std::string subtitleTrackLabel(const TsSubEntry& e);
// Entries that are real subtitles (teletext initial / information / schedule pages are not).
bool subtitleEntryIsSubtitle(const TsSubEntry& e);

struct TsStream {
    int pid = 0, streamType = 0;
    int declaredPid = -1;  // the PID the PMT gave, when the packets come on another one (DPRK DVB-T2, issue 498: every PID inverted, XOR 0x1FFF); -1: as declared
    std::vector<TsSubEntry> subs;
    std::string codec;     // "H.264", "HEVC", "AAC", "AC-3", ...
    std::string kind;      // "video", "audio", "subtitles", "teletext", "data"
    std::string lang;
    double kbps = 0;
    bool scrambled = false;   // the majority of its recent payload packets are scrambled
    uint32_t scrPackets = 0, clrPackets = 0;   // recent payload packets by scrambling bits
};

struct TsService {
    int id = 0;
    std::string name, provider;
    int type = 0;            // DVB service type
    int pmtPid = 0, pcrPid = 0;
    int declaredPcrPid = -1;  // as TsStream::declaredPid, for the PCR PID
    bool caFlag = false;     // free_CA_mode or CA descriptors present (signalling only: many free channels carry them, e.g. on DTMB in China)
    bool scrambled = false;  // its elementary streams arrive scrambled (transport_scrambling_control of their payload packets): what to show
    CaState caState = CaState::Unknown;   // from the packets of its streams (classifyCa); the app adds the player's decode result
    bool haveSdt = false, havePmt = false;
    std::vector<TsStream> streams;
    std::string now, next;   // EIT present / following event names
    int lcn = 0;
    int linkOnid = 0, linkTsid = 0, linkSid = 0;   // SDT linkage descriptor (type 0x05, service replacement): the service that replaces this one, e.g. its HD version
    std::vector<PmtCaEntry> ca;   // PMT CA_descriptors: esPid -1 is the programme loop (the service's ECM PID), others a stream loop
    std::vector<PmtSsu> ssu;      // PMT system software update selectors (data_broadcast_id 0x000A): OUI, update type, version
    const char* typeName() const;
};

// One programme from the Event Information Table (EN 300 468): what is on, when, and what it is about.
struct EpgEvent {
    int eventId = 0;
    int64_t start = 0;        // seconds since 1970, UTC
    int duration = 0;         // seconds
    int running = 0;          // running_status (4 = running)
    int genre = -1;           // first content nibble (0x1 movie, 0x2 news, 0x4 sport, ...), -1 unknown
    std::string title, text, extended, lang;
    int64_t end() const { return start + duration; }
};

struct TsPid {
    int pid = 0;
    uint64_t packets = 0, ccErrors = 0, tei = 0;
    double kbps = 0;
    bool scrambled = false;
    std::string label;
};

struct TsSnapshot {
    dvbsi::TextEncoding textEncoding = dvbsi::TextEncoding::Dvb;
    std::vector<TsService> services;
    std::vector<TsPid> pids;
    std::string networkName, utc;
    int onid = 0, tsid = 0;
    uint64_t totalPackets = 0, nullPackets = 0, teiPackets = 0, ccErrors = 0;
    double muxKbps = 0, nullKbps = 0;
    int64_t utcNow = 0;      // current UTC from the TDT (advanced with the stream), 0 until one has been received
    std::shared_ptr<const std::vector<DsmccCarouselInfo>> carousels;   // DSM-CC data and object carousels found on private PIDs (clear data only)
    std::shared_ptr<const TsDataSnapshot> data;   // AIT applications, SCTE-35 cues, EBU data, labelled private PIDs
    std::shared_ptr<const RcsView> rcs;   // DVB-RCS/RCS2 signalling of an interactive network (RMT, SCT, FCT, TCT, TBTP, CMT, TIM, NCR)
    std::shared_ptr<const SiSnapshot> si;   // the other service information of the stream: transponder lists, bouquets, other transport streams, time offsets, CAT
};

class TsDemux {
public:
    void feed(const uint8_t* pkt188);
    void markLoss();                 // data was lost before the next packet (do not count continuity errors)
    void advance(double dtSeconds);  // stream time passed; updates bit rates
    TsSnapshot snapshot() const;
    // the files of the DSM-CC carousels found so far, saved to dir/pid_XXXX/path; returns the number of files written
    size_t saveCarouselFiles(const std::string& dir) const { return dsmcc_.extractTo(dir); }
    std::map<int, std::vector<DsmccFile>> carouselFiles(size_t maxBytes) const { return dsmcc_.files(maxBytes); }   // the complete files per PID (copies; for the viewer)
    // Programme guide per service id, sorted by start time (now/next plus the schedule when the broadcaster sends it).
    std::map<int, std::vector<EpgEvent>> epg() const;
    bool epgIsPsip() const { return psip_.eit > 0; }   // the guide above came from ATSC PSIP (the DVB EIT collector never sees those tables)
    void reset();
    void setTextEncoding(dvbsi::TextEncoding encoding) {
        if (textEncoding_ != encoding) si_.resetTextCountry();
        textEncoding_ = encoding; si_.setTextEncoding(encoding);
    }

private:
    dvbsi::TextEncoding textEncoding_ = dvbsi::TextEncoding::Dvb;
    struct SectionBuf { std::vector<uint8_t> data; bool active = false; };
    struct PidState { uint32_t scrWin = 0, clrWin = 0; uint64_t packets = 0, bytesWin = 0, ccErrors = 0, tei = 0; int lastCc = -1; double kbps = 0; bool scrambled = false; bool resync = true; };
    void section(int pid, const uint8_t* s, int len);
    void noteIds(int tsid, int onid);   // a changed transport stream / network id empties the service list
    void parsePat(const uint8_t* s, int len);
    void parsePmt(int pid, const uint8_t* s, int len);
    void parseSdt(const uint8_t* s, int len);
    void parseNit(const uint8_t* s, int len);
    void psipEit(const uint8_t* s, int len);
    void psipEtt(const uint8_t* s, int len);
    psip::State psip_;
    void parseTvct(const uint8_t* s, int len);   // ATSC PSIP terrestrial/cable virtual channel table: names and channel numbers
    void parseEit(const uint8_t* s, int len);
    void parseTdt(const uint8_t* s, int len);
    SiCollector si_;
    DsmccDemux dsmcc_;
    RcsRx rcs_;
    TsDataScan data_;
    std::map<int, PidState> pids_;
    std::map<int, SectionBuf> sec_;
    std::map<int, TsService> services_;   // by service id
    std::map<int, int> pmtToService_;
    std::map<int, std::map<int, EpgEvent>> epg_;   // service id -> event id -> event
    std::map<int, std::map<int, std::string>> epgExt_; // extended text pieces by event
    int64_t tdtUnix_ = 0;
    double streamClock_ = 0, tdtAt_ = 0;
    std::string network_, utc_;
    int onid_ = 0, tsid_ = 0;
    uint64_t total_ = 0, nulls_ = 0, tei_ = 0, ccErr_ = 0, nullWin_ = 0, totalWin_ = 0;
    double muxKbps_ = 0, nullKbps_ = 0;
};

// Selects one service from a multiplex: passes its PMT/ES/PCR PIDs and SI, and replaces the PAT with a single-program one.
class ServiceFilter {
public:
    void select(int serviceId) { sid_ = serviceId; pass_.clear(); remap_.clear(); patSid_ = -1; }
    void setStrict(bool on) { strict_ = on; pass_.clear(); remap_.clear(); patSid_ = -1; }   // on: only the service's own PIDs (PAT, PMT, PCR, streams), no SDT/NIT/EIT (for recordings)
    int selected() const { return sid_; }
    // Returns true if the packet should be forwarded; `out` receives the (possibly rewritten) packet.
    bool process(const uint8_t* in, const TsSnapshot* snap, uint8_t* out);

private:
    int sid_ = -1;
    std::vector<int> pass_;
    std::vector<std::pair<int, int>> remap_;   // declared PID -> the PID the packets use (patched into the PMT)
    bool strict_ = false;
    int patCc_ = 0, patSid_ = -1, patPmt_ = 0, patTsid_ = 0;
};

uint32_t mpegCrc32(const uint8_t* p, int n);
using dvbsi::dvbText; // DVB/ISDB broadcast text -> UTF-8

} // namespace dect2

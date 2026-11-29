// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The ATSC 3.0 programme guide (ESG, A/332), written from ATSC A/332 (Service Announcement) and the OMA BCAST Service Guide 1.0 it builds on:
//   - the guide is a service of its own in the SLT (service category 4), delivered over ROUTE like the others: its S-TSID names LCT channels
//     that carry the Service Guide Delivery Descriptor (SGDD, XML) and Service Guide Delivery Units (SGDU, binary), both usually gzipped;
//   - an SGDU holds XML fragments: Service (a channel, with its major.minor number), Content (a programme: name, description, rating) and
//     Schedule (which Content plays on which Service, and when: PresentationWindow start and end in NTP seconds);
//   - EsgStore keeps the newest version of each fragment and joins them into programmes per SLT service id, in the EpgEvent form the TV
//     guide already shows for DVB EIT and ATSC PSIP.
#pragma once
#include "atsc3_ip.h"
#include "dect2/tv/ts.h"
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace dect2 {
namespace atsc3 {

// The guide's service numbers in the TV guide (EpgEvent maps, EpgDb ServiceKey::sid): kGuideSidBase + the SLT service id. The remuxed
// transport stream plays every service as its program 1, so the SLT ids cannot be used as they are; above 0xFFFF they meet no program number.
constexpr int kGuideSidBase = 0x10000;
// ... and in the guide database (EpgDb ServiceKey) a multiplex is {kGuideOnid, its broadcast stream id}: the SLT service ids of two
// multiplexes may be the same, and the remuxed stream's own ids are the same for all of them.
constexpr int kGuideOnid = 0xA330;

struct SgFragment {
    uint32_t transportId = 0, version = 0;
    int encoding = 0;   // 0 XML, others (SDP, MBMS USD, ...) are kept as they are and not read
    int type = 0;       // for XML: 1 Service, 2 Content, 3 Schedule (OMA BCAST SG 5.4.1.4)
    std::string xml;
};
// Reads a decompressed SGDU (header, fragment table, payload). False when the unit is damaged; never reads past `size`.
bool parseSgdu(const uint8_t* data, size_t size, std::vector<SgFragment>& out);

class EsgStore {
public:
    // A delivery object of the guide service: an SGDU or the SGDD, gzipped or not. Returns the number of fragments that were new or newer
    // (0 for the SGDD, whose list of fragments is kept for complete()).
    size_t pushObject(const std::vector<uint8_t>& data);
    // The programmes per SLT service id, sorted by start time. A guide Service is matched to the SLT by its globalServiceID, or else by
    // its major.minor channel number.
    std::map<int, std::vector<EpgEvent>> events(const std::vector<SltService>& slt) const;
    // Whether every fragment the delivery descriptors (SGDD) list has arrived: the guide is whole. False while no SGDD has come.
    bool complete() const;
    size_t fragments() const { std::lock_guard<std::mutex> lk(mu_); return services_.size() + contents_.size() + schedules_.size(); }
    void clear();
    static constexpr size_t kMaxFragments = 20000;   // a guide of a week for a few dozen channels is a few thousand

private:
    struct Service { uint32_t version = 0; std::string globalId; int major = 0, minor = 0; };
    struct Content { uint32_t version = 0; std::string title, text, lang; };
    struct Window { std::string contentId; int64_t start = 0, end = 0; };
    struct Schedule { uint32_t version = 0; std::string serviceId; std::vector<Window> windows; };
    bool take(const SgFragment& f);   // under mu_
    mutable std::mutex mu_;
    std::map<std::string, Service> services_;     // by fragment id
    std::map<std::string, Content> contents_;
    std::map<std::string, Schedule> schedules_;
    std::map<std::string, std::vector<std::string>> expected_;   // by SGDD id: the ids of the Service, Content and Schedule fragments it lists
};

} // namespace atsc3
} // namespace dect2

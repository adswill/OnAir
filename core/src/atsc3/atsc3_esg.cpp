// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/atsc3/atsc3_esg.h"
#include "dect2/common/inflate.h"
#include "dect2/common/xmlmini.h"
#include "dect2/tv/epg.h"
#include <algorithm>
#include <cstdlib>

namespace dect2 {
namespace atsc3 {

namespace {
uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
constexpr int64_t kNtpToUnix = 2208988800LL;   // seconds from 1900 to 1970

// The text of the element of this name in the preferred guide language, else the first one. OMA BCAST puts it in the "text" attribute.
std::string pickText(const XmlNode& n, const char* name, std::string* lang = nullptr) {
    const std::string want = epgPreferredLanguage();
    std::shared_ptr<XmlNode> pick;
    for (auto& c : n.all(name)) {
        if (!pick) pick = c;
        if (!want.empty() && epgLanguageKey(c->attr("lang")) == want) { pick = c; break; }
    }
    if (!pick) return std::string();
    if (lang) *lang = pick->attr("lang");
    return pick->has("text") ? pick->attr("text") : pick->text;
}

// A stable event number for the recorder (EpgItem::eventId): from the Content id and the start, so a repeat of a programme is another event.
int eventIdOf(const std::string& contentId, int64_t start) {
    uint32_t h = 2166136261u;
    for (unsigned char c : contentId) h = (h ^ c) * 16777619u;
    h = (h ^ (uint32_t)start) * 16777619u;
    return (int)(h & 0x7fffffff);
}
} // namespace

bool parseSgdu(const uint8_t* d, size_t size, std::vector<SgFragment>& out) {
    // Unit_Header: extension_offset (32), reserved (16), n_o_service_guide_fragments (24), then per fragment fragmentTransportID (32),
    // fragmentVersion (32) and the offset of the fragment in the Unit_Payload (32)
    if (size < 9) return false;
    const uint32_t ext = be32(d);
    const uint32_t n = (uint32_t)d[6] << 16 | (uint32_t)d[7] << 8 | d[8];
    if (n > (size - 9) / 12) return false;
    const size_t base = 9 + (size_t)n * 12;
    const size_t payEnd = ext ? std::min(size, base + (size_t)ext) : size;   // extensions after the payload, if any, are not read
    struct Ent { uint32_t tid, ver, off; };
    std::vector<Ent> ents(n);
    for (uint32_t i = 0; i < n; i++) { const uint8_t* p = d + 9 + i * 12; ents[i] = {be32(p), be32(p + 4), be32(p + 8)}; }
    for (uint32_t i = 0; i < n; i++) {
        const size_t a = base + ents[i].off;
        const size_t b = i + 1 < n ? base + ents[i + 1].off : payEnd;
        if (a >= payEnd || b > payEnd || b <= a) return false;
        SgFragment f;
        f.transportId = ents[i].tid;
        f.version = ents[i].ver;
        f.encoding = d[a];
        if (f.encoding == 0) {   // XML: fragmentType (8), then the fragment as a string
            if (b - a < 2) return false;
            f.type = d[a + 1];
            size_t e = b;
            while (e > a + 2 && d[e - 1] == 0) e--;
            f.xml.assign((const char*)d + a + 2, e - a - 2);
        }
        out.push_back(std::move(f));
    }
    return true;
}

size_t EsgStore::pushObject(const std::vector<uint8_t>& data) {
    std::vector<uint8_t> plain;
    const std::vector<uint8_t>* p = &data;
    if (data.size() >= 2 && data[0] == 0x1f && data[1] == 0x8b) {
        if (!gunzip(data.data(), data.size(), plain, 16u << 20)) return 0;
        p = &plain;
    }
    if (!p->empty() && (*p)[0] == '<') {   // the SGDD: where the units are (the S-TSID says that too) and every fragment they hold
        auto root = parseXml(std::string(p->begin(), p->end()));
        if (!root || root->local() != "ServiceGuideDeliveryDescriptor") return 0;
        std::vector<std::string> ids;
        for (auto& de : root->all("DescriptorEntry"))
            for (auto& u : de->all("ServiceGuideDeliveryUnit"))
                for (auto& f : u->all("Fragment")) {
                    const int type = atoi(f->attr("fragmentType", "0").c_str());
                    if (f->attr("fragmentEncoding", "0") == "0" && type >= 1 && type <= 3 && !f->attr("id").empty() && ids.size() < kMaxFragments) ids.push_back(f->attr("id"));
                }
        std::lock_guard<std::mutex> lk(mu_);
        if (expected_.size() < 64 || expected_.count(root->attr("id"))) expected_[root->attr("id")] = std::move(ids);
        return 0;
    }
    std::vector<SgFragment> fr;
    if (!parseSgdu(p->data(), p->size(), fr)) return 0;
    std::lock_guard<std::mutex> lk(mu_);
    size_t n = 0;
    for (const auto& f : fr) if (f.encoding == 0 && take(f)) n++;
    return n;
}

bool EsgStore::take(const SgFragment& f) {
    if (f.type < 1 || f.type > 3) return false;
    auto root = parseXml(f.xml);
    if (!root) return false;
    const std::string id = root->attr("id");
    if (id.empty()) return false;
    const uint32_t ver = (uint32_t)strtoul(root->attr("version", "0").c_str(), nullptr, 10);
    auto newer = [&](auto& m) {
        auto it = m.find(id);
        if (it != m.end()) return ver > it->second.version;
        return services_.size() + contents_.size() + schedules_.size() < kMaxFragments;
    };
    if (f.type == 1) {
        if (!newer(services_)) return false;
        Service s;
        s.version = ver;
        s.globalId = root->attr("globalServiceID");
        for (auto& pe : root->all("PrivateExt"))
            for (auto& x : pe->all("ATSC3ServiceExtension")) {
                if (auto m = x->first("MajorChannelNum")) s.major = atoi(m->text.c_str());
                if (auto m = x->first("MinorChannelNum")) s.minor = atoi(m->text.c_str());
            }
        services_[id] = s;
    } else if (f.type == 2) {
        if (!newer(contents_)) return false;
        Content c;
        c.version = ver;
        c.title = pickText(*root, "Name", &c.lang);
        c.text = pickText(*root, "Description");
        contents_[id] = c;
    } else {
        if (!newer(schedules_)) return false;
        Schedule s;
        s.version = ver;
        if (auto r = root->first("ServiceReference")) s.serviceId = r->attr("idRef");
        for (auto& cr : root->all("ContentReference"))
            for (auto& w : cr->all("PresentationWindow")) {
                Window x;
                x.contentId = cr->attr("idRef");
                x.start = strtoll(w->attr("startTime").c_str(), nullptr, 10) - kNtpToUnix;
                x.end = strtoll(w->attr("endTime").c_str(), nullptr, 10) - kNtpToUnix;
                if (x.end <= x.start) x.end = x.start + strtoll(w->attr("duration", "0").c_str(), nullptr, 10);
                if (x.start > 0 && x.end > x.start) s.windows.push_back(x);
            }
        schedules_[id] = s;
    }
    return true;
}

std::map<int, std::vector<EpgEvent>> EsgStore::events(const std::vector<SltService>& slt) const {
    std::lock_guard<std::mutex> lk(mu_);
    std::map<std::string, int> sltOf;   // guide Service fragment id -> SLT service id
    for (const auto& kv : services_) {
        const Service& s = kv.second;
        int found = -1;
        for (const auto& t : slt) if (!s.globalId.empty() && t.globalId == s.globalId) { found = t.serviceId; break; }
        if (found < 0 && s.major > 0)
            for (const auto& t : slt) if (t.majorChannel == s.major && t.minorChannel == s.minor && t.category != 4) { found = t.serviceId; break; }
        if (found >= 0) sltOf[kv.first] = found;
    }
    std::map<int, std::vector<EpgEvent>> out;
    for (const auto& kv : schedules_) {
        auto sv = sltOf.find(kv.second.serviceId);
        if (sv == sltOf.end()) continue;
        auto& v = out[sv->second];
        for (const auto& w : kv.second.windows) {
            auto c = contents_.find(w.contentId);
            EpgEvent e;
            e.eventId = eventIdOf(w.contentId, w.start);
            e.start = w.start;
            e.duration = (int)(w.end - w.start);
            if (c != contents_.end()) { e.title = c->second.title; e.text = c->second.text; e.lang = c->second.lang; }
            if (e.title.empty()) continue;   // its Content fragment has not arrived yet
            v.push_back(e);
        }
    }
    for (auto& kv : out) {
        auto& v = kv.second;
        std::sort(v.begin(), v.end(), [](const EpgEvent& a, const EpgEvent& b) { return a.start != b.start ? a.start < b.start : a.eventId < b.eventId; });
        v.erase(std::unique(v.begin(), v.end(), [](const EpgEvent& a, const EpgEvent& b) { return a.start == b.start && a.eventId == b.eventId; }), v.end());
    }
    return out;
}

bool EsgStore::complete() const {
    std::lock_guard<std::mutex> lk(mu_);
    size_t n = 0;
    for (const auto& e : expected_)
        for (const std::string& id : e.second) {
            if (!services_.count(id) && !contents_.count(id) && !schedules_.count(id)) return false;
            n++;
        }
    return n > 0;
}

void EsgStore::clear() {
    std::lock_guard<std::mutex> lk(mu_);
    services_.clear();
    contents_.clear();
    schedules_.clear();
    expected_.clear();
}

} // namespace atsc3
} // namespace dect2

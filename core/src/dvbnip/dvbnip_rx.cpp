// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/dvbnip/dvbnip_rx.h"
#include "dect2/dvbs/dvbs_ip.h"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <map>
#include <mutex>

namespace dect2 {

using namespace dvbnip;

namespace {
constexpr int kAnnouncePort = 3937;
const char* const kAnnounceGroup = "224.0.23.14";

std::string lowerOf(std::string s) { for (auto& c : s) c = (char)tolower((unsigned char)c); return s; }

// what a complete file is, from its Content-Type (the document's own root element is checked for the XML types)
std::string kindOfType(const std::string& type) {
    const std::string t = lowerOf(type);
    if (t.find("dvb-nip-nif") != std::string::npos) return "nif";
    if (t.find("dvb-nip-sif") != std::string::npos) return "sif";
    if (t.find("dvbisl") != std::string::npos) return "servicelist";
    if (t.find("dvb-mabr-session-configuration") != std::string::npos) return "gateway";
    if (t.find("dvb-i-slep") != std::string::npos) return "slep";
    if (t.find("dash+xml") != std::string::npos) return "mpd";
    if (t.find("mp4") != std::string::npos || t.find("m4s") != std::string::npos) return "segment";
    return "";
}
} // namespace

struct DvbNipReceiver::Impl {
    struct Sess {
        DvbNipSessionTel t;
        std::unique_ptr<FluteReceiver> fr;
    };
    struct IsiGse { dvbsip::GseIp gse; dvbsip::HemDeframer hem; };

    mutable std::recursive_mutex mu;
    std::map<int, IsiGse> isi;
    dvbsip::IpSink sink;
    std::map<std::string, std::unique_ptr<Sess>> sess;
    std::map<std::string, std::string> kinds;           // session "#" toi -> kind
    std::map<std::string, DvbiServiceList> lists;       // by Content-Location
    Nif nif;
    Sif sif;
    GatewayConfig gw;
    bool haveNif = false, haveSif = false, haveGw = false, announced = false;
    std::string annSource;
    uint64_t streamChanges = 0, gseFrames = 0, ipPackets = 0, udp = 0, version = 0;
    FileCallback fileCb;
    std::function<void(const std::string&)> logCb;
    // declared last, so destroyed first: its decoder threads call onFrame() (mu, isi, sink, sess) until ~DvbsReceiver stops them, so every member
    // they touch must still be alive then (declared first, it outlived them: a frame delivered during the teardown wrote to freed memory)
    DvbsReceiver rx;

    void log(const std::string& m) { std::function<void(const std::string&)> cb; { std::lock_guard<std::recursive_mutex> lk(mu); cb = logCb; } if (cb) cb(m); }

    void clearState() {
        isi.clear();
        sess.clear(); kinds.clear(); lists.clear();
        nif = Nif(); sif = Sif(); gw = GatewayConfig();
        haveNif = haveSif = haveGw = announced = false;
        annSource.clear();
        version++;
    }
    void clearDocs() {
        for (auto& s : sess) s.second.reset();
        sess.clear(); kinds.clear(); lists.clear();
        nif = Nif(); sif = Sif(); gw = GatewayConfig();
        haveNif = haveSif = haveGw = false;
    }

    Sess& session(const std::string& name, bool announcement, const std::string& group, const std::string& source, int port, int64_t tsi) {
        auto it = sess.find(name);
        if (it != sess.end()) return *it->second;
        auto s = std::make_unique<Sess>();
        s->t.name = name; s->t.protocol = "FLUTE"; s->t.group = group; s->t.source = source; s->t.port = port; s->t.announcement = announcement;
        s->fr = std::make_unique<FluteReceiver>(tsi);
        Sess* raw = s.get();
        s->fr->onFile = [this, raw](const FluteFileInfo& info, const std::vector<uint8_t>& data) { fileDone(*raw, info, data); };
        return *(sess[name] = std::move(s));
    }

    void onFrame(const uint8_t* bb, size_t n, int mod, int rate, bool sh, int tsGs) {
        if (n < 10) return;
        const bool sis = (bb[0] >> 5) & 1;
        const int id = sis ? 0 : bb[1];
        std::vector<dvbsip::IpPacket> pk;
        const double now = std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
        std::lock_guard<std::recursive_mutex> lk(mu);
        IsiGse& st = isi[id];
        st.gse.setModcod(mod * 1000 + rate * 2 + (sh ? 1 : 0));
        gseFrames++;
        if (tsGs == 2) {   // GSE-HEM: the packets are sliced across BBFRAMEs, SYNCD says where the first one starts
            std::vector<uint8_t> whole;
            st.hem.dataField(bb + 10, n - 10, (uint16_t)(bb[7] << 8 | bb[8]), whole);
            if (!whole.empty()) st.gse.dataField(whole.data(), whole.size(), pk);
        } else st.gse.bbframe(bb, n, pk);
        for (const auto& q : pk) { ipPackets++; sink.push(q.data.data(), q.data.size(), now); }
        version++;
    }

    void onUdp(const dvbsip::IpInfo& info, const uint8_t* payload, size_t n) {
        std::lock_guard<std::recursive_mutex> lk(mu);
        udp++;
        version++;
        if (info.v6 || !info.hasPorts) return;
        const std::string group = dvbsip::addrString(info.dst, false), src = dvbsip::addrString(info.src, false);
        if (info.dport == kAnnouncePort && group == kAnnounceGroup) {
            if (annSource != src) {
                if (!annSource.empty()) { streamChanges++; clearDocs(); log("DVB-NIP: the announcement channel source changed to " + src + " (another NIP stream)"); }
                else log("DVB-NIP: announcement channel found, source " + src);
                annSource = src;
            }
            announced = true;
            session("announcement", true, group, src, info.dport, 0).fr->push(payload, n);
            return;
        }
        for (const GwSession& g : gw.sessions) {
            if (g.group != group || g.port != info.dport || lowerOf(g.protocol) != "flute") continue;
            const std::string name = group + ":" + std::to_string(info.dport);
            session(name, false, group, src, info.dport, g.tsi).fr->push(payload, n);
            return;
        }
    }

    void fileDone(Sess& s, const FluteFileInfo& info, const std::vector<uint8_t>& data) {
        std::string kind = kindOfType(info.type);
        const bool xmlType = lowerOf(info.type).find("xml") != std::string::npos;
        const std::string text(data.begin(), data.end());
        if ((kind.empty() || xmlType) && kind != "mpd" && !data.empty() && data.size() < (4u << 20)) {
            const std::string k = documentKind(text);
            if (!k.empty()) kind = k;
        }
        kinds[s.t.name + "#" + std::to_string(info.toi)] = kind;
        bool changed = false;
        if (kind == "nif") { Nif x; if (parseNif(text, x)) { nif = x; haveNif = true; changed = true; log("DVB-NIP: network information file, " + std::to_string(x.networks.size()) + " network(s)"); } }
        else if (kind == "sif") { Sif x; if (parseSif(text, x)) { sif = x; haveSif = true; changed = true; } }
        else if (kind == "servicelist") {
            DvbiServiceList x;
            if (parseServiceList(text, x)) { lists[info.location.empty() ? x.name : info.location] = x; changed = true; log("DVB-NIP: service list " + x.name + ", " + std::to_string(x.services.size()) + " service(s)"); }
        } else if (kind == "gateway") {
            GatewayConfig x;
            if (parseGatewayConfig(text, x)) {
                for (const GwSession& g : x.sessions) {
                    auto it = std::find_if(gw.sessions.begin(), gw.sessions.end(), [&](const GwSession& o) { return o.group == g.group && o.port == g.port; });
                    if (it == gw.sessions.end()) gw.sessions.push_back(g); else *it = g;
                }
                haveGw = true; changed = true;
            }
        }
        (void)changed;
        version++;
        FileCallback cb = fileCb;
        if (cb) cb(s.t.name, info, data);
    }

    void snapshot(DvbNipTelemetry& o) const {
        o.gseFrames = gseFrames; o.ipPackets = ipPackets; o.udpDatagrams = udp;
        o.announcement = announced; o.announceSource = annSource; o.streamChanges = streamChanges;
        o.haveNif = haveNif; o.haveSif = haveSif; o.haveGateway = haveGw;
        o.nif = nif; o.sif = sif; o.gateway = gw;
        for (auto& l : lists) { o.serviceLists.push_back(l.second); o.serviceCount += l.second.services.size(); }
        bool anyComplete = false;
        std::vector<const Sess*> order;
        auto a = sess.find("announcement");
        if (a != sess.end()) order.push_back(a->second.get());
        for (auto& s : sess) if (s.first != "announcement") order.push_back(s.second.get());
        for (const Sess* s : order) {
            DvbNipSessionTel t = s->t;
            const FluteStats& fs = s->fr->stats();
            t.packets = fs.packets; t.bad = fs.bad; t.fdtInstances = fs.fdtInstances; t.filesComplete = fs.filesComplete;
            const auto files = s->fr->files();
            t.files = files.size();
            for (const FluteFileInfo& f : files) {
                if (f.complete) { anyComplete = true; t.bytes += f.length; }
                if (o.files.size() >= 256) continue;
                DvbNipFileTel x;
                x.session = t.name; x.location = f.location; x.type = f.type; x.toi = f.toi; x.length = f.length;
                x.symbolsHave = f.symbolsHave; x.symbolsTotal = f.symbolsTotal; x.complete = f.complete; x.md5 = f.md5;
                auto k = kinds.find(t.name + "#" + std::to_string(f.toi));
                if (k != kinds.end()) x.kind = k->second;
                else x.kind = kindOfType(f.type);
                o.files.push_back(x);
            }
            o.sessions.push_back(t);
        }
        o.dataValid = anyComplete;
    }
};

DvbNipReceiver::DvbNipReceiver() : p_(new Impl) {
    Impl* p = p_.get();
    p->sink.onUdp = [p](const dvbsip::IpInfo& info, const uint8_t*, const uint8_t* payload, size_t n, double) { p->onUdp(info, payload, n); };
    p->rx.setDataFieldCallback([p](const uint8_t* bb, size_t n, int mod, int rate, bool sh, int tsGs) { p->onFrame(bb, n, mod, rate, sh, tsGs); });
}
DvbNipReceiver::~DvbNipReceiver() = default;

DvbsReceiver& DvbNipReceiver::phy() { return p_->rx; }
void DvbNipReceiver::configure(double inputRateHz) { p_->rx.configure(inputRateHz); }
bool DvbNipReceiver::ready() const { return p_->rx.ready(); }
void DvbNipReceiver::reset() { p_->rx.reset(); std::lock_guard<std::recursive_mutex> lk(p_->mu); p_->clearState(); }
void DvbNipReceiver::resetNow() { p_->rx.resetNow(); std::lock_guard<std::recursive_mutex> lk(p_->mu); p_->clearState(); }
void DvbNipReceiver::feed(const cf32* x, size_t n) { p_->rx.feed(x, n); }
void DvbNipReceiver::flush() { p_->rx.flush(); }
void DvbNipReceiver::setLogCallback(std::function<void(const std::string&)> cb) {
    { std::lock_guard<std::recursive_mutex> lk(p_->mu); p_->logCb = cb; }
    p_->rx.setLogCallback(std::move(cb));
}
void DvbNipReceiver::setFileCallback(FileCallback cb) { std::lock_guard<std::recursive_mutex> lk(p_->mu); p_->fileCb = std::move(cb); }

void DvbNipReceiver::feedIp(const uint8_t* ip, size_t n) {
    std::lock_guard<std::recursive_mutex> lk(p_->mu);
    p_->ipPackets++;
    p_->sink.push(ip, n, std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count());
}

bool DvbNipReceiver::fileData(const std::string& location, std::vector<uint8_t>& out) const {
    std::lock_guard<std::recursive_mutex> lk(p_->mu);
    for (auto& s : p_->sess) if (s.second->fr->fileData(location, out)) return true;
    return false;
}

bool DvbNipReceiver::telemetry(DvbNipTelemetry& out, uint64_t lastSeq) {
    DvbsTelemetry t;
    const bool have = p_->rx.telemetry(t, 0);
    DvbNipTelemetry o;
    if (have) {
        o.phy = t; o.state = t.state; o.cfoHz = t.cfoHz; o.snrDb = t.snrDb; o.blocksOk = t.blocksOk; o.blocksBad = t.blocksBad;
    }
    {
        std::lock_guard<std::recursive_mutex> lk(p_->mu);
        o.seq = (have ? t.seq : 0) + p_->version;
        p_->snapshot(o);
    }
    if (o.dataValid) o.state = 2;   // the announcement channel is being read: decoding, whatever the physical layer says (it has no transport stream)
    const bool fresh = lastSeq == 0 ? (have || o.seq > 0) : o.seq > lastSeq;
    if (fresh) out = std::move(o);
    return fresh;
}

} // namespace dect2

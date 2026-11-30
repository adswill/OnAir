// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// WirelessHART monitor (see whart_rx.h).
#include "dect2/whart/whart_rx.h"
#include "dect2/engine/channelizer.h"
#include "dect2/results/results_io.h"
#include "dect2/whart/whart_proto.h"
#include "dect2/whart/whart_tel.h"
#include "dect2/zigbee/zigbee_proto.h"
#include "dect2/zigbee/zigbee_rx.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <ctime>
#include <mutex>

namespace dect2 {

namespace {
constexpr double kChanRate = 4e6;   // what the 802.15.4 receiver is fed with: 4 samples per chip
}

struct WhartReceiver::Impl {
    struct Chan {
        int ch = 0;                 // 11 - 26, 0: the capture is one channel of unknown number
        ChannelFilter filt;
        ZigbeeReceiver zr;
        std::vector<cf32> buf;
    };

    std::mutex mu;
    double rateSet = 0;
    std::atomic<double> centerHz{0};
    std::atomic<uint32_t> mask{0xFFFF};
    std::atomic<bool> resetReq{true}, clearReq{false}, rebuildReq{true};

    double rate = 0;
    int64_t nIn = 0;
    std::vector<std::unique_ptr<Chan>> chans;
    WhartTelemetry tel, pub;
    double power = 0; int64_t nPower = 0;
    double nextReport = 0, lastGood = -100;
    double nextPps = 1; int ppsAcc = 0;
    // results loaded from a file, merged on the feed thread
    bool resClear = false, resLoad = false;
    WhartTelemetry loaded;
    double loadedAt = 0;

    double sigSec() const { return rate > 0 ? (double)nIn / rate : 0; }

    void build() {
        chans.clear();
        tel.channelMask = 0; tel.channelsListened = 0;
        if (rate < kChanRate - 1) return;
        const double c = centerHz.load();
        const uint32_t m = mask.load();
        const double lim = rate <= 5e6 ? 0.5 * rate + 1e3 : 0.46 * rate;   // the whole 2 MHz channel inside the converter's usable width
        auto add = [&](int ch, double off) {
            auto cp = std::make_unique<Chan>();
            cp->ch = ch;
            if (!cp->filt.configure(rate, off, kChanRate)) return;
            cp->zr.configure(kChanRate);
            cp->zr.setSignalOffset(0);
            cp->zr.setCenterHz(ch ? zigbee::channelMhz(ch) * 1e6 : 0);
            Impl* self = this; const int cch = ch;
            cp->zr.setFrameCallback([self, cch](const std::vector<uint8_t>& psdu, float rssi, double sec) { self->accept(cch, psdu, rssi, sec); }, true);
            if (ch) tel.channelMask |= 1u << (ch - zigbee::kFirstChannel);
            chans.push_back(std::move(cp));
        };
        if (c <= 0) add(0, 0);
        else
            for (int ch = zigbee::kFirstChannel; ch <= zigbee::kLastChannel; ch++) {
                if (!(m >> (ch - zigbee::kFirstChannel) & 1)) continue;
                const double off = zigbee::channelMhz(ch) * 1e6 - c;
                if (std::fabs(off) + 1e6 <= lim) add(ch, off);
            }
        tel.channelsListened = (int)chans.size();
    }

    void resetState() {
        rate = rateSet;
        nIn = 0; power = 0; nPower = 0; nextReport = 0.25 * rate; nextPps = rate; ppsAcc = 0; lastGood = -100;
        tel.inputRate = rate;
        build();
        rebuildReq = false;
    }

    static void shiftTimes(WhartTelemetry& t, double dt) {
        for (auto& p : t.networks) { p.firstSec += dt; p.lastSec += dt; }
        for (auto& d : t.devices) { d.firstSec += dt; d.lastSec += dt; }
        for (auto& f : t.log) f.sec += dt;
    }
    static void moveLists(WhartTelemetry& to, WhartTelemetry& from) {
        to.networks = std::move(from.networks); to.devices = std::move(from.devices); to.log = std::move(from.log);
        from.networks.clear(); from.devices.clear(); from.log.clear();
    }
    void takeRequests() {
        std::lock_guard<std::mutex> lk(mu);
        if (!resClear && !resLoad) return;
        if (resClear) { WhartTelemetry e; moveLists(tel, e); tel.blocksOk = tel.blocksBad = 0; tel.adverts = tel.joinKeyFrames = 0;
                        for (auto& v : tel.perType) v = 0; for (auto& v : tel.perChannel) v = 0; for (auto& v : tel.otherPerChannel) v = 0; resClear = false; }
        if (resLoad) { shiftTimes(loaded, tel.timeSec - loadedAt); moveLists(tel, loaded); resLoad = false; }
    }

    WhNetwork& network(uint16_t id) {
        for (auto& n : tel.networks) if (n.networkId == id) return n;
        if (tel.networks.size() >= kWhNetMax) {
            auto it = std::min_element(tel.networks.begin(), tel.networks.end(), [](const WhNetwork& a, const WhNetwork& b) { return a.lastSec < b.lastSec; });
            tel.networks.erase(it);
        }
        WhNetwork n; n.networkId = id; n.firstSec = sigSec();
        tel.networks.push_back(n);
        return tel.networks.back();
    }
    WhDevice& device(uint16_t net, int nick, uint64_t eui) {
        for (auto& d : tel.devices) {
            if (d.networkId != net) continue;
            if ((nick >= 0 && d.nickNum == nick) || (eui && d.euiNum == eui)) {
                if (nick >= 0 && d.nickNum < 0) { d.nickNum = nick; d.nickname = whart::nicknameText((uint16_t)nick); }
                if (eui && !d.euiNum) { d.euiNum = eui; d.eui64 = whart::eui64Text(eui); }
                return d;
            }
        }
        if (tel.devices.size() >= kWhDevMax) {
            auto it = std::min_element(tel.devices.begin(), tel.devices.end(), [](const WhDevice& a, const WhDevice& b) { return a.lastSec < b.lastSec; });
            tel.devices.erase(it);
        }
        WhDevice d; d.networkId = net; d.firstSec = sigSec();
        if (nick >= 0) { d.nickNum = nick; d.nickname = whart::nicknameText((uint16_t)nick); }
        if (eui) { d.euiNum = eui; d.eui64 = whart::eui64Text(eui); }
        if (nick == 0xF980) d.role = "network manager";
        else if (nick == 0xF981) d.role = "gateway";
        else d.role = "device";
        tel.devices.push_back(d);
        return tel.devices.back();
    }

    void accept(int ch, const std::vector<uint8_t>& psdu, float rssi, double sec) {
        whart::Dlpdu d;
        if (!whart::analyse(psdu.data(), psdu.size(), d)) {
            tel.blocksBad++;
            if (ch >= zigbee::kFirstChannel && ch <= zigbee::kLastChannel) tel.otherPerChannel[ch - zigbee::kFirstChannel]++;
            return;
        }
        const int64_t wall = (int64_t)time(nullptr);
        tel.blocksOk++; ppsAcc++; lastGood = sigSec();
        tel.perType[d.type & 7]++;
        if (ch >= zigbee::kFirstChannel && ch <= zigbee::kLastChannel) tel.perChannel[ch - zigbee::kFirstChannel]++;
        if (!d.networkKey) tel.joinKeyFrames++;
        WhNetwork& n = network(d.networkId);
        n.packets++; n.perType[d.type & 7]++; n.rssi = rssi; n.lastSec = sigSec(); n.lastWall = wall;
        if (ch) n.channelsSeen |= 1u << (ch - zigbee::kFirstChannel);
        if (d.type == whart::Advertise) {
            n.adverts++; n.lastAsn = d.asn; n.joinControl = d.joinControl; n.channelMap = d.channelMap; tel.adverts++;
        }
        WhFrame lf;
        lf.wallTime = wall; lf.sec = sec; lf.channel = ch; lf.networkId = d.networkId; lf.type = whart::typeName(d.type);
        lf.priority = d.type == whart::Data ? whart::priorityName(d.priority) : ""; lf.src = whart::srcText(d); lf.dst = whart::dstText(d);
        lf.len = (int)psdu.size(); lf.rssi = rssi; lf.seq = d.seq; lf.info = d.info;
        tel.log.insert(tel.log.begin(), std::move(lf));
        if (tel.log.size() > kWhLogMax) tel.log.pop_back();
        // the sender of this transmission (an ACK carries only the receiver's address in the sense of the sender, shown too)
        {
            WhDevice& dv = device(d.networkId, d.srcLong ? -1 : (int)d.srcShort, d.srcLong ? d.srcExt : 0);
            dv.packets++; dv.rssi = rssi; dv.lastSec = sigSec(); dv.lastWall = wall; dv.last = d.info; if (ch) dv.channel = ch;
            if (d.networkKey) dv.joined = true;
            if (d.type == whart::Advertise && dv.role == "device") dv.role = "advertising device";
        }
        // the originator when the data was relayed
        if (d.type == whart::Data && d.npdu) {
            const bool same = d.netSrcLong == d.srcLong && (d.netSrcLong ? d.netSrcExt == d.srcExt : d.netSrcShort == d.srcShort);
            if (!same) {
                WhDevice& dv = device(d.networkId, d.netSrcLong ? -1 : (int)d.netSrcShort, d.netSrcLong ? d.netSrcExt : 0);
                dv.packets++; dv.lastSec = sigSec(); dv.lastWall = wall; dv.last = d.info;
            }
        }
    }

    void report() {
        tel.seq++;
        tel.timeSec = sigSec();
        tel.levelDb = nPower ? (float)(10 * std::log10(power / (double)nPower + 1e-20)) : -200.f;
        power = 0; nPower = 0;
        tel.state = sigSec() - lastGood < 5 ? 1 : 0;
        tel.dataValid = tel.state >= 1;
        while ((double)nIn >= nextPps && rate > 0) {
            tel.pps = (float)ppsAcc;
            tel.ppsHist.push_back((float)ppsAcc);
            if (tel.ppsHist.size() > 120) tel.ppsHist.erase(tel.ppsHist.begin());
            ppsAcc = 0; nextPps += rate;
        }
        WhartTelemetry out = tel;
        std::stable_sort(out.networks.begin(), out.networks.end(), [](const WhNetwork& x, const WhNetwork& y) { return x.lastSec > y.lastSec; });
        std::stable_sort(out.devices.begin(), out.devices.end(), [](const WhDevice& x, const WhDevice& y) { return x.lastSec > y.lastSec; });
        for (WhNetwork& p : out.networks) {
            int k = 0;
            for (const WhDevice& d : out.devices) if (d.networkId == p.networkId) k++;
            p.devices = k;
        }
        std::lock_guard<std::mutex> lk(mu);
        pub = std::move(out);
    }
};

WhartReceiver::WhartReceiver() : p_(std::make_unique<Impl>()) {}
WhartReceiver::~WhartReceiver() = default;

void WhartReceiver::configure(double r) { std::lock_guard<std::mutex> lk(p_->mu); p_->rateSet = r; p_->resetReq = true; }
void WhartReceiver::setCenterHz(double hz) { if (hz != p_->centerHz.load()) { p_->centerHz = hz; p_->resetReq = true; } }
void WhartReceiver::setChannelMask(uint32_t m) { if ((m & 0xFFFF) != p_->mask.load()) { p_->mask = m & 0xFFFF; p_->resetReq = true; } }
bool WhartReceiver::ready() const { std::lock_guard<std::mutex> lk(p_->mu); return p_->rateSet >= whartTuning().minSampleRate - 1; }
void WhartReceiver::reset() { p_->resetReq = true; }
void WhartReceiver::clearResults() {
    {
        std::lock_guard<std::mutex> lk(p_->mu);
        WhartTelemetry e;
        Impl::moveLists(p_->pub, e);
        p_->resLoad = false; p_->resClear = true;
        p_->pub.seq++;
    }
}

void WhartReceiver::feed(const cf32* x, size_t n) {
    Impl& m = *p_;
    if (m.resetReq.exchange(false)) m.resetState();
    m.takeRequests();
    if (m.rate <= 0 || n == 0) return;
    if (m.chans.empty()) {   // below 4 Msps, or no channel inside the window: only the clock and the level
        m.nIn += (int64_t)n;
        for (size_t i = 0; i < n; i++) m.power += (double)std::norm(x[i]);
        m.nPower += (int64_t)n;
        if ((double)m.nIn >= m.nextReport) { m.nextReport += 0.25 * m.rate; m.report(); }
        return;
    }
    for (size_t i = 0; i < n; i++) {
        const float re = x[i].real(), im = x[i].imag();
        if (std::isfinite(re) && std::isfinite(im)) m.power += (double)re * re + (double)im * im;
    }
    m.nPower += (int64_t)n;
    for (auto& c : m.chans) {
        c->buf.clear();
        c->filt.process(x, n, c->buf);
        if (!c->buf.empty()) c->zr.feed(c->buf.data(), c->buf.size());
    }
    m.nIn += (int64_t)n;
    while ((double)m.nIn >= m.nextReport) { m.nextReport += 0.25 * m.rate; m.report(); }
}

std::string WhartReceiver::saveResults() const {
    std::lock_guard<std::mutex> lk(p_->mu);
    return results::pack(p_->pub.timeSec, p_->pub.networks, p_->pub.devices, p_->pub.log);
}
bool WhartReceiver::loadResults(const std::string& blob) {
    double t0 = 0;
    WhartTelemetry l;
    if (!results::unpack(blob, t0, l.networks, l.devices, l.log)) return false;
    std::lock_guard<std::mutex> lk(p_->mu);
    Impl::shiftTimes(l, p_->pub.timeSec - t0);
    WhartTelemetry c = l;
    Impl::moveLists(p_->pub, c);
    Impl::moveLists(p_->loaded, l);
    p_->loadedAt = p_->pub.timeSec;
    p_->resLoad = true; p_->resClear = false;
    p_->pub.seq++;
    return true;
}
bool WhartReceiver::telemetry(WhartTelemetry& out, uint64_t lastSeq) {
    std::lock_guard<std::mutex> lk(p_->mu);
    if (p_->pub.seq <= lastSeq) return false;
    out = p_->pub;
    return true;
}

ModeTuning whartTuning() {
    ModeTuning t;
    t.stdMode = 909; t.id = "whart"; t.name = "WirelessHART";
    t.minMhz = 2405; t.maxMhz = 2480; t.defMhz = 2440;   // the middle of the band: a 20 Msps window holds channels 15 - 20 or so
    t.sampleRate = 20000000;                 // a wide window: the network hops over channels 11 - 25
    t.basebandHz = 0;
    t.bandwidthMhz = 20;
    t.minSampleRate = 4000000;               // one channel at the centre needs 4 Msps
    t.tuneOffsetHz = 0;
    return t;
}

} // namespace dect2

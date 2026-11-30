// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// APRS / Packet receiver: one 25 kHz FM channel, AX.25 at 1200 baud (Bell 202 AFSK) and 9600 baud (G3RUH) decoded at the same time.
// Front end: mix out the signal offset, decimate to about 100 kHz, resample to exactly 96 kHz, channel filter, FM discriminator.
// 1200 baud: the audio goes to 48 kHz and three tone-correlator pairs run side by side (different windows and clock-loop speeds), each
// with six slicers (five mark / space weights from -6 to +6 dB and one AGC per tone: the multi-slicer idea of good TNCs), so pre-emphasised,
// de-emphasised and flat audio all decode; a frame is kept once even when several of them decode it. Optional audio emphasis, optional
// "fix bits" (a failed frame retried with one or two bits flipped), and a sound-card mode where the input is FM-demodulated audio.
// 9600 baud: two slicers with different filters, a clock loop, the G3RUH descrambler (x^17 + x^12 + 1) and NRZI.
// The frame layer is packet_ax25.*, the APRS layer packet_aprs.*.
#include <atomic>
#include "dect2/session/mode_adapters.h"
#include "dect2/wirecap/wire.h"
#include "dect2/packet/packet_rx.h"
#include "dect2/automation/engine.h"
#include "dect2/results/results_io.h"
#include "dect2/net/feeds.h"
#include "dect2/dmr/dmr_dsp.h"
#include "dect2/dsp/exact_resampler.h"
#include "dect2/packet/packet_aprs.h"
#include "dect2/packet/packet_ax25.h"
#include "dect2/packet/packet_demod.h"
#include "dect2/packet/packet_fec.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <complex>
#include <deque>
#include "../audio/ham_listen.h"
#include <mutex>
#include <unordered_map>

namespace dect2 {

namespace {

using pktdemod::kMidRate;
constexpr size_t kMaxFramesBase = 200, kMaxStationsBase = 300;
constexpr int64_t kDupWindow = (int64_t)(0.03 * kMidRate);   // the same bytes this close together are one transmission
constexpr double kDigiWindowSec = 30.0;                       // the same source, destination and text again within this: a digipeated copy
const std::vector<float> kSlicerGains = {1.0f, 0.71f, 1.41f, 0.5f, 2.0f};   // mark against space: 0, -3, +3, -6, +6 dB (index 0 counts the failures)
using pktdemod::AfskMulti;
typedef pktdemod::FskSlicer Fsk9600;

uint64_t hashBytes(const std::vector<uint8_t>& d) {
    uint64_t h = 1469598103934665603ULL;
    for (uint8_t b : d) { h ^= b; h *= 1099511628211ULL; }
    return h;
}

struct Rec { PacketStation s; };

// A callsign as the packet carries it, for comparing: blanks at the ends cut, upper case
static std::string callKey(const std::string& c) {
    const size_t a = c.find_first_not_of(' '), b = c.find_last_not_of(' ');
    std::string s = a == std::string::npos ? std::string() : c.substr(a, b - a + 1);
    for (char& ch : s) if (ch >= 'a' && ch <= 'z') ch = (char)(ch - 32);
    return s;
}

} // namespace

struct PacketReceiver::Impl {
    std::mutex procMu, telMu;
    std::function<void(const std::string&)> log;
    std::function<void(const ax25::Frame&, int)> frameTap;   // setFrameTap (set under procMu)

    double fs = 0;
    std::atomic<int> capScale{1};          // setTableScale(): frame and station caps times this
    size_t kMaxFrames() const { return kMaxFramesBase * (size_t)capScale.load(); }
    size_t kMaxStations() const { return kMaxStationsBase * (size_t)capScale.load(); }
    bool narrow = false;                   // setNarrowChannel()
    int fixBits = 0;                       // setFixBits()
    bool vote = true;                      // setVote(): failed frames are voted over the demodulators' copies
    PacketPathGraph paths;                 // who repeated what
    int emphasis = 0;                      // setEmphasis(): 0 auto (the slicers cover it), 1 de-emphasis, 2 pre-emphasis
    bool audioIn = false;                  // setAudioInput(): the input is FM-demodulated audio
    bool wideInput = false;                // setWideInput(): one carrier brought to 192 ksps by the whole-span bank (the radio's minimum rate does not apply)
    bool isReady = false;
    pktdemod::FmFront fe;
    hfdig::Listen listen;                  // "Listen": the demodulated audio, 8 kHz, on the sound card (off by default)
    dmr::Fir<float> audio8;                // 48 -> 8 kHz low-pass for Listen
    std::vector<float> a8;
    dmr::Fir<float> audio48;               // 96 -> 48 kHz low-pass for the 1200 baud path
    dmr::Fir<float> lp9600[2];
    AfskMulti afsk[3];
    std::vector<std::unique_ptr<PacketFecRx>> fec;
    pktdemod::Emphasis emph;
    Fsk9600 fsk[2];
    // "fix bits": stretches of a frame's length that failed, tried again a little later unless another demodulator got the frame
    struct Cand { std::vector<uint8_t> bits; int64_t t; int baud; };
    std::deque<Cand> cands;
    std::unordered_map<std::string, double> heard;   // source > destination : text -> last time (signal seconds), for digipeated copies
    double twistSum = 0; int twistN = 0;
    std::vector<float> a48, f9[2];
    float peakNow = 0;                     // largest |sample| of the audio fed to the AFSK demodulators, since the last report
    float peakRing[4] = {0, 0, 0, 0};      // the last four reports (0.25 s each): the last second
    unsigned peakPos = 0;

    int64_t nextReport = 0;
    uint64_t seq = 0;

    // results
    struct Recent { uint64_t h; int64_t t; int baud; };
    std::deque<Recent> recent;
    struct Fail { int baud; int64_t t; bool carrier; };
    std::deque<Fail> fails;
    std::deque<PacketFrameInfo> frames;
    std::unordered_map<std::string, Rec> stations;
    AprsMessageLog msgs;                   // messages and bulletins (aprs_board.h)
    AprsTrendStore telTrends;              // the scaled telemetry series per station (aprs_trend.h)
    PacketTelemetry t;
    int lastState = 0;
    PacketTelemetry pub;
    double lastNow = 0;                    // signal time of the last report: the kept lists move back by it when the clock starts again

    double now() const { return (double)fe.n96 / kMidRate; }
    void say(const std::string& s) { if (log) log(s); }

    void configure(double rate) {
        fs = rate;
        isReady = false;
        // 25 kHz channel: 9 / 17 kHz (FmFront's default). 12.5 kHz channel: 6.5 / 10.5 kHz, so a neighbour 12.5 kHz away is cut hard
        fe.chanPass = narrow ? 6500.0 : 9000.0; fe.chanStop = narrow ? 10500.0 : 17000.0;
        // the AFC follows a carrier up to 12 kHz off; in a 12.5 kHz channel that would be the neighbour's carrier, so it only follows radios within 4 kHz
        fe.afcMaxHz = narrow ? 4000.0 : 12000.0;
        // the 1200 baud demodulators get a narrower channel of their own (threshold about 2 dB lower); the 9600 baud ones keep the wide one
        fe.chanPass2 = narrow ? 0.0 : 4500.0; fe.chanStop2 = fe.chanPass2 * 1.8;
        if (!fe.configure(fs, wideInput ? 192000.0 : packetTuning().minSampleRate)) return;
        audio8.design(dmr::lowpassTaps(3200.0, 800.0, 48000.0, 50, 9), 6);
        audio48.design(dmr::lowpassTaps(3300.0, 8000.0, kMidRate, 50, 9), 2);
        lp9600[0].design(dmr::lowpassTaps(5200.0, 11000.0, kMidRate, 40, 9), 1);
        lp9600[1].design(dmr::lowpassTaps(4000.0, 9000.0, kMidRate, 40, 9), 1);
        afsk[0].init(40, false, kSlicerGains, true, 0.70f, 0.80f);
        afsk[1].init(40, true, kSlicerGains, true, 0.75f, 0.85f);
        afsk[2].init(32, false, kSlicerGains, true, 0.80f, 0.88f);
        fsk[0].init(0.70f, 0.80f);
        fsk[1].init(0.75f, 0.85f);
        for (int i = 0; i < 3; i++)
            for (size_t k = 0; k < afsk[i].chains.size(); k++)
                afsk[i].chains[k].hdlc.setCallback([this, i, k](const std::vector<uint8_t>& dat, bool ok) { onRaw(1200, i * 16 + (int)k, dat, ok, afsk[i].pos * 2); });
        // FX.25 and IL2P on the same line bits (IL2P is not differentially coded and only makes sense before the 9600 scrambler, so the 1200 baud chains only)
        fec.clear();
        for (int i = 0; i < 3; i++)
            for (size_t k = 0; k < afsk[i].chains.size(); k++) {
                auto f = std::make_unique<PacketFecRx>();
                f->setSink([this, i, k](const std::vector<uint8_t>& dat, int, bool) { onRaw(1200, -1, dat, true, afsk[i].pos * 2); });
                PacketFecRx* fp = f.get();
                afsk[i].chains[k].hdlc.setBitTap([fp](int lv) { fp->lineBit(lv, true); });
                fec.push_back(std::move(f));
            }
        for (int i = 0; i < 2; i++) fsk[i].hdlc.setCallback([this, i](const std::vector<uint8_t>& dat, bool ok) { onRaw(9600, i, dat, ok, fsk[i].pos); });
        applyFixBits();
        emph.set(emphasis);
        isReady = true;
        resetState();
    }

    void resetState() {
        const double off = fe.offsetHz;
        fe.reset(); fe.offsetHz = off;
        audio48.reset(); audio8.reset(); listen.reset(); lp9600[0].reset(); lp9600[1].reset();
        peakNow = 0; for (auto& v : peakRing) v = 0;
        for (auto& a : afsk) a.reset();
        for (auto& a : fsk) a.reset();
        emph.reset();
        nextReport = 0;
        recent.clear(); fails.clear(); cands.clear(); heard.clear();
        twistSum = 0; twistN = 0;
        shiftTimes(-lastNow);              // the frames and stations stay (clearResults)
        lastNow = 0;
        const uint64_t s = seq;
        t = PacketTelemetry();
        t.inputRate = fs;
        t.last1200Sec = t.last9600Sec = t.lastAprsSec = -1e9;
        lastState = 0;
        std::lock_guard<std::mutex> lk(telMu);
        const uint64_t ps = pub.seq;
        pub = PacketTelemetry();
        pub.seq = std::max(s, ps);
        seq = pub.seq;
        pub.inputRate = fs;
        fillLists(pub);
        pub.seq = ++seq;
        say("APRS / Packet: listening for 1200 and 9600 baud AX.25");
    }

    void shiftTimes(double dt) {
        for (auto& f : frames) f.timeSec += dt;
        for (auto& kv : stations) {
            kv.second.s.lastHeardSec += dt;
            kv.second.s.wx.timeSec += dt;
            for (AprsWx& w : kv.second.s.wxHist) w.timeSec += dt;
        }
        msgs.shiftTimes(dt);
        telTrends.shiftTimes(dt);
        paths.shiftTimes(dt);
    }
    void fillLists(PacketTelemetry& o) const {
        o.frames.assign(frames.begin(), frames.end());
        std::vector<const PacketStation*> order;
        for (const auto& kv : stations) order.push_back(&kv.second.s);
        std::sort(order.begin(), order.end(), [](const PacketStation* a, const PacketStation* b) { return a->lastHeardSec > b->lastHeardSec; });
        o.stations.clear();
        for (const PacketStation* s : order) o.stations.push_back(*s);
        o.messages = msgs.list();
        o.telTrends = telTrends;
        o.myCall = msgs.myCall();
    }
    void republish() {   // procMu held: the lists alone, with no signal to wait for
        std::lock_guard<std::mutex> lk(telMu);
        fillLists(pub);
        pub.seq = ++seq;
    }

    // ---- frames
    void applyFixBits() {
        const bool want = fixBits > 0 || vote;
        auto cb = [this](int baud, const AfskMulti* a, const Fsk9600* f) {
            return [this, baud, a, f](const std::vector<uint8_t>& bits) {
                if (!fe.carrierRecent(0.1) || cands.size() >= 48) return;   // no carrier: noise between two random flags
                cands.push_back({bits, a ? a->pos * 2 : f->pos, baud});
            };
        };
        for (auto& a : afsk)
            for (auto& ch : a.chains) ch.hdlc.setRawCallback(want ? ax25::HdlcRx::RawCallback(cb(1200, &a, nullptr)) : nullptr);
        for (auto& f : fsk) f.hdlc.setRawCallback(want ? ax25::HdlcRx::RawCallback(cb(9600, nullptr, &f)) : nullptr);
        cands.clear();
    }

    // the failed stretches once every demodulator is past them: skipped when one of them got the frame. Per transmission: first the demodulators'
    // copies are voted (ax25::voteRepair), then, with "fix bits" on, each copy gets the bit-flip patterns (at most three tries per frame)
    void repairCands() {
        while (!cands.empty() && cands.front().t < fe.n96 - 2 * kDupWindow) {
            std::vector<Cand> grp;
            const int64_t t0 = cands.front().t;
            const int baud = cands.front().baud;
            for (auto it = cands.begin(); it != cands.end();) {
                if (it->baud == baud && std::llabs(it->t - t0) < kDupWindow && it->t < fe.n96 - 2 * kDupWindow) { grp.push_back(std::move(*it)); it = cands.erase(it); }
                else ++it;
            }
            bool had = false;
            for (const Recent& r : recent) if (r.baud == baud && std::llabs(r.t - t0) < 3 * kDupWindow) { had = true; break; }
            if (had) continue;
            std::vector<uint8_t> out;
            if (vote && grp.size() >= 2) {
                std::vector<std::vector<uint8_t>> copies;
                for (const Cand& c : grp) copies.push_back(c.bits);
                ax25::VoteResult vr;
                if (ax25::voteRepair(copies, ax25::plausibleFrame, vr)) {
                    t.votedFrames++;
                    onRaw(baud, -1, vr.frame, true, t0, 4);
                    continue;
                }
            }
            if (!fixBits) continue;
            int tries = 0;
            for (const Cand& c : grp) {
                if (tries >= 3) break;
                tries++;
                const int n = ax25::repairFrame(c.bits, ax25::fixPatterns(fixBits, c.baud == 9600), out, ax25::plausibleFrame);
                if (!n) continue;
                t.fixedFrames++;
                onRaw(c.baud, -1, out, true, c.t, n);
                break;
            }
        }
    }

    void onRaw(int baud, int variant, const std::vector<uint8_t>& dat, bool ok, int64_t tt, int fixedBits = 0) {
        if (!ok) {
            if (variant == 0) fails.push_back({baud, tt, fe.carrierRecent(0.2) && tt - fe.carrierSince > (int64_t)(0.05 * kMidRate)});         // one demodulator counts the failures; another one may still get the frame
            return;
        }
        const uint64_t h = hashBytes(dat);
        while (!recent.empty() && recent.front().t < tt - 4 * kDupWindow) recent.pop_front();
        for (const Recent& r : recent) if (r.h == h && r.baud == baud && std::llabs(r.t - tt) < kDupWindow) return;
        recent.push_back({h, tt, baud});
        if (baud == 1200 && variant >= 0) {   // the tone balance of this frame, from the demodulator that got it
            const AfskMulti& a = afsk[std::min(2, variant / 16)];
            if (a.markAvg > 0 && a.spaceAvg > 0) { twistSum += a.markDb() - a.spaceDb(); twistN++; }
        }
        accept(baud, dat, tt, fixedBits);
    }

    void flushFails(bool all) {
        while (!fails.empty() && (all || fails.front().t < fe.n96 - (int64_t)(1.3 * kMidRate))) {
            const Fail f = fails.front();
            fails.pop_front();
            if (!f.carrier) continue;                              // no carrier then: random bits of noise
            if (f.baud == 1200) t.bad1200++; else t.bad9600++;
            t.blocksBad++;
            if (t.blocksBad <= 20) say(std::string("APRS: a ") + std::to_string(f.baud) + " baud frame failed the check at " + std::to_string((double)f.t / kMidRate) + " s");
        }
    }

    void touchStation(const std::string& call, const aprs::Info* a, bool object, const std::string& via, double tnow) {
        auto it = stations.find(call);
        if (it == stations.end()) {
            if (stations.size() >= kMaxStations()) {
                auto old = stations.begin();
                for (auto j = stations.begin(); j != stations.end(); ++j) if (j->second.s.lastHeardSec < old->second.s.lastHeardSec) old = j;
                telTrends.forget(old->first);
                stations.erase(old);
            }
            it = stations.emplace(call, Rec()).first;
            it->second.s.call = call;
            if (stations.size() <= 40) say("APRS: new station " + call);
        }
        PacketStation& s = it->second.s;
        s.lastHeardSec = tnow;
        s.count++;
        s.isObject = object;
        s.via = via;
        if (!a) return;
        if (a->hasPos) {
            s.hasPos = true; s.lat = a->lat; s.lon = a->lon;
            s.hasAlt = a->hasAlt; s.altM = a->altM;
            s.hasCourse = a->hasCourse; s.courseDeg = a->courseDeg;
            s.hasSpeed = a->hasSpeed; s.speedKnots = a->speedKnots;
            if (a->symTable) { s.symTable = a->symTable; s.symCode = a->symCode; }
            s.comment = a->comment;
        } else if (a->type == "Status") s.comment = a->text;
        if (a->hasWx) {   // a weather report, with or without a position (aprs_board.h)
            const AprsWx w = aprsWxFromReport(a->wx, tnow);
            if (w.any()) { aprsWxAdd(s.wx, s.wxHist, w); s.hasWx = true; }
        }
    }

    void accept(int baud, const std::vector<uint8_t>& dat, int64_t tt, int fixedBits) {
        const double tnow = (double)tt / kMidRate;
        ax25::Frame f;
        if (!ax25::parseFrame(dat.data(), dat.size(), f)) { t.blocksBad++; if (baud == 1200) t.bad1200++; else t.bad9600++; return; }
        if (wire::on(wire::Aprs)) wire::Hub::get().publish(wire::Aprs, dat);
        if (frameTap) frameTap(f, baud);
        t.blocksOk++;
        if (baud == 1200) { t.ok1200++; t.last1200Sec = tnow; } else { t.ok9600++; t.last9600Sec = tnow; }
        aprs::Info a;
        std::string inner;                 // a third-party packet: the station inside it
        const bool isAprs = f.isUi() && f.pid == 0xF0 && aprs::parseFull(f.to.call, f.info, a, &inner);
        PacketFrameInfo pf;
        pf.timeSec = tnow; pf.from = f.from.str(); pf.to = f.to.str(); pf.path = f.pathStr(); pf.info = f.info; pf.baud = baud;
        if (isAprs) {
            pf.type = a.type; pf.summary = a.summary; pf.hasPos = a.hasPos; pf.lat = a.lat; pf.lon = a.lon;
            t.aprsFrames++; t.lastAprsSec = tnow;
        } else {
            pf.type = f.typeName();
            pf.summary = "AX.25 " + f.typeName() + (f.info.empty() ? "" : ": " + f.info);
        }
        if (fixedBits) pf.summary += fixedBits == 4 ? " [repaired by vote]" : fixedBits == 3 ? " [2 bits fixed]" : " [1 bit fixed]";
        // the same packet again through a digipeater (only the path differs): listed, but not counted, gated or announced twice
        const std::string key = pf.from + ">" + pf.to + ":" + f.info;
        auto hk = heard.find(key);
        const bool digiCopy = hk != heard.end() && tnow - hk->second < kDigiWindowSec && tnow >= hk->second;
        heard[key] = tnow;
        {   // who repeated what: the position of the source from this frame, or from what is known of it
            bool ppos = false; double plat = 0, plon = 0;
            if (isAprs && a.hasPos && a.type != "Object" && a.type != "Item" && inner.empty()) { ppos = true; plat = a.lat; plon = a.lon; }
            else { auto st = stations.find(pf.from); if (st != stations.end() && st->second.s.hasPos) { ppos = true; plat = st->second.s.lat; plon = st->second.s.lon; } }
            paths.observe(f, tnow, ppos, plat, plon, digiCopy);
        }
        if (heard.size() > 2000) for (auto it = heard.begin(); it != heard.end();) it = tnow - it->second > kDigiWindowSec ? heard.erase(it) : std::next(it);
        if (digiCopy) {
            t.digiCopies++;
            pf.summary = "(again, via " + (pf.path.empty() ? std::string("direct") : pf.path) + ") " + pf.summary;
            if (Feeds::get().wantKiss()) Feeds::get().kiss(dat.data(), dat.size());   // KISS clients get every frame, as from a TNC
            frames.push_back(pf);
            while (frames.size() > kMaxFrames()) frames.pop_front();
            auto st = stations.find(pf.from);
            if (st != stations.end()) st->second.s.lastHeardSec = tnow;
            clearFailsNear(baud, tt);
            return;
        }
        if (Feeds::get().wantAprs()) Feeds::get().aprs(dat, pf.from, pf.to, pf.path, f.info, f.isUi() && f.pid == 0xF0);   // the data feeds out (feeds.h)
        if (automation::wants(automation::FAprs)) {   // the automations (automation/engine.h)
            automation::Event ev("aprs.packet");
            ev.at(automation::wallNow(), "APRS", 0);
            ev.str("from", pf.from).str("to", pf.to).str("path", pf.path).str("info", f.info).str("type", pf.type).str("summary", pf.summary);
            if (pf.hasPos) ev.num("lat", pf.lat).num("lon", pf.lon);
            automation::emit(std::move(ev));
        }
        frames.push_back(pf);
        while (frames.size() > kMaxFrames()) frames.pop_front();
        if (!inner.empty()) {   // the gateway that sent it is heard, the station inside is where the position goes
            touchStation(pf.from, nullptr, false, "", tnow);
            touchStation(inner, &a, false, "", tnow);
            stations[inner].s.via = pf.from;
        } else touchStation(pf.from, isAprs ? &a : nullptr, false, "", tnow);
        if (isAprs && (a.type == "Object" || a.type == "Item") && !a.name.empty()) touchStation(a.name, &a, true, inner.empty() ? pf.from : inner, tnow);
        if (isAprs && a.type == "Message") noteMessage(inner.empty() ? pf.from : inner, a, tnow);
        {   // telemetry: the definitions a station sends to itself, and its T# frames (aprs_telemetry.h)
            const std::string src = inner.empty() ? pf.from : inner;
            if (isAprs && a.type == "Message" && callKey(a.name) == callKey(src)) noteTelemetryDefs(src, a.text);
            else if (f.isUi() && f.pid == 0xF0 && f.info.rfind("T#", 0) == 0) noteTelemetryFrame(src, f.info, tnow);
        }
        clearFailsNear(baud, tt);
    }

    // the definitions a station sends to itself (PARM., UNIT., EQNS., BITS.): kept for that station
    void noteTelemetryDefs(const std::string& src, const std::string& text) {
        auto it = stations.find(src);
        if (it != stations.end() && aprsTelemetryFeedDefs(text, it->second.s.tel)) it->second.s.hasTel = true;
    }
    // a T# frame: its raw values and bits kept, the scaled values into the station's trend series
    void noteTelemetryFrame(const std::string& src, const std::string& info, double tnow) {
        auto it = stations.find(src);
        TelemetryFrame fr;
        if (it == stations.end() || !aprsTelemetryParseT(info, fr)) return;
        PacketStation& s = it->second.s;
        s.hasTelFrame = true; s.telFrame = fr; s.telFrameSec = tnow;
        const auto v = aprsTelemetryApply(s.tel, fr.raw);
        for (size_t i = 0; i < 5; i++) s.telScaled[i] = v[i];
        aprsTrendAddTelemetry(telTrends, src, tnow, s.tel, fr.raw);
    }

    // a message, bulletin, ack or reject: into the Messages view, and new ones to the automations (aprs.message)
    void noteMessage(const std::string& from, const aprs::Info& a, double tnow) {
        msgs.setMax(500 * (size_t)capScale.load());
        if (msgs.add(tnow, from, a) != AprsMessageLog::Added::New) return;
        const AprsMessage& m = msgs.list()[(size_t)msgs.lastIndex()];
        if (m.toMe) say("APRS: message to you from " + m.from + ": " + m.text);
        if (!automation::wants(automation::FAprs)) return;
        automation::Event ev("aprs.message");
        ev.at(automation::wallNow(), "APRS", 0);
        ev.str("from", m.from).str("to", m.to).str("text", m.text).str("msgno", m.msgNo).str("kind", aprsMsgKindName(m.kind)).flag("to_me", m.toMe);
        automation::emit(std::move(ev));
    }

    // a good frame explains a failure of another demodulator at the same moment (a failure is only counted 1.3 s after it, for this)
    void clearFailsNear(int baud, int64_t tt) {
        for (auto it = fails.begin(); it != fails.end();) {
            // the other speed's demodulator sees rubbish while a frame of this speed is on the air: those are not failures either
            const bool same = it->baud == baud && std::llabs(it->t - tt) < (int64_t)(0.08 * kMidRate);
            const bool other = it->baud != baud && it->t <= tt && tt - it->t < (int64_t)(1.2 * kMidRate);
            if (same || other) it = fails.erase(it); else ++it;
        }
    }

    void publish() {
        flushFails(false);
        const double tnow = now();
        lastNow = tnow;
        t.timeSec = tnow;
        t.carrier = fe.carrierRecent(0.2);
        t.dataValid = tnow - std::max(t.last1200Sec, t.last9600Sec) < 15.0;
        t.state = t.dataValid ? 2 : (t.carrier || fe.carrierRecent(5) ? 1 : 0);
        t.cfoHz = audioIn ? 0 : fe.cfoHz();
        t.snrDb = (float)fe.snrEma;
        t.levelDb = fe.takeLevelDb();
        peakRing[peakPos++ & 3] = peakNow; peakNow = 0;
        float pk = 0;
        for (float v : peakRing) pk = std::max(pk, v);
        t.peakDbfs = (float)(20 * std::log10(std::max(pk, 1e-10f)));
        if (twistN) {
            t.twistDb = (float)(twistSum / twistN);
            t.twistFrames = (uint32_t)twistN;
            if (twistN > 50) { twistN = 25; twistSum = t.twistDb * twistN; }   // the newer frames count more
        }
        if (t.state != lastState) {
            say(t.state == 2 ? "APRS: decoding frames" : t.state == 1 ? "APRS: signal, no good frame lately" : "APRS: no signal");
            lastState = t.state;
        }
        PacketTelemetry o = t;
        fillLists(o);
        o.directFrames = paths.directFrames();
        paths.snapshot(tnow, [this](const std::string& call, double& la, double& lo) {
            auto it = stations.find(call);
            if (it == stations.end() || !it->second.s.hasPos) return false;
            la = it->second.s.lat; lo = it->second.s.lon;
            return true;
        }, o.digis, o.edges);
        std::lock_guard<std::mutex> lk(telMu);
        o.seq = ++seq;
        pub = std::move(o);
    }

    void feed(const cf32* x, size_t n) {
        if (!isReady || n == 0) return;
        const std::vector<float>& disc = fe.process(x, n);
        a48.clear();
        const std::vector<float>& d1200 = fe.narrowDisc();
        audio48.process(d1200.data(), d1200.size(), a48);
        if (listen.on.load() && !a48.empty()) { a8.clear(); audio8.process(a48.data(), a48.size(), a8); listen.play(a8.data(), a8.size()); }
        if (!a48.empty()) {
            emph.process(a48.data(), a48.size());
            for (float v : a48) peakNow = std::max(peakNow, std::fabs(v));
            for (auto& a : afsk) a.process(a48.data(), a48.size());
        }
        for (int i = 0; i < 2; i++) {
            f9[i].clear();
            lp9600[i].process(disc.data(), disc.size(), f9[i]);
            if (!f9[i].empty()) fsk[i].process(f9[i].data(), f9[i].size());
        }
        fe.commit();
        if ((fixBits || vote) && !cands.empty()) repairCands();
        while (fe.n96 >= nextReport) {
            nextReport += (int64_t)(0.25 * kMidRate);
            publish();
        }
    }
};

PacketReceiver::PacketReceiver() : p_(std::make_unique<Impl>()) {}
PacketReceiver::~PacketReceiver() = default;

void PacketReceiver::configure(double inputRateHz) {
    std::lock_guard<std::mutex> lk(p_->procMu);
    p_->configure(inputRateHz);
}
void PacketReceiver::setWideInput(bool on) {
    std::lock_guard<std::mutex> lk(p_->procMu);
    p_->wideInput = on;
    if (p_->fs > 0) p_->configure(p_->fs);
}
void PacketReceiver::setMyCall(const std::string& call) {
    std::lock_guard<std::mutex> lk(p_->procMu);
    if (call == p_->msgs.myCall()) return;
    p_->msgs.setMyCall(call);
    p_->republish();
}
void PacketReceiver::setTableScale(int scale) { p_->capScale = std::max(1, std::min(200, scale)); }   // (#455: up to 200 times)
int PacketReceiver::tableScale() const { return p_->capScale.load(); }
void PacketReceiver::setNarrowChannel(bool on) {
    std::lock_guard<std::mutex> lk(p_->procMu);
    if (p_->narrow == on) return;
    p_->narrow = on;
    if (p_->fs > 0) p_->configure(p_->fs);   // rebuilds the channel filter
}
bool PacketReceiver::narrowChannel() const {
    std::lock_guard<std::mutex> lk(p_->procMu);
    return p_->narrow;
}
void PacketReceiver::setFixBits(int level) {
    std::lock_guard<std::mutex> lk(p_->procMu);
    level = std::max(0, std::min(2, level));
    if (level == p_->fixBits) return;
    p_->fixBits = level;
    if (p_->isReady) p_->applyFixBits();
}
void PacketReceiver::setVote(bool on) {
    std::lock_guard<std::mutex> lk(p_->procMu);
    if (on == p_->vote) return;
    p_->vote = on;
    if (p_->isReady) p_->applyFixBits();
}
bool PacketReceiver::vote() const {
    std::lock_guard<std::mutex> lk(p_->procMu);
    return p_->vote;
}
void PacketReceiver::setEmphasis(int mode) {
    std::lock_guard<std::mutex> lk(p_->procMu);
    mode = std::max(0, std::min(2, mode));
    if (mode == p_->emphasis) return;
    p_->emphasis = mode;
    p_->emph.set(mode);
}
int PacketReceiver::emphasis() const {
    std::lock_guard<std::mutex> lk(p_->procMu);
    return p_->emphasis;
}
void PacketReceiver::setAudioInput(bool on) {
    std::lock_guard<std::mutex> lk(p_->procMu);
    if (on == p_->audioIn) return;
    p_->audioIn = on;
    p_->fe.afInput = on;
    if (p_->isReady) p_->resetState();
}
bool PacketReceiver::audioInput() const {
    std::lock_guard<std::mutex> lk(p_->procMu);
    return p_->audioIn;
}
int PacketReceiver::fixBits() const {
    std::lock_guard<std::mutex> lk(p_->procMu);
    return p_->fixBits;
}
void PacketReceiver::setSignalOffset(double hz) {
    std::lock_guard<std::mutex> lk(p_->procMu);
    p_->fe.setOffset(hz);
}
bool PacketReceiver::ready() const {
    std::lock_guard<std::mutex> lk(p_->procMu);
    return p_->isReady;
}
void PacketReceiver::reset() {
    std::lock_guard<std::mutex> lk(p_->procMu);
    if (p_->isReady) p_->resetState();
}
void PacketReceiver::feed(const cf32* x, size_t n) {
    std::lock_guard<std::mutex> lk(p_->procMu);
    p_->feed(x, n);
}
bool PacketReceiver::telemetry(PacketTelemetry& out, uint64_t lastSeq) {
    std::lock_guard<std::mutex> lk(p_->telMu);
    if (p_->pub.seq <= lastSeq) return false;
    out = p_->pub;
    sess::observePacket(out);
    return true;
}
void PacketReceiver::clearResults() {
    std::lock_guard<std::mutex> lk(p_->procMu);
    p_->frames.clear(); p_->stations.clear(); p_->msgs.clear(); p_->telTrends.clear();
    p_->paths.clear();
    p_->republish();
    { std::lock_guard<std::mutex> tl(p_->telMu); p_->pub.digis.clear(); p_->pub.edges.clear(); p_->pub.directFrames = 0; }
}
std::string PacketReceiver::saveResults() const {
    std::lock_guard<std::mutex> lk(p_->procMu);
    return results::pack(p_->lastNow, p_->frames, p_->stations);
}
bool PacketReceiver::loadResults(const std::string& blob) {
    double t0 = 0;
    std::deque<PacketFrameInfo> frames;
    std::unordered_map<std::string, Rec> stations;
    if (!results::unpack(blob, t0, frames, stations)) return false;
    std::lock_guard<std::mutex> lk(p_->procMu);
    p_->frames = std::move(frames); p_->stations = std::move(stations);
    p_->shiftTimes(p_->lastNow - t0);
    p_->republish();
    return true;
}
void PacketReceiver::setListen(bool on) { p_->listen.on = on; }
bool PacketReceiver::listening() const { return p_->listen.on.load(); }
void PacketReceiver::setVolume(float v) { p_->listen.volume = std::max(0.f, std::min(1.f, v)); }
void PacketReceiver::setMuted(bool m) { p_->listen.muted = m; }
void PacketReceiver::setSilent(bool s) { p_->listen.silent = s; }
void PacketReceiver::setListenTap(std::function<void(const float* x, size_t n)> cb) { p_->listen.setTap(std::move(cb)); }
void PacketReceiver::setFrameTap(std::function<void(const ax25::Frame& f, int baud)> cb) {
    std::lock_guard<std::mutex> lk(p_->procMu);
    p_->frameTap = std::move(cb);
}

void PacketReceiver::setLogCallback(std::function<void(const std::string&)> cb) {
    std::lock_guard<std::mutex> lk(p_->procMu);
    p_->log = std::move(cb);
}

ModeTuning packetTuning() {
    ModeTuning t;
    t.stdMode = 26; t.id = "packet"; t.name = "APRS / Packet";
    t.minMhz = 25; t.maxMhz = 1000; t.defMhz = 144.8;
    t.sampleRate = 2000000;
    t.basebandHz = 1750000;
    t.bandwidthMhz = 0.025;
    t.minSampleRate = 240000;                // the front end works from 240 ksps (Airspy HF+, SpyServer, rtl_tcp at a low rate, a sound card)
    t.tuneOffsetHz = 50000;                  // the radio sits 50 kHz above the channel, away from its DC spike (as Inmarsat-C and Aero)
    return t;
}

} // namespace dect2

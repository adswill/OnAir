// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/auracast/auracast_rx.h"
#include "dect2/auracast/auracast_big.h"
#include "dect2/auracast/auracast_crypto.h"
#include "dect2/auracast/auracast_lc3.h"
#include "dect2/ble/ble_proto.h"
#include "dect2/common/bits.h"
#include "dect2/common/mathconst.h"
#include <algorithm>
#include <array>
#include <map>
#include <cmath>
#include <cstring>
#include <deque>
#include <functional>
#include <mutex>

namespace dect2 {

namespace {
using dect2::math::kPi;
constexpr double kOut = 4e6;
constexpr int kSps = 4, kMean = 160, kBlock = 1024;
constexpr int kMaxBytes = ble::kMaxPdu + 3;
constexpr int kNeed = (kMaxBytes * 8 + 2) * kSps + 8;
constexpr int kHist = 40 * kSps + 16;
constexpr int kSps2 = 2;                         // LE 2M: 2 Msym/s in a 4 Msps channel
constexpr int kStartOff2 = 95;                   // the same for the 2M PHY (16 + 31 bits at 2 samples, plus half a bit)
constexpr int kStartOff = 158;                   // preamble start to the sample read for the last access address bit (8 + 31 bits at kSps, plus half a bit)
constexpr int kLostEvents = 150;                 // BIG events without a good PDU before the timing lock is dropped

struct SyncAddr { uint32_t aa, crc; int bc; };   // bc: index into the broadcast table (-1 for the advertising address)

float fastAtan2(float y, float x) { return std::atan2(y, x); }
}

struct AuracastReceiver::Impl {
    mutable std::mutex mu;
    double rate = 0, centerHz = 0, offset = 0;
    std::vector<AuracastBroadcast> table;
    std::vector<SyncAddr> aas;
    uint64_t good = 0;
    uint64_t telSeq = 0; double telAt = -1; size_t logged = 0;     // telemetry(): the number of the last one built, when, and the broadcasts already logged
    std::function<void(const std::string&)> logCb;
    double sec = 0;
    int64_t nIn = 0;
    int L = 1, L2 = 1;
    std::vector<float> taps, taps2;
    uint64_t mask2 = 0;                  // channels the 2M path is wanted on (the channel maps of the 2M BIGs heard)

    struct Chan {
        int idx = 0; double offHz = 0;
        int sps = kSps, L = 1; const std::vector<float>* taps = nullptr; bool detect = true;
        std::complex<double> lo{1, 0}, step{1, 0}; int loCount = 0;
        std::vector<float> hr, hi;
        int64_t outK = 0;
        std::complex<float> prevY{0, 0};
        float box[kSps] = {}; int boxPos = 0; float boxSum = 0;
        std::vector<float> meanBuf; int meanPos = 0; double meanSum = 0;
        uint32_t reg[kSps] = {};
        std::vector<float> fb, pb; int64_t base = 0, g = -1, skipUntil = 0, doneUntil = 0;
        struct Cand { int64_t at; int aa; };
        std::deque<Cand> cands;
    };
    std::vector<Chan> chans, chans2;     // chans: LE 1M path (4 samples per symbol), chans2: LE 2M path (2 samples per symbol), BIS channels only

    // ---- BIG following
    struct Slot { double t; int bis, se, ch; uint64_t counter; };
    struct BisState { auracast::IsoalReassembler iso; };
    struct Big {
        int bc = -1; auracast::BigInfo bi;
        bool locked = false, built = false, gotAny = false, gotTiming = false;
        double a0 = 0, period = 0, nominal = 0; uint64_t eRef = 0, ev = 0;
        std::vector<Slot> slots; size_t pos = 0; int missRun = 0;
        std::vector<BisState> bis;
        bool haveKey = false; uint8_t gsk[16] = {};
        // BIG Control PDUs: the last CSSN acted on, and the changes waiting for their instant (16-bit, compared with the event counter)
        int cssn = -1; bool dead = false;
        bool pendMap = false; uint64_t newMap = 0; uint16_t mapInstant = 0;
        bool pendTerm = false; uint8_t termReason = 0; uint16_t termInstant = 0;
    };
    std::vector<Big> bigs;
    std::map<uint32_t, std::array<uint8_t, 16>> codes;   // Broadcast Codes the user typed in, by broadcast ID
    std::vector<AuracastSdu> sdus;
    // LC3 sound, one stream per (broadcast, BIS)
    struct AudioStream { auracast::Lc3Stream dec; bool tried = false; bool haveLast = false; uint64_t last = 0; std::vector<float> pcm; int rate = 0, channels = 0; std::string why; };
    std::map<std::pair<int, int>, AudioStream> streams;
    // The BASE settings of BIS number bis, or false (not LC3 / no BASE yet)
    static bool lc3ConfigOf(const AuracastBroadcast& tb, int bis, auracast::Lc3Config& c) {
        if (!tb.hasBase) return false;
        for (const auto& sg : tb.base.subgroups)
            for (size_t k = 0; k < sg.bisIndex.size(); k++) {
                if (sg.bisIndex[k] != bis) continue;
                if (sg.codingFormat != 0x06) return false;
                const uint32_t alloc = k < sg.bisChanAlloc.size() && sg.bisChanAlloc[k] ? sg.bisChanAlloc[k] : sg.chanAlloc;
                c.samplingHz = sg.samplingHz; c.frameMs = sg.frameMs; c.octets = sg.octets; c.framesPerSdu = std::max(1, sg.framesPerSdu);
                c.channels = std::max(1, (int)dect2::bits::popcount((uint64_t)alloc));
                return true;
            }
        return false;
    }
    void audioSdu(int bc, int bis, uint64_t index, const std::vector<uint8_t>& data) {
        AuracastBroadcast& tb = table[(size_t)bc];
        auracast::Lc3Config cfg;
        if (!lc3ConfigOf(tb, bis, cfg)) return;
        AudioStream& st = streams[{bc, bis}];
        if (!st.tried || (st.dec.configured() && !(st.dec.config() == cfg))) {
            st.tried = true; std::string why;
            if (st.dec.configure(cfg, why)) { st.rate = cfg.samplingHz; st.channels = cfg.channels; st.why.clear(); }
            else st.why = why;
            st.haveLast = false;
        }
        if (!st.dec.configured()) return;
        const int lost = st.haveLast && index > st.last + 1 ? (int)std::min<uint64_t>(index - st.last - 1, 16) : 0;
        st.haveLast = true; st.last = index;
        const size_t before = st.pcm.size();
        if (!st.dec.decodeSdu(data.data(), data.size(), lost, st.pcm)) return;
        const uint64_t frames = (st.pcm.size() - before) / ((size_t)st.dec.samplesPerFrame() * (size_t)cfg.channels);
        tb.audioFrames += frames; tb.audioConcealed = st.dec.concealed();
        if (!tb.audioReceived) { tb.audioReceived = true; refreshStatus(tb); }
        const size_t cap = (size_t)st.rate * 10 * (size_t)cfg.channels;
        if (st.pcm.size() > cap) st.pcm.erase(st.pcm.begin(), st.pcm.begin() + (ptrdiff_t)(st.pcm.size() - cap));
    }
    int64_t holdFrom = INT64_MAX;

    Impl() { aas.push_back({ble::kAdvAccess, ble::kAdvCrcInit, -1}); }

    void init() {
        chans.clear(); chans2.clear();
        if (rate < 7.9e6) { L = 1; return; }
        L = std::max(15, (int)std::ceil(6.5 * rate / 1e6)) | 1;
        L2 = std::max(15, (int)std::ceil(3.5 * rate / 1e6)) | 1;
        makeTaps(taps, L, 650e3);
        makeTaps(taps2, L2, 1150e3);
        for (int ch = 0; ch < 40; ch++) {
            const double off = ble::channelMhz(ch) * 1e6 - offset - centerHz;
            if (std::fabs(off) > rate / 2 - 0.75e6) continue;
            Chan c;
            c.idx = ch; c.offHz = off; c.L = L; c.taps = &taps;
            c.step = std::polar(1.0, -2 * kPi * off / rate);
            c.hr.assign((size_t)(L + kBlock), 0.f); c.hi = c.hr;
            c.meanBuf.assign(kMean, 0.f);
            chans.push_back(std::move(c));
        }
        nIn = 0;
        bigs.clear(); holdFrom = INT64_MAX;
        for (auto& b : table) b.bigLocked = false;
    }

    void makeTaps(std::vector<float>& t, int n, double cutoffHz) {
        t.assign((size_t)n, 0.f);
        const double fc = cutoffHz / rate;
        double sum = 0;
        for (int i = 0; i < n; i++) {
            const double m = i - (n - 1) / 2.0;
            const double s = m == 0 ? 2 * fc : std::sin(2 * kPi * fc * m) / (kPi * m);
            const double w = 0.54 - 0.46 * std::cos(2 * kPi * i / (n - 1));
            t[(size_t)i] = (float)(s * w); sum += s * w;
        }
        for (float& v : t) v = (float)(v / sum);
        std::reverse(t.begin(), t.end());
    }

    // The 2M path: one channel per BIS channel of a 2M BIG, started at the current position of the 1M channel so that both share one sample index
    void sync2() {
        for (int ch = 0; ch < 40; ch++) {
            if (!(mask2 >> ch & 1)) continue;
            bool have = false;
            for (const Chan& c : chans2) if (c.idx == ch) have = true;
            if (have) continue;
            const Chan* src = nullptr;
            for (const Chan& c : chans) if (c.idx == ch) src = &c;
            if (!src || std::fabs(src->offHz) > rate / 2 - 1.3e6) continue;
            Chan c;
            c.idx = ch; c.offHz = src->offHz; c.sps = kSps2; c.L = L2; c.taps = &taps2; c.detect = false;
            c.step = src->step; c.lo = src->lo;
            c.hr.assign((size_t)(L2 + kBlock), 0.f); c.hi = c.hr;
            c.outK = src->outK; c.g = src->g; c.base = src->base + (int64_t)src->fb.size();
            c.skipUntil = c.doneUntil = c.g;
            chans2.push_back(std::move(c));
        }
    }

    void feedBlock(const cf32* x, int k) {
        const int64_t end = nIn + k;
        if (mask2) sync2();
        for (Chan& c : chans) feedChan(c, x, k, end);
        for (Chan& c : chans2) feedChan(c, x, k, end);
        nIn = end;
        sec = rate > 0 ? nIn / rate : 0;
        if (!bigs.empty()) runBigs();
    }

    void feedChan(Chan& c, const cf32* x, int k, int64_t end) {
        const double step = rate / kOut;
        const int L = c.L; const std::vector<float>& taps = *c.taps;
        {
            float* rr = c.hr.data() + L; float* ri = c.hi.data() + L;
            std::complex<double> lo = c.lo;
            for (int j = 0; j < k; j++) {
                const std::complex<float> w((float)lo.real(), (float)lo.imag());
                const float re = x[j].real(), im = x[j].imag();
                rr[j] = re * w.real() - im * w.imag();
                ri[j] = re * w.imag() + im * w.real();
                lo *= c.step;
            }
            if (++c.loCount >= 8) { lo /= std::abs(lo); c.loCount = 0; }
            c.lo = lo;
            std::vector<std::complex<float>> yo;
            for (;;) {
                const int64_t f = (int64_t)std::floor(c.outK * step + 0.5);
                if (f >= end) break;
                const float* a = c.hr.data() + (f - nIn + 1);
                const float* b = c.hi.data() + (f - nIn + 1);
                float sr = 0, si = 0;
                for (int i = 0; i < L; i++) { sr += taps[(size_t)i] * a[i]; si += taps[(size_t)i] * b[i]; }
                yo.emplace_back(sr, si);
                c.outK++;
            }
            demod(c, yo);
            std::memmove(c.hr.data(), c.hr.data() + k, sizeof(float) * (size_t)L);
            std::memmove(c.hi.data(), c.hi.data() + k, sizeof(float) * (size_t)L);
            process(c);
        }
    }

    void demod(Chan& c, const std::vector<std::complex<float>>& y) {
        const float kf = (float)(kOut / (2 * kPi));
        for (const std::complex<float>& v : y) {
            const std::complex<float> z = v * std::conj(c.prevY);
            c.prevY = v;
            const float fHz = fastAtan2(z.imag(), z.real()) * kf;
            c.pb.push_back(std::norm(v));
            c.boxSum += fHz - c.box[c.boxPos]; c.box[c.boxPos] = fHz; c.boxPos = (c.boxPos + 1) & (c.sps - 1);
            const float sm = c.boxSum / (float)c.sps;
            if (!c.detect) { c.fb.push_back(sm); ++c.g; continue; }
            c.meanSum += sm - c.meanBuf[(size_t)c.meanPos]; c.meanBuf[(size_t)c.meanPos] = sm; if (++c.meanPos == kMean) c.meanPos = 0;
            c.fb.push_back(sm);
            const int64_t gg = ++c.g;
            const int ph = (int)(gg & (kSps - 1));
            const uint32_t bit = sm > (float)(c.meanSum / kMean) ? 1u : 0u;
            c.reg[ph] = (c.reg[ph] >> 1) | (bit << 31);
            if (gg >= c.skipUntil && gg > kMean)
                for (size_t a = 0; a < aas.size(); a++)
                    if (dect2::bits::popcount(c.reg[ph] ^ aas[a].aa) <= 1) { c.cands.push_back({gg, (int)a}); c.skipUntil = gg + kSps; break; }
        }
    }

    void process(Chan& c) {
        const int64_t end = c.base + (int64_t)c.fb.size();
        while (!c.cands.empty() && c.cands.front().at + kNeed < end) {
            const Chan::Cand cd = c.cands.front();
            c.cands.pop_front();
            if (cd.at < c.doneUntil) continue;
            decode(c, cd);
        }
        const int64_t keepFrom = std::min((c.cands.empty() ? end : c.cands.front().at) - kHist, holdFrom);
        if (keepFrom - c.base > 65536) {
            const size_t drop = (size_t)(keepFrom - c.base);
            c.fb.erase(c.fb.begin(), c.fb.begin() + (ptrdiff_t)drop);
            c.pb.erase(c.pb.begin(), c.pb.begin() + (ptrdiff_t)drop);
            c.base += (int64_t)drop;
        }
    }

    void decode(Chan& c, const Chan::Cand& cd) {
        const SyncAddr sa = aas[(size_t)cd.aa];
        auto at = [&](int64_t k) { return c.fb[(size_t)(k - c.base)]; };
        int64_t best = -1; double bestEye = -1e30, m1b = 0, m0b = 0;
        for (int d = -1; d < kSps; d++) {
            const int64_t p = cd.at + d;
            if (p - 31 * kSps < c.base) continue;
            double m1 = 0, m0 = 0; int n1 = 0, n0 = 0;
            for (int k = 0; k < 32; k++) {
                const float v = at(p - (31 - k) * kSps);
                if (sa.aa >> k & 1) { m1 += v; n1++; } else { m0 += v; n0++; }
            }
            if (!n1 || !n0) return;
            m1 /= n1; m0 /= n0;
            if (m1 - m0 > bestEye) { bestEye = m1 - m0; best = p; m1b = m1; m0b = m0; }
        }
        if (best < 0 || bestEye < 2 * 60e3) return;
        const double thr = (m1b + m0b) / 2;
        auto byteAt = [&](int i) {   // data byte i after the access address
            int v = 0;
            for (int b = 0; b < 8; b++) if (at(best + (int64_t)(i * 8 + b + 1) * kSps) > thr) v |= 1 << b;
            return v;
        };
        if (best + (int64_t)(2 * 8 + 1) * kSps >= c.base + (int64_t)c.fb.size()) return;
        uint8_t hdr[2] = {(uint8_t)byteAt(0), (uint8_t)byteAt(1)};
        ble::whiten(hdr, 2, c.idx);
        if ((hdr[0] & 0x0F) != 7) return;
        const int total = 2 + hdr[1] + 3;
        if (best + (int64_t)(total * 8 + 1) * kSps >= c.base + (int64_t)c.fb.size()) return;
        std::vector<uint8_t> pdu((size_t)total);
        for (int i = 0; i < total; i++) pdu[(size_t)i] = (uint8_t)byteAt(i);
        ble::whiten(pdu.data(), pdu.size(), c.idx);
        const uint32_t crc = (uint32_t)pdu[(size_t)total - 3] | (uint32_t)pdu[(size_t)total - 2] << 8 | (uint32_t)pdu[(size_t)total - 1] << 16;
        if (ble::crc24(pdu.data(), (size_t)total - 3, sa.crc) != crc) return;
        c.doneUntil = best + (int64_t)total * 8 * kSps;
        double pw = 0; int cnt = 0;
        for (int64_t k = best - 31 * kSps; k < best + (int64_t)total * 8 * kSps && k < c.base + (int64_t)c.pb.size(); k++) { pw += c.pb[(size_t)(k - c.base)]; cnt++; }
        const float rssi = cnt ? (float)(10 * std::log10(pw / cnt + 1e-20)) : -200.f;
        auracast::ExtPdu e;
        if (!auracast::parseExt(pdu.data(), (size_t)total - 3, e)) return;
        std::lock_guard<std::mutex> lk(mu);
        good++;
        handle(c, sa, e, rssi, best - kStartOff);
    }

    void handle(Chan& c, const SyncAddr& sa, const auracast::ExtPdu& e, float rssi, int64_t pktStart) {
        int bc = sa.bc;
        auracast::Announce an;
        auracast::parseAnnounce(e.data, an);
        auracast::parseAcad(e.acad, an);
        if (sa.bc < 0) {
            if (!e.hasAdvA || !(an.hasId || an.hasPublic)) return;   // not an Auracast announcement
            bc = -1;
            for (size_t i = 0; i < table.size(); i++) if (!memcmp(table[i].advA, e.advA, 6) && table[i].sid == e.sid) bc = (int)i;
            if (bc < 0) {
                AuracastBroadcast b;
                memcpy(b.advA, e.advA, 6); b.sid = e.sid; b.address = ble::addrText(e.advA); b.firstSec = sec;
                table.push_back(b); bc = (int)table.size() - 1;
            }
        }
        if (bc < 0) return;
        AuracastBroadcast& b = table[(size_t)bc];
        b.lastSec = sec;
        if (sa.bc < 0) {
            b.announcements++; b.rssiDbfs = rssi; b.channel = c.idx;
            if (an.hasId) { b.hasId = true; b.broadcastId = an.broadcastId; }
            if (!an.name.empty()) b.name = an.name;
            if (an.hasPublic) { b.hasPublic = true; b.encrypted = an.encrypted; b.standardQuality = an.standardQuality; b.highQuality = an.highQuality; if (!an.metaProgram.empty()) b.programInfo = an.metaProgram; if (!an.metaLanguage.empty()) b.language = an.metaLanguage; }
            if (e.hasSync) {
                b.hasSync = true; b.sync = e.sync;
                bool known = false;
                for (auto& a : aas) if (a.aa == e.sync.aa) known = true;
                if (!known) aas.push_back({e.sync.aa, e.sync.crcInit, bc});
            }
        } else {
            b.periodics++;
            if (an.hasBase) {
                b.hasBase = true; b.base = an.base; b.numBis = an.base.numBis(); b.presentationDelayUs = an.base.presentationDelayUs;
                if (!an.base.subgroups.empty()) {
                    const auracast::BaseSubgroup& s = an.base.subgroups[0];
                    b.codingFormat = s.codingFormat; b.samplingHz = s.samplingHz; b.frameMs = s.frameMs; b.octets = s.octets;
                    if (!s.programInfo.empty()) b.programInfo = s.programInfo;
                    if (!s.language.empty()) b.language = s.language;
                }
            }
            if (an.hasBig) {
                b.hasBig = true; b.bigEncrypted = an.bigEncrypted; b.bigInfo = an.bigInfo;
                auracast::BigInfo bi;
                if (auracast::parseBigInfo(an.bigInfo.data(), an.bigInfo.size(), bi)) { b.bigPhy = bi.phy; if (bi.phy == 1) mask2 |= bi.chMap & ((1ull << 37) - 1); seedBig(bc, bi, pktStart); }
            }
        }
        refreshStatus(b);
    }

    static void refreshStatus(AuracastBroadcast& b) {
        const bool enc = b.encrypted || b.bigEncrypted;
        if (enc && !b.keyKnown) b.audioStatus = "audio not received (encrypted broadcast: type its Broadcast Code to listen, metadata only until then)";
        else if (enc && b.bisMicFailures > 0 && b.bisSdus == 0) b.audioStatus = "audio not received (the Broadcast Code does not fit: check it and type it again)";
        else if (b.bigTerminated) b.audioStatus = "audio stopped (the broadcaster ended this broadcast)";
        else if (b.bigLocked && b.audioReceived) b.audioStatus = "LC3 sound decoded (" + std::to_string(b.samplingHz) + " Hz)";
        else if (b.bigLocked && b.codingFormat != 0xFF && b.codingFormat != 0x06) b.audioStatus = "audio not received (this broadcast does not use LC3)";
        else if (b.bigLocked && !auracast::lc3Available()) b.audioStatus = "audio not received (install liblc3 for sound, see the ? help)";
        else if (b.bigLocked) b.audioStatus = "audio not received (the audio streams are received; waiting for the first sound)";
        else if (b.hasBig && b.bigPhy == 2) b.audioStatus = "audio not received (the audio streams use the long-range radio mode, which is not built in)";
        else if (b.hasBig) b.audioStatus = "audio not received (looking for the broadcast's audio streams)";
        else b.audioStatus = "audio not received (no audio stream information yet)";
    }

    // ---- the BIG follower
    static bool bigValid(const auracast::BigInfo& b) {
        if (b.numBis < 1 || b.numBis > 31 || b.nse < 1 || b.nse > 31 || b.bn < 1 || b.bn > 7 || b.nse % b.bn) return false;
        if (b.irc < 1 || b.irc > b.nse / b.bn || b.pto > 15 || b.maxPdu < 1 || b.isoIntervalUnits < 4 || b.isoIntervalUnits > 3200) return false;
        if (b.subInterval < 400 || b.bisSpacing < 400 || b.phy > 1 || dect2::bits::popcount((uint64_t)(b.chMap & ((1ull << 37) - 1))) < 2) return false;
        const double span = (b.numBis - 1.0) * b.bisSpacing + (b.nse - 1.0) * b.subInterval;
        return span + 400 <= b.isoIntervalUs();
    }

    int64_t headEnd() const { return chans.empty() ? 0 : chans[0].base + (int64_t)chans[0].fb.size(); }

    // A BIGInfo heard in the periodic packet that started at pktStart (output samples): the BIG anchor lies offset .. offset + one unit after it
    void seedBig(int bc, const auracast::BigInfo& bi, int64_t pktStart) {
        if (!bigValid(bi)) return;
        Big* bg = nullptr;
        for (Big& b : bigs) if (b.bc == bc) bg = &b;
        if (!bg) { bigs.emplace_back(); bg = &bigs.back(); bg->bc = bc; }
        if (bg->locked || bg->dead) return;
        const double unit = bi.offsetUnits300 ? 300.0 : 30.0;
        bg->bi = bi;
        bg->nominal = bi.isoIntervalUs() * 4.0; bg->period = bg->nominal;
        bg->a0 = (double)pktStart + (bi.offsetUs() + unit / 2) * 4.0;
        bg->eRef = bi.payloadCount / (uint64_t)bi.bn;
        if (bg->bis.size() != (size_t)bi.numBis) {
            bg->bis.assign((size_t)bi.numBis, BisState());
            const int m = std::max(1, (int)std::llround(bi.isoIntervalUs() / std::max(1, bi.sduInterval)));
            for (BisState& s : bg->bis) s.iso.configure(bi.framed, std::max(1, bi.bn / m));
        }
        if (!bg->built && bg->pos == 0 && bg->ev == 0) {   // first time: the first event not yet over
            const double minT = (double)headEnd() - 8000;
            const double k = std::ceil((minT - bg->a0) / bg->period);
            bg->ev = bg->eRef + (k > 0 ? (uint64_t)k : 0);
        }
    }

    void buildEvent(Big& bg) {
        const auracast::BigInfo& b = bg.bi;
        bg.slots.clear();
        std::vector<int> chs;
        for (int n = 1; n <= b.numBis; n++) {
            if (!auracast::csa2Subevents(auracast::channelIdentifier(auracast::bisAccessAddress(b.seedAa, n)), b.chMap, (uint16_t)(bg.ev & 0xFFFF), b.nse, chs)) continue;
            for (int s = 1; s <= b.nse; s++) {
                const int g = (s - 1) / b.bn, j = (s - 1) % b.bn;
                const uint64_t src = g < b.irc ? bg.ev : bg.ev + (uint64_t)b.pto * (uint64_t)(g - b.irc + 1);
                bg.slots.push_back({((n - 1) * (double)b.bisSpacing + (s - 1) * (double)b.subInterval) * 4.0, n, s, chs[(size_t)(s - 1)], src * (uint64_t)b.bn + (uint64_t)j});
            }
        }
        // the control subevent: one PDU on the BIG Control link (bis 0), BIG_Control_Offset after the anchor (sequential: numBis x spacing, interleaved: NSE x sub interval; the larger of the two is the right one for either)
        const double ctrlOff = std::max(b.numBis * (double)b.bisSpacing, b.nse * (double)b.subInterval);
        if (!b.encrypted && ctrlOff + 400 <= b.isoIntervalUs() &&
            auracast::csa2Subevents(auracast::channelIdentifier(auracast::bisAccessAddress(b.seedAa, 0)), b.chMap, (uint16_t)(bg.ev & 0xFFFF), 1, chs))
            bg.slots.push_back({ctrlOff * 4.0, 0, 1, chs[0], 0});
        std::stable_sort(bg.slots.begin(), bg.slots.end(), [](const Slot& a, const Slot& c) { return a.t < c.t; });
        bg.pos = 0; bg.built = true; bg.gotAny = false; bg.gotTiming = false;
    }

    struct BisRx { int64_t startObs = 0; uint8_t llid = 0, hdr0 = 0; std::vector<uint8_t> data; };
    // Looks for access address aa within +-W samples of pCentre (the sample of its last bit), reads the PDU and checks the CRC
    bool bisScan(Chan& c, uint32_t aa, uint32_t crcInit, int maxLen, int64_t pCentre, int W, BisRx& r) {
        const int sps = c.sps, startOff = sps == kSps ? kStartOff : kStartOff2;
        const double stepP = sps == kSps ? 1.0 : 0.5;   // the 2M path has two samples per symbol: the symbol centre is searched in half samples
        auto at = [&](double x) {
            const int64_t i = (int64_t)std::floor(x); const double f = x - (double)i;
            const float a = c.fb[(size_t)(i - c.base)];
            return f == 0 ? a : (float)(a + (c.fb[(size_t)(i + 1 - c.base)] - a) * f);
        };
        double best = -1, bestEye = 120e3, m1b = 0, m0b = 0;
        for (double p = (double)(pCentre - W); p <= (double)(pCentre + W); p += stepP) {
            double m1 = 0, m0 = 0; int n1 = 0, n0 = 0;
            for (int k = 0; k < 32; k++) { const float v = at(p - (31 - k) * sps); if (aa >> k & 1) { m1 += v; n1++; } else { m0 += v; n0++; } }
            if (!n1 || !n0) return false;
            m1 /= n1; m0 /= n0;
            if (m1 - m0 <= bestEye) continue;
            const double thr = (m1 + m0) / 2;
            int bad = 0;
            for (int k = 0; k < 32; k++) if ((at(p - (31 - k) * sps) > thr) != (bool)(aa >> k & 1)) bad++;
            if (bad > 1) continue;
            bestEye = m1 - m0; best = p; m1b = m1; m0b = m0;
        }
        if (best < 0) return false;
        const double thr = (m1b + m0b) / 2;
        auto byteAt = [&](int i) { int v = 0; for (int b = 0; b < 8; b++) if (at(best + (double)((i * 8 + b + 1) * sps)) > thr) v |= 1 << b; return v; };
        uint8_t hdr[2] = {(uint8_t)byteAt(0), (uint8_t)byteAt(1)};
        ble::whiten(hdr, 2, curCh);
        const int len = hdr[1];
        if (len > maxLen) return false;
        const int total = 2 + len + 3;
        if (best + (double)((total * 8 + 1) * sps) + 1 >= (double)(c.base + (int64_t)c.fb.size())) return false;
        std::vector<uint8_t> pdu((size_t)total);
        for (int i = 0; i < total; i++) pdu[(size_t)i] = (uint8_t)byteAt(i);
        ble::whiten(pdu.data(), pdu.size(), curCh);
        const uint32_t crc = (uint32_t)pdu[(size_t)total - 3] | (uint32_t)pdu[(size_t)total - 2] << 8 | (uint32_t)pdu[(size_t)total - 1] << 16;
        if (ble::crc24(pdu.data(), (size_t)total - 3, crcInit) != crc) return false;
        r.startObs = (int64_t)std::llround(best) - startOff; r.llid = pdu[0] & 3; r.hdr0 = pdu[0];
        r.data.assign(pdu.begin() + 2, pdu.end() - 3);
        return true;
    }
    int curCh = 0;

    double anchorOf(const Big& bg, uint64_t e) const { return bg.a0 + ((double)e - (double)bg.eRef) * bg.period; }

    void runBigs() {
        std::lock_guard<std::mutex> lk(mu);
        holdFrom = INT64_MAX;
        const int64_t end = headEnd();
        for (Big& bg : bigs) {
            AuracastBroadcast& tb = table[(size_t)bg.bc];
            const auracast::BigInfo& b = bg.bi;
            const int maxLen = b.maxPdu + (b.encrypted ? 4 : 0);
            const int sps = b.phy == 1 ? kSps2 : kSps, startOff = b.phy == 1 ? kStartOff2 : kStartOff;
            const int need = ((2 + maxLen + 3) * 8 + 2) * sps + 4;
            const double unit = b.offsetUnits300 ? 300.0 : 30.0;
            if (bg.dead) continue;
            for (int guard = 0; guard < 20000; guard++) {
                if (bg.bis.empty()) break;
                if (!bg.built) { applyControl(bg, tb); if (bg.dead) break; buildEvent(bg); }
                if (bg.pos >= bg.slots.size()) { finishEvent(bg, tb); continue; }
                const Slot& s = bg.slots[bg.pos];
                const double t = anchorOf(bg, bg.ev) + s.t * (bg.period / bg.nominal);
                const int W = bg.locked ? 24 + 24 * std::min(bg.missRun, 8) : (int)(unit * 2) + 40;
                const int64_t pc = (int64_t)std::llround(t) + startOff;
                if (end < pc + W + need) { holdFrom = std::min(holdFrom, (int64_t)t - W - 400); break; }
                bg.pos++;
                Chan* ch = nullptr;
                for (Chan& c : (b.phy == 1 ? chans2 : chans)) if (c.idx == s.ch) ch = &c;
                if (s.bis == 0) {                                     // BIG Control subevent: not counted with the BIS slots; clear (unencrypted) BIGs only
                    if (ch && pc - W - 31 * sps - 1 >= ch->base) { BisRx cr; curCh = s.ch; if (bisScan(*ch, auracast::bisAccessAddress(b.seedAa, 0), (uint32_t)b.baseCrcInit << 8, 10, pc, W, cr) && cr.llid == 3) onControl(bg, tb, cr.hdr0, cr.data); }
                    continue;
                }
                if (!ch) { tb.bisSlotsOutOfWindow++; continue; }
                if (pc - W - 31 * sps - 1 < ch->base) continue;       // the samples are gone
                tb.bisSlotsHeard++;
                BisRx r; curCh = s.ch;
                const uint32_t aa = auracast::bisAccessAddress(b.seedAa, s.bis);
                if (!bisScan(*ch, aa, (uint32_t)b.baseCrcInit << 8 | (uint32_t)s.bis, maxLen, pc, W, r) || r.llid == 3) continue;
                bg.gotAny = true; tb.bisPdus++;
                if (!bg.gotTiming) {                                  // timing from the first PDU of the event
                    bg.gotTiming = true;
                    const double aObs = (double)r.startObs - s.t * (bg.period / bg.nominal);
                    if (!bg.locked) { bg.a0 = aObs; bg.eRef = bg.ev; bg.locked = true; bg.missRun = 0; tb.bigLocked = true; refreshStatus(tb); }
                    else {
                        const double apred = anchorOf(bg, bg.ev), err = aObs - apred;
                        const double n = (double)bg.ev - (double)bg.eRef;
                        if (n > 0) bg.period += 0.2 * err / n;
                        bg.a0 = apred + 0.7 * err; bg.eRef = bg.ev;
                    }
                }
                if (b.encrypted) {
                    if (!bg.haveKey) {                                   // only ever with a Broadcast Code the user typed in
                        auto it = codes.find(tb.broadcastId);
                        if (!tb.hasId || it == codes.end()) continue;
                        auracast::groupSessionKey(it->second.data(), b.gskd, bg.gsk); bg.haveKey = true; tb.keyKnown = true; refreshStatus(tb);
                    }
                    if (!r.data.empty()) {                               // padding PDUs carry no payload and no MIC
                        std::vector<uint8_t> plain;
                        if (!auracast::bisDecrypt(bg.gsk, b.giv, auracast::bisAccessAddress(b.seedAa, s.bis), s.counter, (uint8_t)r.llid, r.data.data(), r.data.size(), plain)) { if (tb.bisMicFailures++ == 0) refreshStatus(tb); continue; }
                        r.data.swap(plain);
                    }
                }
                BisState& bs = bg.bis[(size_t)s.bis - 1];
                if (!bs.iso.started()) bs.iso.start(bg.ev * (uint64_t)b.bn);
                bs.iso.push(s.counter, r.llid, r.data.data(), r.data.size());
            }
        }
    }

    // A BIG Control PDU (header octet, payload): BIG_CHANNEL_MAP_IND (opcode 0: map, instant) or BIG_TERMINATE_IND (opcode 1: reason, instant).
    // Each PDU is sent in several events with the same CSSN: only a changed CSSN is acted on. An instant that has already passed is ignored.
    void onControl(Big& bg, AuracastBroadcast& tb, uint8_t hdr0, const std::vector<uint8_t>& d) {
        if (d.empty()) return;
        tb.controlPdus++;
        const int cssn = hdr0 >> 2 & 7;
        if (cssn == bg.cssn) return;
        const uint16_t ev16 = (uint16_t)(bg.ev & 0xFFFF);
        if (d[0] == 0 && d.size() >= 8) {
            uint64_t m = 0;
            for (int i = 0; i < 5; i++) m |= (uint64_t)d[(size_t)i + 1] << (8 * i);
            m &= (1ull << 37) - 1;
            const uint16_t inst = (uint16_t)(d[6] | d[7] << 8);
            bg.cssn = cssn;
            if (dect2::bits::popcount(m) < 2 || (int16_t)(ev16 - inst) >= 0) return;
            bg.pendMap = true; bg.newMap = m; bg.mapInstant = inst;
            if (bg.bi.phy == 1) mask2 |= m;
        } else if (d[0] == 1 && d.size() >= 4) {
            const uint16_t inst = (uint16_t)(d[2] | d[3] << 8);
            bg.cssn = cssn;
            if ((int16_t)(ev16 - inst) >= 0) return;
            bg.pendTerm = true; bg.termReason = d[1]; bg.termInstant = inst;
        }
    }
    // Start of an event: the changes whose instant is this event (or has passed) take effect
    void applyControl(Big& bg, AuracastBroadcast& tb) {
        const uint16_t ev16 = (uint16_t)(bg.ev & 0xFFFF);
        if (bg.pendTerm && (int16_t)(ev16 - bg.termInstant) >= 0) {
            bg.pendTerm = bg.pendMap = false; bg.dead = true; bg.locked = false;
            tb.bigTerminated = true; tb.bigTerminateReason = bg.termReason; tb.bigLocked = false; refreshStatus(tb);
            return;
        }
        if (bg.pendMap && (int16_t)(ev16 - bg.mapInstant) >= 0) { bg.bi.chMap = bg.newMap; bg.pendMap = false; tb.chMapUpdates++; }
    }

    void finishEvent(Big& bg, AuracastBroadcast& tb) {
        const auracast::BigInfo& b = bg.bi;
        bg.missRun = bg.gotAny ? 0 : bg.missRun + 1;
        if (bg.locked && bg.missRun > kLostEvents) { bg.locked = false; tb.bigLocked = false; refreshStatus(tb); }
        for (size_t i = 0; i < bg.bis.size(); i++) {
            std::vector<auracast::IsoSdu> out;
            if (!bg.bis[i].iso.started()) continue;
            tb.bisLostSdus += (uint64_t)bg.bis[i].iso.finalize((bg.ev + 1) * (uint64_t)b.bn, out);
            for (auracast::IsoSdu& u : out) {
                AuracastSdu x; x.broadcast = bg.bc; x.bis = (int)i + 1; x.index = u.index; x.counter = u.counter; x.timeOffsetUs = u.timeOffsetUs;
                x.timeSec = sec; x.data = std::move(u.data);
                audioSdu(bg.bc, x.bis, u.index, x.data);
                sdus.push_back(std::move(x)); tb.bisSdus++;
            }
        }
        if (sdus.size() > 8192) sdus.erase(sdus.begin(), sdus.begin() + (ptrdiff_t)(sdus.size() - 8192));
        bg.ev++; bg.built = false;
    }
};

AuracastReceiver::AuracastReceiver() : p_(std::make_unique<Impl>()) {}
AuracastReceiver::~AuracastReceiver() = default;
void AuracastReceiver::configure(double r, double c) { std::lock_guard<std::mutex> lk(p_->mu); p_->rate = r; p_->centerHz = c; p_->init(); }
void AuracastReceiver::setSignalOffset(double hz) { std::lock_guard<std::mutex> lk(p_->mu); p_->offset = hz; p_->init(); }
void AuracastReceiver::reset() {
    std::lock_guard<std::mutex> lk(p_->mu);
    p_->aas.resize(1);
    for (auto& b : p_->table) if (b.hasSync) p_->aas.push_back({b.sync.aa, b.sync.crcInit, (int)(&b - p_->table.data())});
    p_->init();
}
bool AuracastReceiver::setBroadcastCode(uint32_t id, const std::string& code) {
    std::lock_guard<std::mutex> lk(p_->mu);
    std::array<uint8_t, 16> k;
    if (!auracast::broadcastCodeOctets(code, k.data())) return false;
    if (code.empty()) p_->codes.erase(id); else p_->codes[id] = k;
    for (auto& g : p_->bigs) {
        AuracastBroadcast& t = p_->table[(size_t)g.bc];
        if (t.hasId && t.broadcastId == id) { g.haveKey = false; t.keyKnown = false; p_->refreshStatus(t); }
    }
    return true;
}
void AuracastReceiver::clearResults() { std::lock_guard<std::mutex> lk(p_->mu); p_->table.clear(); p_->bigs.clear(); p_->sdus.clear(); p_->streams.clear(); p_->aas.resize(1); p_->good = 0; }
bool AuracastReceiver::takeAudio(int bc, int bis, std::vector<float>& out, int& rateHz) {
    std::lock_guard<std::mutex> lk(p_->mu);
    auto it = p_->streams.find({bc, bis});
    if (it == p_->streams.end() || it->second.pcm.empty()) return false;
    out.insert(out.end(), it->second.pcm.begin(), it->second.pcm.end()); it->second.pcm.clear(); rateHz = it->second.rate;
    return true;
}
int AuracastReceiver::audioChannels(int bc, int bis) const {
    std::lock_guard<std::mutex> lk(p_->mu);
    auto it = p_->streams.find({bc, bis});
    return it == p_->streams.end() || !it->second.dec.configured() ? 0 : it->second.channels;
}
std::vector<AuracastSdu> AuracastReceiver::takeSdus() { std::lock_guard<std::mutex> lk(p_->mu); std::vector<AuracastSdu> v; v.swap(p_->sdus); return v; }
void AuracastReceiver::feed(const cf32* x, size_t n) {
    if (p_->chans.empty()) return;
    while (n > 0) { const int k = (int)std::min<size_t>(n, kBlock); p_->feedBlock(x, k); x += k; n -= (size_t)k; }
}
std::vector<AuracastBroadcast> AuracastReceiver::broadcasts() const { std::lock_guard<std::mutex> lk(p_->mu); return p_->table; }
uint64_t AuracastReceiver::packetsGood() const { std::lock_guard<std::mutex> lk(p_->mu); return p_->good; }
int AuracastReceiver::channelsInWindow() const { return (int)p_->chans.size(); }
bool AuracastReceiver::ready() const { std::lock_guard<std::mutex> lk(p_->mu); return !p_->chans.empty(); }
void AuracastReceiver::setLogCallback(std::function<void(const std::string&)> cb) { std::lock_guard<std::mutex> lk(p_->mu); p_->logCb = std::move(cb); }
bool AuracastReceiver::telemetry(AuracastTelemetry& out, uint64_t lastSeq) {
    std::vector<std::string> lines; std::function<void(const std::string&)> cb;
    {
        std::lock_guard<std::mutex> lk(p_->mu);
        if (p_->telAt < 0 || p_->sec - p_->telAt >= 0.25) { p_->telSeq++; p_->telAt = p_->sec; }
        if (p_->telSeq == lastSeq) return false;
        out = AuracastTelemetry();
        out.seq = p_->telSeq;
        out.broadcasts = p_->table;
        out.state = out.broadcasts.empty() ? 0 : 1;
        out.dataValid = !out.broadcasts.empty();
        out.blocksOk = p_->good;
        out.timeSec = p_->sec; out.inputRate = p_->rate;
        out.channelsListened = (int)p_->chans.size();
        for (const auto& b : out.broadcasts) out.levelDb = std::max(out.levelDb, b.rssiDbfs);
        for (; p_->logged < p_->table.size(); p_->logged++) {
            const auto& b = p_->table[p_->logged];
            lines.push_back("Auracast: heard " + (b.name.empty() ? b.address : b.name) + (b.encrypted ? " (encrypted)" : ""));
        }
        if (p_->table.size() < p_->logged) p_->logged = p_->table.size();   // the table was cleared
        cb = p_->logCb;
    }
    if (cb) for (const auto& l : lines) cb(l);
    return true;
}

} // namespace dect2

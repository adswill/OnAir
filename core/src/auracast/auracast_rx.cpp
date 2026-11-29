// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/auracast/auracast_rx.h"
#include "dect2/ble/ble_proto.h"
#include "dect2/common/bits.h"
#include "dect2/common/mathconst.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>
#include <mutex>

namespace dect2 {

namespace {
using dect2::math::kPi;
constexpr double kOut = 4e6;
constexpr int kSps = 4, kMean = 160, kBlock = 1024;
constexpr int kMaxBytes = ble::kMaxPdu + 3;
constexpr int kNeed = (kMaxBytes * 8 + 2) * kSps + 8;
constexpr int kHist = 40 * kSps + 16;

struct SyncAddr { uint32_t aa, crc; int bc; };   // bc: index into the broadcast table (-1 for the advertising address)

float fastAtan2(float y, float x) { return std::atan2(y, x); }
}

struct AuracastReceiver::Impl {
    mutable std::mutex mu;
    double rate = 0, centerHz = 0, offset = 0;
    std::vector<AuracastBroadcast> table;
    std::vector<SyncAddr> aas;
    uint64_t good = 0;
    double sec = 0;
    int64_t nIn = 0;
    int L = 1;
    std::vector<float> taps;

    struct Chan {
        int idx = 0; double offHz = 0;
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
    std::vector<Chan> chans;

    Impl() { aas.push_back({ble::kAdvAccess, ble::kAdvCrcInit, -1}); }

    void init() {
        chans.clear();
        if (rate < 7.9e6) { L = 1; return; }
        const double stepIn = rate / kOut;
        L = std::max(15, (int)std::ceil(6.5 * rate / 1e6)) | 1;
        taps.assign((size_t)L, 0.f);
        const double fc = 650e3 / rate;
        double sum = 0;
        for (int i = 0; i < L; i++) {
            const double m = i - (L - 1) / 2.0;
            const double s = m == 0 ? 2 * fc : std::sin(2 * kPi * fc * m) / (kPi * m);
            const double w = 0.54 - 0.46 * std::cos(2 * kPi * i / (L - 1));
            taps[(size_t)i] = (float)(s * w); sum += s * w;
        }
        for (float& t : taps) t = (float)(t / sum);
        std::reverse(taps.begin(), taps.end());
        (void)stepIn;
        for (int ch = 0; ch < 40; ch++) {
            const double off = ble::channelMhz(ch) * 1e6 - offset - centerHz;
            if (std::fabs(off) > rate / 2 - 0.75e6) continue;
            Chan c;
            c.idx = ch; c.offHz = off;
            c.step = std::polar(1.0, -2 * kPi * off / rate);
            c.hr.assign((size_t)(L + kBlock), 0.f); c.hi = c.hr;
            c.meanBuf.assign(kMean, 0.f);
            chans.push_back(std::move(c));
        }
        nIn = 0;
    }

    void feedBlock(const cf32* x, int k) {
        const double step = rate / kOut;
        const int64_t end = nIn + k;
        for (Chan& c : chans) {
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
        nIn = end;
        sec = rate > 0 ? nIn / rate : 0;
    }

    void demod(Chan& c, const std::vector<std::complex<float>>& y) {
        const float kf = (float)(kOut / (2 * kPi));
        for (const std::complex<float>& v : y) {
            const std::complex<float> z = v * std::conj(c.prevY);
            c.prevY = v;
            const float fHz = fastAtan2(z.imag(), z.real()) * kf;
            c.pb.push_back(std::norm(v));
            c.boxSum += fHz - c.box[c.boxPos]; c.box[c.boxPos] = fHz; c.boxPos = (c.boxPos + 1) & (kSps - 1);
            const float sm = c.boxSum / kSps;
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
        const int64_t keepFrom = (c.cands.empty() ? end : c.cands.front().at) - kHist;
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
        handle(c, sa, e, rssi);
    }

    void handle(Chan& c, const SyncAddr& sa, const auracast::ExtPdu& e, float rssi) {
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
            if (an.hasBig) { b.hasBig = true; b.bigEncrypted = an.bigEncrypted; b.bigInfo = an.bigInfo; }
        }
        b.audioStatus = b.encrypted || b.bigEncrypted ? "audio not received (encrypted broadcast: metadata only)" : "audio not received (following the broadcast's audio streams is not built in)";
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
void AuracastReceiver::clearResults() { std::lock_guard<std::mutex> lk(p_->mu); p_->table.clear(); p_->aas.resize(1); p_->good = 0; }
void AuracastReceiver::feed(const cf32* x, size_t n) {
    if (p_->chans.empty()) return;
    while (n > 0) { const int k = (int)std::min<size_t>(n, kBlock); p_->feedBlock(x, k); x += k; n -= (size_t)k; }
}
std::vector<AuracastBroadcast> AuracastReceiver::broadcasts() const { std::lock_guard<std::mutex> lk(p_->mu); return p_->table; }
uint64_t AuracastReceiver::packetsGood() const { std::lock_guard<std::mutex> lk(p_->mu); return p_->good; }
int AuracastReceiver::channelsInWindow() const { return (int)p_->chans.size(); }

} // namespace dect2

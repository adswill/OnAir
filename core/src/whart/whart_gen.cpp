// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// WirelessHART test signal (see whart_gen.h).
#include "dect2/whart/whart_gen.h"
#include "dect2/common/mathconst.h"
#include "dect2/dsp/gen_util.h"
#include "dect2/source/source.h"
#include "dect2/whart/whart_proto.h"
#include "dect2/zigbee/zigbee_gen.h"
#include "dect2/zigbee/zigbee_proto.h"
#include <algorithm>
#include <cmath>

namespace dect2 {

namespace {
using dect2::math::kPi;
constexpr double kChipRate = 2e6;
inline cf32 oqpsk(const std::vector<uint8_t>& chips, double u) {   // the half-sine O-QPSK baseband at fractional chip time u
    const int n1 = (int)std::floor(u);
    float re = 0, im = 0;
    for (int n = n1 - 1; n <= n1; n++) {
        if (n < 0 || n >= (int)chips.size()) continue;
        const double x = u - n;
        if (x < 0 || x > 2) continue;
        const float a = (chips[(size_t)n] ? 1.f : -1.f) * (float)std::sin(kPi * x / 2);
        if (n & 1) im += a; else re += a;
    }
    return cf32(re, im);
}
}

struct WhartGenerator::Impl {
    WhartGenConfig cfg;
    genutil::NoiseSource noise;
    float sigma = 0;
    struct Item { std::vector<uint8_t> chips; double startSlot = 0, offHz = 0, amp = 0, durSec = 0; };
    std::vector<Item> items;
    double cycleSec = 0;
    int64_t pos = 0;     // samples generated

    explicit Impl(const WhartGenConfig& c) : cfg(c), noise(c.seed) {
        double slot = 0;
        const double lead = std::max(0.0, c.leadSec);
        for (const WhartGenFrame& f : c.frames) {
            Item it;
            it.chips = zigbeeChips(f.psdu, 8);
            if (f.badFcs && it.chips.size() >= 32) {
                const size_t last = it.chips.size() - 32;
                const int bad = (f.psdu.back() >> 4 & 15) ^ 3;
                for (int k = 0; k < 32; k++) it.chips[last + (size_t)k] = (uint8_t)(zigbee::kChipTable[bad] >> (31 - k) & 1);
            }
            it.startSlot = slot;
            it.offHz = zigbee::channelMhz(f.channel) * 1e6 - c.centerHz + c.cfoHz + f.cfoHz;
            it.amp = c.amp * f.ampScale;
            it.durSec = ((double)it.chips.size() + 2) / (kChipRate * (1 + c.clockPpm * 1e-6));
            items.push_back(std::move(it));
            slot += std::max(1, f.slotsPerFrame);
        }
        cycleSec = slot * c.slotSec;
        leadSec_ = lead;
    }
    double leadSec_ = 0;

    void render(cf32* out, size_t n) {
        if (items.empty()) return;
        const double t0 = (double)pos / cfg.rate, t1 = (double)(pos + (int64_t)n) / cfg.rate;
        const double cps = kChipRate * (1 + cfg.clockPpm * 1e-6);
        for (const Item& it : items) {
            const double base = leadSec_ + it.startSlot * cfg.slotSec + cfg.txOffsetSec;
            int64_t k0 = cfg.loop ? (int64_t)std::floor((t0 - base - it.durSec) / cycleSec) : 0;
            int64_t k1 = cfg.loop ? (int64_t)std::floor((t1 - base) / cycleSec) : 0;
            if (k0 < 0) k0 = 0;
            for (int64_t k = k0; k <= k1; k++) {
                const double ts = base + (double)k * cycleSec;
                if (ts + it.durSec < t0 || ts >= t1) continue;
                const int64_t s0 = std::max<int64_t>(pos, (int64_t)std::ceil(ts * cfg.rate));
                const int64_t s1 = std::min<int64_t>(pos + (int64_t)n, (int64_t)std::floor((ts + it.durSec) * cfg.rate) + 1);
                for (int64_t s = s0; s < s1; s++) {
                    const double t = (double)s / cfg.rate - ts;
                    const cf32 v = oqpsk(it.chips, t * cps - 1.0);   // one chip of lead-in
                    const double ph = 2 * kPi * it.offHz * t;
                    out[s - pos] += (float)it.amp * v * cf32((float)std::cos(ph), (float)std::sin(ph));
                }
            }
        }
    }
};

double WhartGenerator::noiseSigma(const WhartGenConfig& c) {
    if (c.snrDb >= 99) return 0;
    const double nb = c.amp * c.amp / std::pow(10.0, c.snrDb / 10);   // noise power in 2 MHz
    return std::sqrt(nb * c.rate / 2e6 / 2);
}

WhartGenerator::WhartGenerator(const WhartGenConfig& c) : p_(std::make_unique<Impl>(c)) { p_->sigma = (float)noiseSigma(c); }
WhartGenerator::~WhartGenerator() = default;

void WhartGenerator::generate(cf32* out, size_t n) {
    Impl& m = *p_;
    for (size_t i = 0; i < n; i++) out[i] = cf32(0.f, 0.f);
    m.render(out, n);
    m.pos += (int64_t)n;
    if (m.sigma > 0) m.noise.add(out, n, m.sigma);
}

int whartHopChannel(uint64_t asn, int offset) { return 11 + (int)((asn * 7 + (uint64_t)offset) % 15); }

std::vector<WhartGenFrame> whartTestSchedule(int firstChannel, int lastChannel) {
    using namespace whart;
    std::vector<WhartGenFrame> v;
    uint64_t asn = 1000;
    const uint64_t euiMgr = 0x001B1E0000000001ull, euiDev1 = 0x001B1E00A0000002ull, euiDev2 = 0x00207B00C0000003ull;
    auto add = [&](DlBuild b, double cfo) {
        int ch = whartHopChannel(asn);
        while (ch < firstChannel || ch > lastChannel) ch = whartHopChannel(++asn);   // stay inside the wanted channels
        b.seq = (uint8_t)asn;
        WhartGenFrame f;
        f.psdu = build(b);
        f.channel = ch;
        f.cfoHz = cfo;
        asn++;
        v.push_back(std::move(f));
    };
    auto advert = [&](uint16_t net, uint16_t src, int jc, uint16_t map, double cfo) {
        // the ASN in the payload and the sequence number agree: the frame is built with the ASN that the schedule gives it
        DlBuild b; b.networkId = net; b.type = Advertise; b.priority = Command; b.networkKey = false; b.destShort = 0xFFFF; b.srcShort = src;
        // find the channel/asn first so the payload carries the right ASN
        int ch = whartHopChannel(asn);
        while (ch < firstChannel || ch > lastChannel) ch = whartHopChannel(++asn);
        b.payload = buildAdvertise(asn, jc, map);
        b.seq = (uint8_t)asn;
        WhartGenFrame f; f.psdu = build(b); f.channel = ch; f.cfoHz = cfo;
        asn++;
        v.push_back(std::move(f));
    };
    // a manager and a gateway advertise (join key: devices that are not yet in the network can listen)
    advert(0x1A62, 0xF980, 0x01, 0x7FFF, 15e3);
    advert(0x1A62, 0xF981, 0x01, 0x7FFF, -20e3);
    // a device joins: command-priority data under the join key, EUI-64 addressed to the manager
    {
        DlBuild b; b.networkId = 0x1A62; b.type = Data; b.priority = Command; b.networkKey = false; b.destShort = 0xF980; b.srcLong = true; b.srcExt = euiDev1;
        NpduBuild n; n.ttl = 32; n.graphId = 0x0101; n.destShort = 0xF980; n.srcLong = true; n.srcExt = euiDev1; n.secured = {0x01, 0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xAA};
        b.payload = buildNpdu(n);
        add(b, 8e3);
    }
    // keep-alives and ACKs between nicknames
    for (int k = 0; k < 2; k++) {
        DlBuild b; b.networkId = 0x1A62; b.type = KeepAlive; b.priority = Normal; b.destShort = 0xF980; b.srcShort = (uint16_t)(0x0010 + k);
        add(b, k ? -30e3 : 25e3);
    }
    {
        DlBuild b; b.networkId = 0x1A62; b.type = Ack; b.priority = Command; b.destShort = 0x0010; b.srcShort = 0xF980; b.payload = {0x00, 0x12, 0x00};
        add(b, -12e3);
    }
    // process data of two devices to the gateway, with a graph route; one relayed through a router; alarm and normal priorities
    const int prio[4] = {ProcessData, Alarm, Normal, ProcessData};
    for (int k = 0; k < 4; k++) {
        DlBuild b; b.networkId = 0x1A62; b.type = Data; b.priority = prio[k]; b.destShort = (uint16_t)(k == 2 ? 0x0011 : 0x0010); b.srcShort = (uint16_t)(k == 2 ? 0xF980 : 0x0012 + k % 2);
        NpduBuild n; n.ttl = 30 - k; n.graphId = 0x0200 + k; n.asnSnippet = (uint16_t)(asn - 3); n.destShort = 0xF981; n.srcShort = (uint16_t)(0x0020 + k % 2);
        if (k == 2) { n.destShort = 0x0020; n.srcShort = 0xF980; n.sourceRoute = true; n.route = {0x0010, 0x0011}; }
        n.secured.assign(14 + 2 * (size_t)k, 0);
        for (size_t i = 0; i < n.secured.size(); i++) n.secured[i] = (uint8_t)(0x9D * i + 17 * k + 5);
        b.payload = buildNpdu(n);
        add(b, k % 2 ? -25e3 : 18e3);
    }
    // 8-byte addresses everywhere, proxy route
    {
        DlBuild b; b.networkId = 0x1A62; b.type = Data; b.priority = Command; b.destLong = true; b.srcLong = true; b.destExt = euiMgr; b.srcExt = euiDev2;
        NpduBuild n; n.ttl = 20; n.graphId = 0x0105; n.destLong = true; n.srcLong = true; n.destExt = euiMgr; n.srcExt = euiDev2; n.proxy = true; n.proxyNick = 0x0013;
        n.secured = {0x01, 0x07, 0xDE, 0xAD, 0xBE, 0xEF, 0x10, 0x20};
        b.payload = buildNpdu(n);
        add(b, 40e3);
    }
    // a second network
    advert(0x2B3C, 0xF980, 0x00, 0x1FFF, -8e3);
    {
        DlBuild b; b.networkId = 0x2B3C; b.type = Data; b.priority = ProcessData; b.destShort = 0x0001; b.srcShort = 0x0002;
        NpduBuild n; n.ttl = 16; n.graphId = 0x0300; n.destShort = 0xF981; n.srcShort = 0x0003; n.secured = {1, 2, 3, 4, 5, 6, 7, 8, 9};
        b.payload = buildNpdu(n);
        add(b, 5e3);
    }
    {
        DlBuild b; b.networkId = 0x1A62; b.type = Disconnect; b.priority = Normal; b.destShort = 0xF980; b.srcShort = 0x0011;
        add(b, -5e3);
    }
    return v;
}

namespace {
class WhartSynth : public ModeSynth {
public:
    WhartSynth(const SynthConfig& s, double rate) : rate_(rate) {
        WhartGenConfig c;
        c.rate = rate;
        c.snrDb = s.snrDb;
        c.cfoHz = s.cfoHz;
        c.frames = whartTestSchedule();
        gen_ = std::make_unique<WhartGenerator>(c);
    }
    double sampleRate() const override { return rate_; }
    void generate(cf32* out, size_t n) override { gen_->generate(out, n); }
private:
    double rate_;
    std::unique_ptr<WhartGenerator> gen_;
};
} // namespace

std::unique_ptr<ModeSynth> makeWhartSynth(const SynthConfig& cfg, double sampleRate) {
    if (sampleRate <= 0) return nullptr;
    return std::make_unique<WhartSynth>(cfg, sampleRate);
}

} // namespace dect2

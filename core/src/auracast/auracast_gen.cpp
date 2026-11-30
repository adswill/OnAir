// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/auracast/auracast_gen.h"
#include "dect2/auracast/auracast_big.h"
#include "dect2/auracast/auracast_isoal.h"
#include "dect2/auracast/auracast_crypto.h"
#include "dect2/ble/ble_proto.h"
#include "dect2/dsp/gen_util.h"
#include "dect2/common/mathconst.h"
#include <algorithm>
#include <cmath>
#include <functional>

namespace dect2 {
namespace auracast {

Base defaultBase() {
    Base b;
    b.presentationDelayUs = 40000;
    BaseSubgroup s;
    s.numBis = 2; s.codingFormat = 0x06; s.samplingHz = 48000; s.frameMs = 10; s.octets = 100; s.framesPerSdu = 1;
    s.programInfo = "Gate 12 announcements"; s.language = "eng"; s.streamingContexts = 0x0004;
    s.bisIndex = {1, 2}; s.bisChanAlloc = {1, 2};
    b.subgroups.push_back(s);
    return b;
}

std::vector<uint8_t> airBits(const std::vector<uint8_t>& pdu, uint32_t aa, uint32_t crcInit, int channel, int phy) {
    std::vector<uint8_t> air = pdu;
    const uint32_t c = ble::crc24(pdu.data(), pdu.size(), crcInit);
    air.push_back((uint8_t)c); air.push_back((uint8_t)(c >> 8)); air.push_back((uint8_t)(c >> 16));
    ble::whiten(air.data(), air.size(), channel);
    std::vector<uint8_t> bits;
    const uint8_t pre = (aa & 1) ? 0x55 : 0xAA;
    for (int r = 0; r < (phy == 1 ? 2 : 1); r++) for (int i = 0; i < 8; i++) bits.push_back(pre >> i & 1);   // the 2M preamble is two octets
    for (int i = 0; i < 32; i++) bits.push_back(aa >> i & 1);
    for (uint8_t v : air) for (int i = 0; i < 8; i++) bits.push_back(v >> i & 1);
    return bits;
}

namespace {
SyncInfo syncOf(const GenConfig& c) {
    SyncInfo s;
    s.offsetUnits = 100; s.us300 = true; s.intervalUnits = (int)std::lround(c.intervalSec / 1.25e-3);
    for (int i = 0; i < 4; i++) s.chMap[i] = 0xFF;
    s.chMap[4] = 0x1F; s.sca = 2; s.aa = c.syncAa; s.crcInit = c.syncCrcInit; s.eventCounter = 7;
    return s;
}
}

std::vector<uint8_t> makeAuxAdv(const GenConfig& c) {
    ExtPdu e;
    e.advMode = 0; e.hasAdvA = true;
    std::copy(c.advA, c.advA + 6, e.advA);
    e.sid = c.sid; e.did = c.did;
    e.hasSync = true; e.sync = syncOf(c);
    e.txPower = 0;
    e.data = adAnnouncement(c.broadcastId, c.publicAnn, c.features, c.name);
    return buildExt(e);
}
namespace {
double clockScale(const GenConfig& c) { return 1.0 / (1.0 + c.clockPpm * 1e-6); }
double anchorSec(const GenConfig& c, uint64_t e) { return c.big.startSec + (double)(e - c.big.firstEvent) * c.big.info.isoIntervalUs() * 1e-6 * clockScale(c); }
std::vector<uint8_t> auxSyncWith(const GenConfig& c, const std::vector<uint8_t>& bigBytes);
// BIG Control PDUs: the channel map in force in event e, the CSSN, and which control PDU (0 none, 1 channel map, 2 terminate) the event carries
bool ctrlUsable(const GenConfig& c) { return c.big.on && !c.big.info.encrypted; }
uint64_t mapInstant(const GenConfig& c) { return c.big.chMapEvent + (uint64_t)c.big.ctrlLead; }
uint64_t termInstant(const GenConfig& c) { return c.big.terminateEvent + (uint64_t)c.big.ctrlLead; }
uint64_t chMapIn(const GenConfig& c, uint64_t e) { return ctrlUsable(c) && c.big.chMapEvent && e >= mapInstant(c) ? c.big.chMapNew : c.big.info.chMap; }
int ctrlOf(const GenConfig& c, uint64_t e) {
    if (!ctrlUsable(c)) return 0;
    if (c.big.chMapEvent && e >= c.big.chMapEvent && e < c.big.chMapEvent + 6) return 1;
    if (c.big.terminateEvent && e >= c.big.terminateEvent && e < c.big.terminateEvent + 6) return 2;
    return 0;
}
int cssnOf(const GenConfig& c, uint64_t e) {
    if (!ctrlUsable(c)) return 0;
    return ((c.big.chMapEvent && e >= c.big.chMapEvent ? 1 : 0) + (c.big.terminateEvent && e >= c.big.terminateEvent ? 1 : 0)) & 7;
}
}

std::vector<uint8_t> testSdu(int bis, uint64_t idx, const GenConfig& c) {
    const int j = c.big.sduJitter;
    const size_t len = (size_t)(c.big.sduLen + (int)((idx * 5 + (uint64_t)bis) % (uint64_t)(j + 1)));
    std::vector<uint8_t> v(len);
    for (size_t i = 0; i < len; i++) v[i] = (uint8_t)(idx * 31 + (uint64_t)bis * 7 + i * 13 + (i >> 3));
    return v;
}

BigInfo bigInfoAt(const GenConfig& c, double tSec) {
    BigInfo b = c.big.info;
    uint64_t e = c.big.firstEvent;
    while (anchorSec(c, e) < tSec + 0.003) e++;
    const double offUs = (anchorSec(c, e) - tSec) * 1e6;
    b.chMap = chMapIn(c, e);
    b.offsetUnits300 = c.big.force300 || offUs >= 491460;
    const double u = b.offsetUnits300 ? 300.0 : 30.0;
    b.offset = (int)std::floor(offUs / u);
    b.payloadCount = e * (uint64_t)b.bn;
    return b;
}

std::vector<uint8_t> makeAuxSync(const GenConfig& c) { return auxSyncWith(c, c.bigInfo); }

namespace {
std::vector<uint8_t> auxSyncWith(const GenConfig& c, const std::vector<uint8_t>& bigBytes) {
    ExtPdu e;
    e.advMode = 0;
    e.txPower = 0;
    std::vector<uint8_t> big = bigBytes;
    if (big.empty()) { big.resize(kBigInfoPlain); for (size_t i = 0; i < big.size(); i++) big[i] = (uint8_t)(i * 7 + 3); }
    e.acad = adStruct(kAdBigInfo, big);
    e.data = adBase(c.base.subgroups.empty() ? defaultBase() : c.base);
    return buildExt(e);
}
}

namespace {
void burst(std::vector<cf32>& out, size_t start, const std::vector<uint8_t>& bits, double rate, double offHz, double ppm, double amp, double symRate = 1e6) {
    using dect2::math::kPi;
    constexpr int kSpan = 6, kRes = 512;
    static const std::vector<double> pulse = [] {
        std::vector<double> t(kSpan * kRes + 2);
        for (size_t j = 0; j < t.size(); j++) t[j] = genutil::gfskPulse((double)j / kRes - kSpan / 2.0, 0.5);
        return t;
    }();
    auto g = [&](double tau) {
        const double x = (tau + kSpan / 2.0) * kRes;
        const size_t j = (size_t)x;
        if (j + 1 >= pulse.size()) return 0.0;
        return pulse[j] + (pulse[j + 1] - pulse[j]) * (x - (double)j);
    };
    const int nb = (int)bits.size();
    const double pad = 3, bps = symRate * (1 + ppm * 1e-6) / rate;
    const size_t ns = (size_t)std::ceil((nb + 2 * pad) / bps);
    double ph = 0;
    for (size_t i = 0; i < ns && start + i < out.size(); i++) {
        const double u = i * bps - pad;
        double f = 0;
        const int k0 = (int)std::floor(u);
        for (int k = k0 - 2; k <= k0 + 2; k++) if (k >= 0 && k < nb) f += (bits[(size_t)k] ? 1.0 : -1.0) * g(u - k - 0.5);
        ph += 2 * kPi * (f * symRate / 4 + offHz) / rate;
        ph = std::remainder(ph, 2 * kPi);
        const double edge = std::min(u + pad, nb + pad - u) / 2;
        const double a = edge >= 1 ? amp : edge <= 0 ? 0.0 : amp * (0.5 - 0.5 * std::cos(kPi * edge));
        out[start + i] += cf32((float)(a * std::cos(ph)), (float)(a * std::sin(ph)));
    }
}
}

namespace {
// Payload number q of BIS n
BisPayload bisPayload(const GenConfig& c, int n, uint64_t q) {
    const BigInfo& b = c.big.info;
    const int m = std::max(1, (int)std::llround(b.isoIntervalUs() / std::max(1, b.sduInterval)));    // SDUs per ISO interval
    std::vector<BisPayload> pl;
    if (!b.framed) {
        const int f = std::max(1, b.bn / m);
        isoalFragment(testSdu(n, q / (uint64_t)f, c), b.maxPdu, f, pl);
        return pl[(size_t)(q % (uint64_t)f)];
    }
    const uint64_t ev = q / (uint64_t)b.bn;
    std::vector<std::vector<uint8_t>> sdus; std::vector<uint32_t> tofs;
    for (int i = 0; i < m; i++) { sdus.push_back(testSdu(n, ev * (uint64_t)m + (uint64_t)i, c)); tofs.push_back((uint32_t)(i * b.sduInterval)); }
    isoalSegment(sdus, tofs, b.maxPdu, b.bn, pl);
    return pl[(size_t)(q % (uint64_t)b.bn)];
}
void bigEvents(std::vector<cf32>& out, const GenConfig& c, const std::function<void(size_t, const std::vector<uint8_t>&, double)>& put) {
    const BigInfo& b = c.big.info;
    std::vector<int> chans;
    const double sc = clockScale(c);
    uint8_t gsk[16] = {};
    if (b.encrypted) { uint8_t code[16]; broadcastCodeOctets(c.big.broadcastCode, code); groupSessionKey(code, b.gskd, gsk); }
    for (uint64_t e = c.big.firstEvent;; e++) {
        const double ta = anchorSec(c, e);
        if (ta > c.seconds - 0.012) break;
        if (ctrlUsable(c) && c.big.terminateEvent && e >= termInstant(c)) break;      // the BIG is terminated at the instant
        const uint64_t map = chMapIn(c, e);
        const int ctrl = ctrlOf(c, e);
        const uint8_t hdrBits = (uint8_t)(cssnOf(c, e) << 2 | (ctrl ? 0x20 : 0));
        for (int n = 1; n <= b.numBis; n++) {
            const uint32_t aa = bisAccessAddress(b.seedAa, n);
            if (!csa2Subevents(channelIdentifier(aa), map, (uint16_t)(e & 0xFFFF), b.nse, chans)) return;
            for (int s = 1; s <= b.nse; s++) {
                if (c.big.dropPct && (uint32_t)((e * 2654435761u + (uint64_t)n * 40503u + (uint64_t)s * 977u) >> 5) % 100u < (uint32_t)c.big.dropPct) continue;
                const int g = (s - 1) / b.bn, j = (s - 1) % b.bn;
                const uint64_t src = g < b.irc ? e : e + (uint64_t)b.pto * (uint64_t)(g - b.irc + 1);
                const BisPayload p = bisPayload(c, n, src * (uint64_t)b.bn + (uint64_t)j);
                const std::vector<uint8_t> body = b.encrypted && !p.data.empty() ? bisEncrypt(gsk, b.giv, aa, src * (uint64_t)b.bn + (uint64_t)j, p.llid, p.data) : p.data;
                std::vector<uint8_t> pdu = {(uint8_t)(p.llid | hdrBits), (uint8_t)body.size()};
                pdu.insert(pdu.end(), body.begin(), body.end());
                const int ch = chans[(size_t)(s - 1)];
                const double t = ta + ((n - 1) * (double)b.bisSpacing + (s - 1) * (double)b.subInterval) * 1e-6 * sc;
                put((size_t)std::llround(t * c.rate), airBits(pdu, aa, (uint32_t)b.baseCrcInit << 8 | (uint32_t)n, ch, b.phy), ble::channelMhz(ch) * 1e6 - c.centerHz + c.cfoHz);
            }
        }
        if (ctrl) {                                                       // the control subevent: one PDU on the control link's channel
            const uint32_t aa = bisAccessAddress(b.seedAa, 0);
            if (!csa2Subevents(channelIdentifier(aa), map, (uint16_t)(e & 0xFFFF), 1, chans)) return;
            std::vector<uint8_t> pl;
            if (ctrl == 1) {
                pl.push_back(0);
                for (int i = 0; i < 5; i++) pl.push_back((uint8_t)(c.big.chMapNew >> (8 * i)));
                pl.push_back((uint8_t)mapInstant(c)); pl.push_back((uint8_t)(mapInstant(c) >> 8));
            } else {
                pl.push_back(1); pl.push_back(c.big.terminateReason);
                pl.push_back((uint8_t)termInstant(c)); pl.push_back((uint8_t)(termInstant(c) >> 8));
            }
            std::vector<uint8_t> pdu = {(uint8_t)(3 | cssnOf(c, e) << 2), (uint8_t)pl.size()};
            pdu.insert(pdu.end(), pl.begin(), pl.end());
            const double t = ta + (std::max(b.numBis * (double)b.bisSpacing, b.nse * (double)b.subInterval)) * 1e-6 * sc;
            put((size_t)std::llround(t * c.rate), airBits(pdu, aa, (uint32_t)b.baseCrcInit << 8, chans[0], b.phy), ble::channelMhz(chans[0]) * 1e6 - c.centerHz + c.cfoHz);
        }
    }
    (void)out;
}
}

std::vector<cf32> makeCapture(const GenConfig& c) {
    std::vector<cf32> out((size_t)std::llround(c.seconds * c.rate), cf32(0, 0));
    const auto advBits = airBits(makeAuxAdv(c), ble::kAdvAccess, ble::kAdvCrcInit, c.advChannel);
    const auto syncBits0 = airBits(makeAuxSync(c), c.syncAa, c.syncCrcInit, c.syncChannel);
    const double offA = ble::channelMhz(c.advChannel) * 1e6 - c.centerHz + c.cfoHz;
    const double offS = ble::channelMhz(c.syncChannel) * 1e6 - c.centerHz + c.cfoHz;
    for (double t = 0.002; t < c.seconds - 0.012; t += c.intervalSec) {
        burst(out, (size_t)(t * c.rate), advBits, c.rate, offA, c.clockPpm, c.amp);
        const auto syncBits = c.big.on ? airBits(auxSyncWith(c, buildBigInfo(bigInfoAt(c, t + 0.006))), c.syncAa, c.syncCrcInit, c.syncChannel) : syncBits0;
        burst(out, (size_t)((t + 0.006) * c.rate), syncBits, c.rate, offS, c.clockPpm, c.amp);
    }
    if (c.big.on)
        bigEvents(out, c, [&](size_t at, const std::vector<uint8_t>& bits, double off) { burst(out, at, bits, c.rate, off, c.clockPpm, c.amp, c.big.info.phy == 1 ? 2e6 : 1e6); });
    if (c.snrDb < 99) {
        const double nb = c.amp * c.amp / std::pow(10.0, c.snrDb / 10);
        genutil::NoiseSource ns(c.seed);
        ns.add(out.data(), out.size(), (float)std::sqrt(nb * c.rate / 1e6 / 2));
    }
    return out;
}

} // namespace auracast
} // namespace dect2

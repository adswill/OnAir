// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/auracast/auracast.h"
#include <cstring>

namespace dect2 {
namespace auracast {

int SyncInfo::usedChannels() const { int n = 0; for (int i = 0; i < 37; i++) n += chMap[i / 8] >> (i % 8) & 1; return n; }

bool parseSyncInfo(const uint8_t* d, size_t n, SyncInfo& o) {
    if (n < 18) return false;
    const int a = d[0] | d[1] << 8;
    o.offsetUnits = a & 0x1FFF; o.us300 = a >> 13 & 1;
    o.intervalUnits = d[2] | d[3] << 8;
    memcpy(o.chMap, d + 4, 5); o.chMap[4] &= 0x1F; o.sca = d[8] >> 5;
    o.aa = (uint32_t)d[9] | (uint32_t)d[10] << 8 | (uint32_t)d[11] << 16 | (uint32_t)d[12] << 24;
    o.crcInit = (uint32_t)d[13] | (uint32_t)d[14] << 8 | (uint32_t)d[15] << 16;
    o.eventCounter = d[16] | d[17] << 8;
    return true;
}
void buildSyncInfo(const SyncInfo& s, std::vector<uint8_t>& out) {
    const int a = (s.offsetUnits & 0x1FFF) | (s.us300 ? 0x2000 : 0);
    out.push_back((uint8_t)a); out.push_back((uint8_t)(a >> 8));
    out.push_back((uint8_t)s.intervalUnits); out.push_back((uint8_t)(s.intervalUnits >> 8));
    for (int i = 0; i < 4; i++) out.push_back(s.chMap[i]);
    out.push_back((uint8_t)((s.chMap[4] & 0x1F) | s.sca << 5));
    for (int i = 0; i < 4; i++) out.push_back((uint8_t)(s.aa >> (8 * i)));
    for (int i = 0; i < 3; i++) out.push_back((uint8_t)(s.crcInit >> (8 * i)));
    out.push_back((uint8_t)s.eventCounter); out.push_back((uint8_t)(s.eventCounter >> 8));
}

bool parseExt(const uint8_t* q, size_t L, ExtPdu& o) {
    o = ExtPdu();
    if (L < 3 || (q[0] & 0x0F) != 7) return false;
    q += 2; L -= 2;                       // payload: the extended header length byte onwards
    if ((size_t)q[-1] != L) return false;
    const int hl = q[0] & 0x3F;
    o.advMode = q[0] >> 6;
    if ((size_t)hl + 1 > L) return false;
    size_t k = 1;
    const size_t end = 1 + (size_t)hl;
    if (hl > 0) {
        const int fl = q[k++];
        auto room = [&](size_t m) { return k + m <= end; };
        if (fl & 0x01) { if (!room(6)) return false; memcpy(o.advA, q + k, 6); o.hasAdvA = true; k += 6; }
        if (fl & 0x02) { if (!room(6)) return false; k += 6; }
        if (fl & 0x04) { if (!room(1)) return false; k += 1; }
        if (fl & 0x08) { if (!room(2)) return false; const int adi = q[k] | q[k + 1] << 8; o.did = adi & 0x0FFF; o.sid = adi >> 12; k += 2; }
        if (fl & 0x10) {
            if (!room(3)) return false;
            o.hasAux = true; o.aux.channel = q[k] & 0x3F; o.aux.us300 = q[k] >> 7 & 1;
            const int v = q[k + 1] | q[k + 2] << 8; o.aux.offsetUnits = v & 0x1FFF; o.aux.phy = v >> 13; k += 3;
        }
        if (fl & 0x20) { if (!room(18)) return false; o.hasSync = parseSyncInfo(q + k, 18, o.sync); k += 18; }
        if (fl & 0x40) { if (!room(1)) return false; o.txPower = (int8_t)q[k]; k += 1; }
        if (k > end) return false;
        o.acad.assign(q + k, q + end);
    }
    o.data.assign(q + end, q + L);
    return true;
}

std::vector<uint8_t> buildExt(const ExtPdu& e) {
    std::vector<uint8_t> h;
    int fl = 0;
    h.push_back(0);
    if (e.hasAdvA) { fl |= 1; h.insert(h.end(), e.advA, e.advA + 6); }
    if (e.sid >= 0) { fl |= 8; const int adi = (e.did & 0xFFF) | e.sid << 12; h.push_back((uint8_t)adi); h.push_back((uint8_t)(adi >> 8)); }
    if (e.hasAux) {
        fl |= 0x10;
        h.push_back((uint8_t)((e.aux.channel & 0x3F) | (e.aux.us300 ? 0x80 : 0)));
        const int v = (e.aux.offsetUnits & 0x1FFF) | e.aux.phy << 13; h.push_back((uint8_t)v); h.push_back((uint8_t)(v >> 8));
    }
    if (e.hasSync) { fl |= 0x20; buildSyncInfo(e.sync, h); }
    if (e.txPower != 127) { fl |= 0x40; h.push_back((uint8_t)(int8_t)e.txPower); }
    h[0] = (uint8_t)fl;
    h.insert(h.end(), e.acad.begin(), e.acad.end());
    std::vector<uint8_t> p;
    p.push_back((uint8_t)((h.size() & 0x3F) | e.advMode << 6));
    p.insert(p.end(), h.begin(), h.end());
    p.insert(p.end(), e.data.begin(), e.data.end());
    std::vector<uint8_t> pdu = {7, (uint8_t)p.size()};
    pdu.insert(pdu.end(), p.begin(), p.end());
    return pdu;
}

int samplingHzOf(int i) {
    static const int hz[] = {0, 8000, 11025, 16000, 22050, 24000, 32000, 44100, 48000, 88200, 96000, 176400, 192000, 384000};
    return i >= 1 && i <= 13 ? hz[i] : 0;
}
const char* samplingName(int i) {
    static const char* const n[] = {"?", "8 kHz", "11.025 kHz", "16 kHz", "22.05 kHz", "24 kHz", "32 kHz", "44.1 kHz", "48 kHz", "88.2 kHz", "96 kHz", "176.4 kHz", "192 kHz", "384 kHz"};
    return i >= 1 && i <= 13 ? n[i] : n[0];
}

namespace {
template <class F> void ltv(const uint8_t* d, size_t n, F f) {   // length, type, value
    for (size_t k = 0; k < n;) {
        const size_t l = d[k];
        if (l == 0 || k + 1 + l > n) break;
        f((int)d[k + 1], d + k + 2, l - 1);
        k += 1 + l;
    }
}
std::string text(const uint8_t* v, size_t n) { return std::string((const char*)v, n); }
void codecLtv(BaseSubgroup& s, uint32_t* alloc, int t, const uint8_t* v, size_t n) {
    if (t == 1 && n >= 1) s.samplingHz = samplingHzOf(v[0]);
    else if (t == 2 && n >= 1) s.frameMs = v[0] == 0 ? 7.5 : v[0] == 1 ? 10.0 : 0;
    else if (t == 3 && n >= 4) { const uint32_t a = (uint32_t)v[0] | (uint32_t)v[1] << 8 | (uint32_t)v[2] << 16 | (uint32_t)v[3] << 24; if (alloc) *alloc = a; else { s.chanAlloc = a; s.hasChanAlloc = true; } }
    else if (t == 4 && n >= 2) s.octets = v[0] | v[1] << 8;
    else if (t == 5 && n >= 1) s.framesPerSdu = v[0];
}
void metaLtv(std::string& prog, std::string& lang, int* ctx, int t, const uint8_t* v, size_t n) {
    if (t == 3) prog = text(v, n);
    else if (t == 4 && n >= 3) lang = text(v, 3);
    else if (t == 2 && n >= 2 && ctx) *ctx = v[0] | v[1] << 8;
}
} // namespace

bool parseBase(const uint8_t* d, size_t n, Base& o) {
    o = Base();
    if (n < 4) return false;
    o.presentationDelayUs = d[0] | d[1] << 8 | d[2] << 16;
    const int ns = d[3];
    size_t k = 4;
    for (int g = 0; g < ns; g++) {
        if (k + 7 > n) return false;
        BaseSubgroup s;
        s.numBis = d[k++];
        s.codingFormat = d[k]; s.companyId = d[k + 1] | d[k + 2] << 8; s.vendorCodec = d[k + 3] | d[k + 4] << 8; k += 5;
        size_t cl = d[k++];
        if (k + cl + 1 > n) return false;
        ltv(d + k, cl, [&](int t, const uint8_t* v, size_t m) { codecLtv(s, nullptr, t, v, m); });
        k += cl;
        size_t ml = d[k++];
        if (k + ml > n) return false;
        ltv(d + k, ml, [&](int t, const uint8_t* v, size_t m) { metaLtv(s.programInfo, s.language, &s.streamingContexts, t, v, m); });
        k += ml;
        for (int b = 0; b < s.numBis; b++) {
            if (k + 2 > n) return false;
            s.bisIndex.push_back(d[k++]);
            const size_t bl = d[k++];
            if (k + bl > n) return false;
            uint32_t alloc = 0;
            ltv(d + k, bl, [&](int t, const uint8_t* v, size_t m) { codecLtv(s, &alloc, t, v, m); });
            s.bisChanAlloc.push_back(alloc);
            k += bl;
        }
        o.subgroups.push_back(std::move(s));
    }
    return true;
}

namespace {
void putLtv(std::vector<uint8_t>& o, int t, const std::vector<uint8_t>& v) { o.push_back((uint8_t)(v.size() + 1)); o.push_back((uint8_t)t); o.insert(o.end(), v.begin(), v.end()); }
int samplingIdx(int hz) { for (int i = 1; i <= 13; i++) if (samplingHzOf(i) == hz) return i; return 0; }
}

std::vector<uint8_t> buildBase(const Base& b) {
    std::vector<uint8_t> o = {(uint8_t)b.presentationDelayUs, (uint8_t)(b.presentationDelayUs >> 8), (uint8_t)(b.presentationDelayUs >> 16), (uint8_t)b.subgroups.size()};
    for (const BaseSubgroup& s : b.subgroups) {
        o.push_back((uint8_t)s.numBis);
        o.push_back((uint8_t)s.codingFormat); o.push_back((uint8_t)s.companyId); o.push_back((uint8_t)(s.companyId >> 8)); o.push_back((uint8_t)s.vendorCodec); o.push_back((uint8_t)(s.vendorCodec >> 8));
        std::vector<uint8_t> c;
        if (s.samplingHz) putLtv(c, 1, {(uint8_t)samplingIdx(s.samplingHz)});
        if (s.frameMs > 0) putLtv(c, 2, {(uint8_t)(s.frameMs < 8 ? 0 : 1)});
        if (s.hasChanAlloc) putLtv(c, 3, {(uint8_t)s.chanAlloc, (uint8_t)(s.chanAlloc >> 8), (uint8_t)(s.chanAlloc >> 16), (uint8_t)(s.chanAlloc >> 24)});
        if (s.octets) putLtv(c, 4, {(uint8_t)s.octets, (uint8_t)(s.octets >> 8)});
        if (s.framesPerSdu != 1) putLtv(c, 5, {(uint8_t)s.framesPerSdu});
        o.push_back((uint8_t)c.size()); o.insert(o.end(), c.begin(), c.end());
        std::vector<uint8_t> m;
        if (s.streamingContexts >= 0) putLtv(m, 2, {(uint8_t)s.streamingContexts, (uint8_t)(s.streamingContexts >> 8)});
        if (!s.programInfo.empty()) putLtv(m, 3, std::vector<uint8_t>(s.programInfo.begin(), s.programInfo.end()));
        if (!s.language.empty()) putLtv(m, 4, std::vector<uint8_t>(s.language.begin(), s.language.end()));
        o.push_back((uint8_t)m.size()); o.insert(o.end(), m.begin(), m.end());
        for (int i = 0; i < s.numBis; i++) {
            o.push_back((uint8_t)(i < (int)s.bisIndex.size() ? s.bisIndex[(size_t)i] : i + 1));
            std::vector<uint8_t> bc;
            const uint32_t a = i < (int)s.bisChanAlloc.size() ? s.bisChanAlloc[(size_t)i] : 0;
            if (a) putLtv(bc, 3, {(uint8_t)a, (uint8_t)(a >> 8), (uint8_t)(a >> 16), (uint8_t)(a >> 24)});
            o.push_back((uint8_t)bc.size()); o.insert(o.end(), bc.begin(), bc.end());
        }
    }
    return o;
}

std::vector<uint8_t> adStruct(int type, const std::vector<uint8_t>& v) {
    std::vector<uint8_t> o = {(uint8_t)(v.size() + 1), (uint8_t)type};
    o.insert(o.end(), v.begin(), v.end());
    return o;
}
std::vector<uint8_t> adAnnouncement(uint32_t id, bool pub, int features, const std::string& name) {
    std::vector<uint8_t> o = adStruct(0x16, {0x52, 0x18, (uint8_t)id, (uint8_t)(id >> 8), (uint8_t)(id >> 16)});
    if (pub) { auto a = adStruct(0x16, {0x56, 0x18, (uint8_t)features, 0}); o.insert(o.end(), a.begin(), a.end()); }
    if (!name.empty()) { auto a = adStruct(kAdBroadcastName, std::vector<uint8_t>(name.begin(), name.end())); o.insert(o.end(), a.begin(), a.end()); }
    return o;
}
std::vector<uint8_t> adBase(const Base& b) {
    std::vector<uint8_t> v = {0x51, 0x18};
    auto x = buildBase(b);
    v.insert(v.end(), x.begin(), x.end());
    return adStruct(0x16, v);
}

void parseAnnounce(const std::vector<uint8_t>& ad, Announce& o) {
    ltv(ad.data(), ad.size(), [&](int t, const uint8_t* v, size_t n) {
        if (t == kAdBroadcastName) { o.name = text(v, n); return; }
        if (t != 0x16 || n < 2) return;
        const int u = v[0] | v[1] << 8;
        v += 2; n -= 2;
        if (u == kUuidBroadcastAudio && n >= 3) { o.hasId = true; o.broadcastId = (uint32_t)v[0] | (uint32_t)v[1] << 8 | (uint32_t)v[2] << 16; }
        else if (u == kUuidPublic && n >= 1) {
            o.hasPublic = true; o.features = v[0]; o.encrypted = v[0] & 1; o.standardQuality = v[0] >> 1 & 1; o.highQuality = v[0] >> 2 & 1;
            if (n >= 2 && n >= (size_t)v[1] + 2) { ltv(v + 2, v[1], [&](int t2, const uint8_t* w, size_t m) { metaLtv(o.metaProgram, o.metaLanguage, nullptr, t2, w, m); }); }
        } else if (u == kUuidBase) { Base b; if (parseBase(v, n, b)) { o.hasBase = true; o.base = std::move(b); } }
    });
}
void parseAcad(const std::vector<uint8_t>& acad, Announce& o) {
    ltv(acad.data(), acad.size(), [&](int t, const uint8_t* v, size_t n) {
        if (t == kAdBigInfo) { o.hasBig = true; o.bigInfo.assign(v, v + n); o.bigEncrypted = n >= kBigInfoEncrypted; }
    });
}

namespace {
uint64_t getBits(const uint8_t* d, int pos, int n) { uint64_t v = 0; for (int i = 0; i < n; i++) v |= (uint64_t)(d[(pos + i) >> 3] >> ((pos + i) & 7) & 1) << i; return v; }
void putBits(uint8_t* d, int pos, int n, uint64_t v) { for (int i = 0; i < n; i++) if (v >> i & 1) d[(pos + i) >> 3] |= (uint8_t)(1 << ((pos + i) & 7)); }
}

bool parseBigInfo(const uint8_t* d, size_t n, BigInfo& o) {
    if (n != kBigInfoPlain && n != kBigInfoEncrypted) return false;
    int p = 0;
    auto g = [&](int w) { const uint64_t v = getBits(d, p, w); p += w; return v; };
    o.offset = (int)g(14); o.offsetUnits300 = g(1) != 0; o.isoIntervalUnits = (int)g(12); o.numBis = (int)g(5);
    o.nse = (int)g(5); o.bn = (int)g(3); o.subInterval = (int)g(20); o.pto = (int)g(4); o.bisSpacing = (int)g(20); o.irc = (int)g(4);
    o.maxPdu = (int)g(8); g(8);
    o.seedAa = (uint32_t)g(32); o.sduInterval = (int)g(20); o.maxSdu = (int)g(12); o.baseCrcInit = (uint16_t)g(16);
    o.chMap = g(37); o.phy = (int)g(3); o.payloadCount = g(39); o.framed = g(1) != 0;
    o.encrypted = n == kBigInfoEncrypted;
    if (o.encrypted) { memcpy(o.giv, d + 33, 8); memcpy(o.gskd, d + 41, 16); }
    return o.numBis >= 1 && o.nse >= 1 && o.bn >= 1 && o.isoIntervalUnits >= 4;
}

std::vector<uint8_t> buildBigInfo(const BigInfo& b) {
    std::vector<uint8_t> v(b.encrypted ? kBigInfoEncrypted : kBigInfoPlain, 0);
    int p = 0;
    auto w = [&](int n, uint64_t x) { putBits(v.data(), p, n, x); p += n; };
    w(14, (uint64_t)b.offset); w(1, b.offsetUnits300); w(12, (uint64_t)b.isoIntervalUnits); w(5, (uint64_t)b.numBis);
    w(5, (uint64_t)b.nse); w(3, (uint64_t)b.bn); w(20, (uint64_t)b.subInterval); w(4, (uint64_t)b.pto); w(20, (uint64_t)b.bisSpacing); w(4, (uint64_t)b.irc);
    w(8, (uint64_t)b.maxPdu); w(8, 0);
    w(32, b.seedAa); w(20, (uint64_t)b.sduInterval); w(12, (uint64_t)b.maxSdu); w(16, b.baseCrcInit);
    w(37, b.chMap); w(3, (uint64_t)b.phy); w(39, b.payloadCount); w(1, b.framed);
    if (b.encrypted) { memcpy(v.data() + 33, b.giv, 8); memcpy(v.data() + 41, b.gskd, 16); }
    return v;
}

} // namespace auracast
} // namespace dect2

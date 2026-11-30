// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/dvbnip/dvbnip_flute.h"
#include "dect2/common/inflate.h"
#include "dect2/common/xmlmini.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace dect2 {
namespace dvbnip {

// ------------------------------------------------------------------ LCT

bool parseLct(const uint8_t* d, size_t n, LctHeader& h) {
    if (n < 8) return false;
    h = LctHeader();
    h.version = d[0] >> 4;
    if (h.version != 1) return false;
    const int c = (d[0] >> 2) & 3;
    h.psi = d[0] & 3;
    const int S = d[1] >> 7, O = (d[1] >> 5) & 3, H = (d[1] >> 4) & 1;
    h.closeSession = (d[1] & 2) != 0;
    h.closeObject = (d[1] & 1) != 0;
    const size_t hl = (size_t)d[2] * 4;
    h.codepoint = d[3];
    if (hl < 8 || hl > n) return false;
    size_t p = 4 + (size_t)(c + 1) * 4;
    const size_t tsiBytes = (size_t)S * 4 + (size_t)H * 2, toiBytes = (size_t)O * 4 + (size_t)H * 2;
    if (p + tsiBytes + toiBytes > hl) return false;
    for (size_t i = 0; i < tsiBytes; i++) h.tsi = (h.tsi << 8) | d[p + i];
    p += tsiBytes;
    for (size_t i = 0; i < toiBytes; i++) h.toi = (h.toi << 8) | d[p + i];   // wider than 64 bit: the low 64 bits
    p += toiBytes;
    h.tsiBits = (int)tsiBytes * 8;
    h.toiBits = (int)toiBytes * 8;
    while (p < hl) {
        const uint8_t het = d[p];
        size_t len = 4;
        if (het < 128) {
            if (p + 1 >= hl) return false;
            len = (size_t)d[p + 1] * 4;
            if (len < 4) return false;
        }
        if (p + len > hl) return false;
        if (het == 192) {
            h.hasFdt = true;
            h.fdtInstance = ((uint32_t)(d[p + 1] & 0x0F) << 16) | ((uint32_t)d[p + 2] << 8) | d[p + 3];
        } else if (het == 64 && len >= 8) {
            h.hasFti = true;
            h.ftiLength = 0;
            for (int i = 0; i < 6; i++) h.ftiLength = (h.ftiLength << 8) | d[p + 2 + (size_t)i];
            if (len >= 12) {
                h.ftiE = (uint32_t)d[p + 8] << 8 | d[p + 9];
                h.ftiB = (uint32_t)d[p + 10] << 8 | d[p + 11];
            }
        }
        p += len;
    }
    h.headerLen = hl;
    return true;
}

bool planBlocks(uint64_t L, uint32_t B, uint32_t E, BlockPlan& out) {
    if (L == 0 || B == 0 || E == 0) return false;
    BlockPlan b;
    b.T = (L + E - 1) / E;
    b.N = (b.T + B - 1) / B;
    b.large = (b.T + b.N - 1) / b.N;
    b.small = b.T / b.N;
    b.nLarge = b.T - b.small * b.N;
    if (b.N > 65536 || b.large > 65536) return false;
    out = b;
    return true;
}

// ------------------------------------------------------------------ FDT

static uint64_t num(const std::string& s, uint64_t def = 0) { return s.empty() ? def : strtoull(s.c_str(), nullptr, 10); }

bool parseFdt(const std::string& xml, Fdt& out) {
    auto root = parseXml(xml);
    if (!root || root->local() != "FDT-Instance") return false;
    out = Fdt();
    out.expires = num(root->attr("Expires"));
    const int dEnc = (int)num(root->attr("FEC-OTI-FEC-Encoding-ID"));
    const uint32_t dB = (uint32_t)num(root->attr("FEC-OTI-Maximum-Source-Block-Length")), dE = (uint32_t)num(root->attr("FEC-OTI-Encoding-Symbol-Length"));
    const std::string dEncoding = root->attr("Content-Encoding");
    for (auto& f : root->all("File")) {
        if (!f->has("TOI")) continue;
        FdtFile x;
        x.location = f->attr("Content-Location");
        x.type = f->attr("Content-Type");
        x.encoding = f->has("Content-Encoding") ? f->attr("Content-Encoding") : dEncoding;
        x.md5 = f->attr("Content-MD5");
        x.toi = num(f->attr("TOI"));
        x.contentLength = num(f->attr("Content-Length"));
        x.transferLength = f->has("Transfer-Length") ? num(f->attr("Transfer-Length")) : x.contentLength;
        x.fecId = f->has("FEC-OTI-FEC-Encoding-ID") ? (int)num(f->attr("FEC-OTI-FEC-Encoding-ID")) : dEnc;
        x.B = f->has("FEC-OTI-Maximum-Source-Block-Length") ? (uint32_t)num(f->attr("FEC-OTI-Maximum-Source-Block-Length")) : dB;
        x.E = f->has("FEC-OTI-Encoding-Symbol-Length") ? (uint32_t)num(f->attr("FEC-OTI-Encoding-Symbol-Length")) : dE;
        out.files.push_back(x);
    }
    return true;
}

// ------------------------------------------------------------------ MD5 and base64 (RFC 1321, RFC 4648)

namespace {
struct Md5 {
    uint32_t a = 0x67452301, b = 0xefcdab89, c = 0x98badcfe, d = 0x10325476;
    void block(const uint8_t* p) {
        static const uint32_t K[64] = {
            0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501, 0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
            0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8, 0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
            0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70, 0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
            0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1, 0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
        static const int R[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20,
                                  4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};
        uint32_t m[16];
        for (int i = 0; i < 16; i++) m[i] = (uint32_t)p[i * 4] | (uint32_t)p[i * 4 + 1] << 8 | (uint32_t)p[i * 4 + 2] << 16 | (uint32_t)p[i * 4 + 3] << 24;
        uint32_t A = a, B = b, C = c, D = d;
        for (int i = 0; i < 64; i++) {
            uint32_t f; int g;
            if (i < 16) { f = (B & C) | (~B & D); g = i; }
            else if (i < 32) { f = (D & B) | (~D & C); g = (5 * i + 1) & 15; }
            else if (i < 48) { f = B ^ C ^ D; g = (3 * i + 5) & 15; }
            else { f = C ^ (B | ~D); g = (7 * i) & 15; }
            const uint32_t t = D;
            D = C; C = B;
            const uint32_t x = A + f + K[i] + m[g];
            B = B + ((x << R[i]) | (x >> (32 - R[i])));
            A = t;
        }
        a += A; b += B; c += C; d += D;
    }
};
} // namespace

std::string base64(const uint8_t* d, size_t n) {
    static const char* t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string o;
    for (size_t i = 0; i < n; i += 3) {
        const uint32_t v = (uint32_t)d[i] << 16 | (i + 1 < n ? (uint32_t)d[i + 1] << 8 : 0) | (i + 2 < n ? d[i + 2] : 0);
        o += t[v >> 18]; o += t[(v >> 12) & 63];
        o += i + 1 < n ? t[(v >> 6) & 63] : '=';
        o += i + 2 < n ? t[v & 63] : '=';
    }
    return o;
}

std::string md5Base64(const uint8_t* d, size_t n) {
    Md5 m;
    size_t i = 0;
    for (; i + 64 <= n; i += 64) m.block(d + i);
    uint8_t tail[128] = {};
    const size_t r = n - i;
    if (r) memcpy(tail, d + i, r);
    tail[r] = 0x80;
    const size_t total = r + 1 + 8 <= 64 ? 64 : 128;
    const uint64_t bits = (uint64_t)n * 8;
    for (int k = 0; k < 8; k++) tail[total - 8 + (size_t)k] = (uint8_t)(bits >> (8 * k));
    for (size_t o = 0; o < total; o += 64) m.block(tail + o);
    uint8_t dig[16];
    const uint32_t w[4] = {m.a, m.b, m.c, m.d};
    for (int k = 0; k < 4; k++) for (int j = 0; j < 4; j++) dig[k * 4 + j] = (uint8_t)(w[k] >> (8 * j));
    return base64(dig, 16);
}

// ------------------------------------------------------------------ the receiver

void FluteReceiver::clear() {
    pending_.clear(); done_.clear(); entries_.clear(); data_.clear(); byLocation_.clear(); md5_.clear();
    st_ = FluteStats();
    pendingBytes_ = 0;
}

bool FluteReceiver::validSymbol(const Obj& o, uint32_t sbn, uint32_t esi, size_t len) const {
    if (sbn >= o.plan.N || esi >= o.plan.symbols(sbn)) return false;
    const uint64_t idx = o.plan.firstSymbol(sbn) + esi;
    const uint64_t start = idx * o.E;
    if (start >= o.L) return false;
    const uint64_t want = std::min<uint64_t>(o.E, o.L - start);
    if (len == want) return true;
    return idx + 1 == o.plan.T && len > want && len <= o.E;   // a last symbol padded to the symbol length
}

void FluteReceiver::setParams(Obj& o, uint64_t L, uint32_t E, uint32_t B) {
    BlockPlan p;
    if (L > kMaxObjectBytes || !planBlocks(L, B, E, p)) return;
    o.known = true; o.L = L; o.E = E; o.B = B; o.plan = p;
    rescan(o);
}

void FluteReceiver::rescan(Obj& o) {
    o.got = 0;
    for (auto it = o.syms.begin(); it != o.syms.end();) {
        if (validSymbol(o, it->first >> 16, it->first & 0xFFFF, it->second.size())) { o.got++; ++it; }
        else { o.bytes -= it->second.size(); pendingBytes_ -= it->second.size(); st_.bad++; it = o.syms.erase(it); }
    }
}

bool FluteReceiver::tryComplete(const Key& k, Obj& o) {
    if (!o.known || o.got < o.plan.T) return false;
    std::vector<uint8_t> data((size_t)o.L);
    for (uint64_t sbn = 0; sbn < o.plan.N; sbn++)
        for (uint64_t esi = 0; esi < o.plan.symbols(sbn); esi++) {
            auto it = o.syms.find((uint32_t)(sbn << 16 | esi));
            if (it == o.syms.end()) return false;
            const uint64_t start = (o.plan.firstSymbol(sbn) + esi) * o.E;
            memcpy(data.data() + start, it->second.data(), (size_t)std::min<uint64_t>(it->second.size(), o.L - start));
        }
    pendingBytes_ -= o.bytes;
    pending_.erase(k);   // `o` is gone
    completed(k, std::move(data));
    return true;
}

void FluteReceiver::completed(const Key& k, std::vector<uint8_t> data) {
    if (std::get<1>(k) == 0) { fdtDone(std::get<0>(k), data); return; }   // an FDT instance is read again whenever a carousel cycle completes it
    Done& d = done_[k];
    d.raw = std::move(data);
    d.delivered = false;
    deliver(k);
}

void FluteReceiver::fdtDone(uint64_t tsi, const std::vector<uint8_t>& data) {
    size_t n = data.size();
    while (n && data[n - 1] == 0) n--;   // padding after the document
    Fdt f;
    if (!parseFdt(std::string((const char*)data.data(), n), f)) { st_.bad++; return; }
    st_.fdtInstances++;
    for (const FdtFile& x : f.files) {
        if (x.toi == 0) continue;
        const auto ek = std::make_pair(tsi, x.toi);
        if (!entries_.count(ek) && entries_.size() >= kMaxEntries) continue;
        Entry& e = entries_[ek];
        const bool fresh = e.f.location.empty() && e.f.type.empty() && e.f.transferLength == 0;
        e.f = x;
        if (!x.location.empty()) byLocation_.emplace(x.location, ek);
        if (x.fecId != 0) { if (fresh) st_.unsupportedFec++; e.unsupported = true; pending_.erase(Key{tsi, x.toi, 0}); continue; }
        e.unsupported = false;
        const Key k{tsi, x.toi, 0};
        auto p = pending_.find(k);
        if (p != pending_.end()) {
            Obj& o = p->second;
            const uint64_t L = x.transferLength ? x.transferLength : (o.hasFti ? o.ftiL : 0);
            setParams(o, L, x.E ? x.E : o.ftiE, x.B ? x.B : o.ftiB);
            tryComplete(k, o);
        } else if (done_.count(k)) deliver(k);
    }
}

void FluteReceiver::deliver(const Key& k) {
    auto d = done_.find(k);
    auto e = entries_.find({std::get<0>(k), std::get<1>(k)});
    if (d == done_.end() || e == entries_.end() || d->second.delivered) return;
    const FdtFile& f = e->second.f;
    std::vector<uint8_t> out = d->second.raw;
    if (f.encoding == "gzip") { std::vector<uint8_t> g; if (gunzip(out.data(), out.size(), g)) out.swap(g); }
    int md5 = -1;
    if (!f.md5.empty()) {
        md5 = md5Base64(d->second.raw.data(), d->second.raw.size()) == f.md5 || md5Base64(out.data(), out.size()) == f.md5 ? 1 : 0;
        if (!md5) { st_.md5Bad++; done_.erase(d); return; }   // damaged in transit: the carousel will send it again
    }
    md5_[e->first] = md5;
    d->second.delivered = true;
    d->second.raw.clear();
    data_[e->first] = out;
    st_.filesComplete++;
    if (onFile) onFile(files_one(e->first), out);
}

void FluteReceiver::trim() {
    while (pendingBytes_ > kMaxPendingBytes && !pending_.empty()) {
        auto victim = pending_.begin();
        for (auto it = pending_.begin(); it != pending_.end(); ++it) if (it->second.seen < victim->second.seen) victim = it;
        pendingBytes_ -= victim->second.bytes;
        pending_.erase(victim);
        st_.dropped++;
    }
}

bool FluteReceiver::push(const uint8_t* udp, size_t n) {
    LctHeader h;
    if (!parseLct(udp, n, h)) return false;
    if (tsi_ >= 0 && h.tsi != (uint64_t)tsi_) { st_.ignored++; return false; }
    if (n < h.headerLen + 5) { st_.bad++; return true; }
    const uint8_t* p = udp + h.headerLen;
    const size_t left = n - h.headerLen;
    const uint32_t sbn = (uint32_t)p[0] << 8 | p[1], esi = (uint32_t)p[2] << 8 | p[3];
    const uint8_t* pay = p + 4;
    const size_t len = left - 4;
    st_.packets++;
    const bool fdt = h.toi == 0;
    const Key k{h.tsi, h.toi, fdt ? h.fdtInstance : 0};
    if (done_.count(k)) { st_.duplicates++; return true; }
    auto ent = entries_.find({h.tsi, h.toi});
    if (!fdt && ent != entries_.end() && ent->second.unsupported) { st_.ignored++; return true; }
    Obj& o = pending_[k];
    o.seen = ++tick_;
    o.close = o.close || h.closeObject;
    if (h.hasFti && !o.hasFti) { o.hasFti = true; o.ftiL = h.ftiLength; o.ftiE = h.ftiE; o.ftiB = h.ftiB; }
    if (!o.known) {
        if (!fdt && ent != entries_.end()) {
            const FdtFile& f = ent->second.f;
            setParams(o, f.transferLength ? f.transferLength : o.ftiL, f.E ? f.E : o.ftiE, f.B ? f.B : o.ftiB);
        } else if (o.hasFti) setParams(o, o.ftiL, o.ftiE, o.ftiB);
        else if (fdt && h.closeObject && sbn == 0 && esi == 0) setParams(o, len, (uint32_t)len, 1);   // one packet, no FTI
    }
    const uint32_t key = sbn << 16 | esi;
    if (o.syms.count(key)) { st_.duplicates++; return true; }
    if (o.known && !validSymbol(o, sbn, esi, len)) { st_.bad++; return true; }
    o.syms[key].assign(pay, pay + len);
    o.bytes += len;
    pendingBytes_ += len;
    if (o.known) o.got++;
    if (pendingBytes_ > kMaxPendingBytes) trim();
    auto self = pending_.find(k);
    if (self != pending_.end()) tryComplete(k, self->second);
    return true;
}

FluteFileInfo FluteReceiver::files_one(const std::pair<uint64_t, uint64_t>& id) const {
    FluteFileInfo i;
    i.tsi = id.first; i.toi = id.second;
    auto e = entries_.find(id);
    if (e != entries_.end()) {
        const FdtFile& f = e->second.f;
        i.location = f.location; i.type = f.type; i.length = f.transferLength; i.known = true; i.E = f.E; i.B = f.B;
        i.unsupportedFec = e->second.unsupported;
    }
    auto m = md5_.find(id);
    if (m != md5_.end()) i.md5 = m->second;
    if (data_.count(id)) {
        i.complete = true;
        i.symbolsHave = i.symbolsTotal = i.E ? (data_.at(id).size() + i.E - 1) / i.E : 0;
        if (i.length == 0) i.length = data_.at(id).size();
    } else {
        auto p = pending_.find(Key{id.first, id.second, 0});
        if (p != pending_.end() && p->second.known) { i.symbolsHave = p->second.got; i.symbolsTotal = p->second.plan.T; i.length = p->second.L; i.E = p->second.E; i.B = p->second.B; }
    }
    return i;
}

std::vector<FluteFileInfo> FluteReceiver::files() const {
    std::vector<FluteFileInfo> v;
    std::map<std::pair<uint64_t, uint64_t>, bool> seen;
    for (auto& e : entries_) { v.push_back(files_one(e.first)); seen[e.first] = true; }
    for (auto& p : pending_) {
        const auto id = std::make_pair(std::get<0>(p.first), std::get<1>(p.first));
        if (id.second == 0 || seen.count(id)) continue;
        v.push_back(files_one(id)); seen[id] = true;
    }
    return v;
}

bool FluteReceiver::fileData(const std::string& location, std::vector<uint8_t>& out) const {
    auto b = byLocation_.find(location);
    if (b == byLocation_.end()) return false;
    auto d = data_.find(b->second);
    if (d == data_.end()) return false;
    out = d->second;
    return true;
}

} // namespace dvbnip
} // namespace dect2

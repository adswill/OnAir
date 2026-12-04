// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// BGAN forward-bearer user data (bgan_data.h).
//
// The IPv4 carving rule (accept a candidate only when its header checksum is valid, plus version, header length and total length) and the idea of
// writing the carved packets as a raw-IP pcap come from DecBGAN by Arclamp (CasualArclamp), https://github.com/CasualArclamp/DecBGAN-deprecated,
// rewritten here in C++ on top of the receiver's own PDU walk. Its licence:
//
//   MIT License
//   Copyright (c) 2026 Arclamp
//   Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation files (the
//   "Software"), to deal in the Software without restriction, including without limitation the rights to use, copy, modify, merge, publish,
//   distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is furnished to do so, subject to the
//   following conditions: The above copyright notice and this permission notice shall be included in all copies or substantial portions of the
//   Software. THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
//   MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY
//   CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE
//   OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
#include "dect2/bgan/bgan_data.h"
#include "dect2/bgan/bgan_sig.h"
#include "dect2/wirecap/wire_chan.h"
#include "dect2/wirecap/wire_format.h"
#include <algorithm>
#include <cstdio>

namespace dect2::bgan {

namespace {
bool crcOk(const uint8_t* d, size_t contentEnd) {   // d[0..contentEnd) is the PDU, the two CRC octets follow
    const uint16_t c = crcX25(d, contentEnd);
    return d[contentEnd] == (c & 255) && d[contentEnd + 1] == (c >> 8);
}
}

std::vector<ConnPdu> connectionPdus(const uint8_t* d, size_t n, uint64_t* pdus, uint64_t* bad) {
    std::vector<ConnPdu> out;
    size_t p = 0;
    while (p + 2 < n) {
        const int b0 = d[p];
        if (b0 == 0) break;                          // padding after the last PDU
        const bool follows = b0 & 0x80, lenFlag = b0 & 0x40;
        const int addr = b0 >> 4 & 3;
        size_t hdr;
        if (addr == 0) hdr = 1;
        else if (addr == 1) hdr = 2;
        else if (addr == 2 && !(b0 & 8)) hdr = 4;
        else break;                                   // addressed common signalling: not read
        size_t lenField = 0;
        if (lenFlag) { if (p + hdr >= n) break; lenField = d[p + hdr]; hdr += 1; }
        const size_t contentEnd = lenFlag ? p + hdr + lenField : std::min(n - 2, p + hdr + 256);
        if (contentEnd + 2 > n || !crcOk(d + p, contentEnd - p)) { if (bad) (*bad)++; break; }
        if (pdus) (*pdus)++;
        if (addr == 1) {
            size_t q = p + hdr;
            bool more = follows;
            while (more && q < contentEnd) {          // the BCtSDUs come first
                const int sb = d[q];
                more = sb & 0x80;
                size_t slen, pay;
                if (!(sb & 0x40)) { slen = size_t(sb & 7) + 1; pay = q + 1; }
                else { if (q + 1 >= contentEnd) { q = contentEnd; break; } slen = size_t(d[q + 1]) + 1; pay = q + 2; }
                q = pay + slen;
            }
            if (q > contentEnd) q = contentEnd;
            ConnPdu c;
            c.tbcn = (b0 & 15) << 8 | d[p + 1];
            c.payload.assign(d + q, d + contentEnd);
            out.push_back(std::move(c));
        }
        p = contentEnd + 2;
    }
    return out;
}

std::vector<Carved> carveIpv4(const uint8_t* d, size_t n) {
    std::vector<Carved> out;
    for (const auto& f : dvbsip::blindIpv4Search(d, n)) {
        const uint8_t* ip = d + f.first;
        if (ip[8] == 0) continue;                                         // a live packet has a TTL
        if (!ip[12] && !ip[13] && !ip[14] && !ip[15]) continue;           // and a source
        out.push_back({f.first, f.second.len});
    }
    return out;
}

void DataSink::setEnabled(bool on) { std::lock_guard<std::mutex> lk(mu_); on_ = on; }
bool DataSink::enabled() const { std::lock_guard<std::mutex> lk(mu_); return on_; }

void DataSink::clear() {
    std::lock_guard<std::mutex> lk(mu_);
    streams_.clear(); pkts_.clear(); pktBytes_ = 0; stats_.clear(); hosts_.clear();
    pdus_ = bad_ = connPdus_ = payloadBytes_ = dropped_ = 0;
}

void DataSink::addBlock(int carrierId, const uint8_t* d, size_t n, double now) {
    std::lock_guard<std::mutex> lk(mu_);
    if (!on_) return;
    for (const ConnPdu& c : connectionPdus(d, n, &pdus_, &bad_)) {
        connPdus_++;
        payloadBytes_ += c.payload.size();
        Stream& s = streams_[int64_t(carrierId) << 16 | c.tbcn];
        s.buf.insert(s.buf.end(), c.payload.begin(), c.payload.end());
        size_t used = 0;
        for (const Carved& k : carveIpv4(s.buf.data(), s.buf.size())) {
            if (pktBytes_ + k.len > memoryLimitBytes) { dropped_++; used = k.offset + k.len; continue; }
            Pkt pk; pk.t = now; pk.ip.assign(s.buf.begin() + long(k.offset), s.buf.begin() + long(k.offset + k.len));
            dvbsip::IpInfo info;
            if (dvbsip::parseIp(pk.ip.data(), pk.ip.size(), info)) {
                stats_.add(info, dvbsip::udpChecksumOk(pk.ip.data(), info));
                hosts_[dvbsip::addrString(info.src, false) + " -> " + dvbsip::addrString(info.dst, false)]++;
            }
            pktBytes_ += pk.ip.size();
            pkts_.push_back(std::move(pk));
            used = k.offset + k.len;
        }
        if (used) s.buf.erase(s.buf.begin(), s.buf.begin() + long(used));
        if (s.buf.size() > 4096) s.buf.erase(s.buf.begin(), s.buf.end() - 1600);   // a packet is at most 1500 octets plus what is still to arrive
    }
}

uint64_t DataSink::packets() const { std::lock_guard<std::mutex> lk(mu_); return pkts_.size(); }

std::string DataSink::summary() const {
    std::lock_guard<std::mutex> lk(mu_);
    if (!on_) return "User data capture is off.";
    char b[256];
    std::snprintf(b, sizeof b, "%llu connection PDUs, %llu payload octets, %llu IPv4 packets (%llu octets)", (unsigned long long)connPdus_,
                  (unsigned long long)payloadBytes_, (unsigned long long)pkts_.size(), (unsigned long long)pktBytes_);
    std::string s = b;
    if (dropped_) { std::snprintf(b, sizeof b, ", %llu not kept (memory limit)", (unsigned long long)dropped_); s += b; }
    if (!stats_.protocols.empty()) {
        s += "; protocols:";
        for (const auto& p : stats_.protocols) { std::snprintf(b, sizeof b, " %s %llu", dvbsip::protocolName(p.first), (unsigned long long)p.second); s += b; }
    }
    std::vector<std::pair<uint64_t, std::string>> h;
    for (const auto& e : hosts_) h.push_back({e.second, e.first});
    std::sort(h.rbegin(), h.rend());
    for (size_t i = 0; i < h.size() && i < 5; i++) { std::snprintf(b, sizeof b, "\n  %s: %llu packets", h[i].second.c_str(), (unsigned long long)h[i].first); s += b; }
    auto ports = [&](const char* nm, const std::map<uint16_t, uint64_t>& m) {
        std::vector<std::pair<uint64_t, uint16_t>> v;
        for (const auto& e : m) v.push_back({e.second, e.first});
        std::sort(v.rbegin(), v.rend());
        if (v.empty()) return;
        s += std::string("\n  ") + nm + " ports:";
        for (size_t i = 0; i < v.size() && i < 6; i++) { std::snprintf(b, sizeof b, " %u (%llu)", v[i].second, (unsigned long long)v[i].first); s += b; }
    };
    ports("TCP", stats_.tcpPorts);
    ports("UDP", stats_.udpPorts);
    return s;
}

int DataSink::savePcap(const std::string& path, double t0) const {
    std::lock_guard<std::mutex> lk(mu_);
    dvbsip::PcapWriter w;
    if (!w.open(path)) return -1;
    for (const Pkt& p : pkts_) w.write(t0 + p.t, p.ip.data(), p.ip.size());
    return int(pkts_.size());
}

std::string DataSink::pcapBytes(double t0) const {
    std::lock_guard<std::mutex> lk(mu_);
    wire::Bytes out = wire::pcapFileHeader(wire::kLinkRaw, 65535);
    for (const Pkt& p : pkts_) wire::appendPcapRecord(out, int64_t((t0 + p.t) * 1e6), p.ip.data(), p.ip.size());
    return std::string(out.begin(), out.end());
}

} // namespace dect2::bgan

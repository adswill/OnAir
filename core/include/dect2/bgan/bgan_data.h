// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// BGAN forward-bearer user data (ETSI TS 102 744-3-1): the connection Bearer Control PDUs of the decoded FEC blocks (CRC checked), their payload kept per
// connection (TBCN), IPv4 packets carved out of it (header checksum must hold), a plain summary (counts, protocols, hosts, ports) and a pcap file the
// user saves. Off by default. The program never shows packet content; the summary is counts only.
// The carving method (a packet is accepted only when its IPv4 header checksum is valid) and the pcap layout follow DecBGAN by Arclamp (CasualArclamp),
// MIT licence, see bgan_data.cpp.
#pragma once
#include "dect2/dvbs/dvbs_ip.h"
#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace dect2::bgan {

// One connection PDU found in a block: its TBCN and its payload (after the BCtSDUs, before the CRC).
struct ConnPdu { int tbcn = 0; std::vector<uint8_t> payload; };
// Walk one decoded FEC block; every PDU with a good CRC is looked at, and the connection PDUs are returned. `pdus` and `bad` count the PDUs seen.
std::vector<ConnPdu> connectionPdus(const uint8_t* d, size_t n, uint64_t* pdus = nullptr, uint64_t* bad = nullptr);

class DataSink {
public:
    void setEnabled(bool on);
    bool enabled() const;
    void clear();
    // one decoded FEC block of a carrier; `now` in seconds (any origin, used as the packet time)
    void addBlock(int carrierId, const uint8_t* d, size_t n, double now);
    uint64_t packets() const;
    std::string summary() const;                       // one short paragraph, counts only
    // write the carved packets as a classic pcap (link type RAW). Returns the number written, -1 when the file cannot be opened.
    int savePcap(const std::string& path, double t0 = 0) const;
    std::string pcapBytes(double t0 = 0) const;       // the same file as a byte string (the program's save dialog writes strings)
    size_t memoryLimitBytes = 64u << 20;
private:
    struct Stream { std::vector<uint8_t> buf; };
    struct Pkt { double t; std::vector<uint8_t> ip; };
    mutable std::mutex mu_;
    bool on_ = false;
    std::map<int64_t, Stream> streams_;               // by carrier and TBCN
    std::vector<Pkt> pkts_;
    size_t pktBytes_ = 0;
    dvbsip::IpStats stats_;
    uint64_t pdus_ = 0, bad_ = 0, connPdus_ = 0, payloadBytes_ = 0, dropped_ = 0;
    std::map<std::string, uint64_t> hosts_;           // "a.b.c.d -> e.f.g.h" packets
};

// IPv4 carve: every packet at any offset of `d` whose header checksum and lengths agree (the caller removes what it used)
struct Carved { size_t offset; size_t len; };
std::vector<Carved> carveIpv4(const uint8_t* d, size_t n);

} // namespace dect2::bgan

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// DVB-NIP test signal: a FLUTE sender (ALC / LCT packets, FDT, FEC encoding id 0, 16 or 48 bit TOI, any symbol length and block size) and a carousel
// that puts its datagrams into GSE-Lite (or GSE with fragments, or GSE-HEM) on the BBFRAMEs of the DVB-S2 generator (dvbs_gen.h). Nothing is transmitted.
#pragma once
#include "dect2/dvbnip/dvbnip_meta.h"
#include "dect2/dvbs/dvbs_gen.h"
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace dect2 {
namespace dvbnip {

struct AlcFile {
    std::string location, type;
    uint64_t toi = 1;
    std::vector<uint8_t> data;
    uint32_t E = 0, B = 0;                 // 0: the sender's default
    bool md5 = true;
};

struct AlcParams {
    uint64_t tsi = 0;
    uint32_t E = 1380, B = 5500;           // the values of the example in the standard
    int toiBits = 16;                      // 16 (S = 0, H = 1) or 48 (S = 0, O = 1, H = 1)
    uint32_t fdtInstance = 1;
    bool fti = true;                       // EXT_FTI on every packet
    int fecId = 0;                         // written to the FDT; only 0 is something the receiver can use
};

// UDP payloads of one object: `fdt` true for the FDT (TOI 0, EXT_FDT with the instance id), else a file with `toi`
std::vector<std::vector<uint8_t>> alcPackets(const AlcParams& p, uint64_t toi, const uint8_t* data, size_t n, bool fdt, uint32_t E, uint32_t B);

class FluteSender {
public:
    explicit FluteSender(const AlcParams& p = AlcParams()) : p_(p) {}
    void add(AlcFile f) { files_.push_back(std::move(f)); }
    std::string fdt() const;               // the FDT instance document
    // one carousel cycle: the FDT packets, then every file's; with fdtFirst false the files go first and the FDT last
    std::vector<std::vector<uint8_t>> cycle(bool fdtFirst = true) const;
    const AlcParams& params() const { return p_; }
    const std::vector<AlcFile>& files() const { return files_; }
private:
    AlcParams p_;
    std::vector<AlcFile> files_;
};

// A datagram of the carousel
struct NipDatagram {
    std::string src, dst;                  // dotted IPv4
    uint16_t sport = 4000, dport = 3937;
    std::vector<uint8_t> payload;
};

enum class GseKind { Lite, Standard, Hem };

// Cycles through the datagrams for ever. fieldFor() is what DvbsTxConfig::gseField takes (set hem in the TX config for GseKind::Hem).
class NipCarousel {
public:
    NipCarousel(std::vector<NipDatagram> d, GseKind kind);
    ~NipCarousel();
    std::function<std::vector<uint8_t>(size_t)> field();
    uint64_t sent() const;                 // datagrams put on the air
private:
    struct Impl;
    std::shared_ptr<Impl> p_;
};

// The documents of a small NIP stream for tests: one network, two services, three FLUTE sessions: the announcement channel (TSI 0), a gateway
// configuration session (TSI 1, named by the bootstrap document) whose file names the media session (TSI 2) with the DASH manifest and segments
struct NipTestStream {
    Nif nif;
    Sif sif;
    DvbiServiceList list;
    GatewayConfig bootstrap, config;
    std::vector<AlcFile> announce, configFiles, mediaFiles;
    std::string annSource = "10.20.0.1", cfgSource = "10.20.0.2", cfgGroup = "232.98.1.1", mediaSource = "10.20.0.3", mediaGroup = "232.98.2.1";
    int cfgPort = 9999, mediaPort = 10000;
};
NipTestStream makeTestStream();

// The datagrams of one cycle of the three sessions, one session after the other, ready for a NipCarousel. `announceParams` is for the announcement
// channel, `otherParams` for the other two (their TSI is set here)
std::vector<NipDatagram> carouselDatagrams(const NipTestStream& t, const AlcParams& announceParams, const AlcParams& otherParams, bool fdtFirst = true);

// The DVB-S2 signal that carries a carousel: QPSK, symbol rate 2 Msym/s unless the caller changes `cfg`
dvbs::DvbsSignalConfig nipSignalConfig(GseKind kind, double sampleRate, double snrDb);

} // namespace dvbnip
} // namespace dect2

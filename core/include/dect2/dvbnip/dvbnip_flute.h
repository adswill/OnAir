// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// DVB-NIP announcement channel transport (ETSI TS 103 876 clause 8.2, built on the FLUTE profile of ETSI TS 103 769 annex F): ALC / LCT packets
// (RFC 5775, RFC 5651) over UDP carry files described by a File Delivery Table (FDT, RFC 6726) that is itself an object with TOI 0.
// FEC encoding id 0 (no code): the FEC payload ID is a 16-bit source block number and a 16-bit encoding symbol id, blocks are cut as in RFC 5052
// clause 9.1 from the maximum source block length B and the symbol length E of the FDT. The receiver collects the packets of every object,
// so the files can arrive before the FDT, in any order, with losses (the carousel repeats them) and duplicates.
// EXT_FTI (HET 64) is read as transfer length (48 bit), symbol length (16 bit) and maximum source block length (16 bit); the FDT attributes
// take precedence. EXT_FDT (HET 192) carries the FDT instance id.
#pragma once
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <tuple>
#include <vector>

namespace dect2 {
namespace dvbnip {

struct LctHeader {
    int version = 1, psi = 0, codepoint = 0;
    uint64_t tsi = 0, toi = 0;
    int tsiBits = 0, toiBits = 0;
    bool closeSession = false, closeObject = false;
    bool hasFdt = false;
    uint32_t fdtInstance = 0;
    bool hasFti = false;
    uint64_t ftiLength = 0;
    uint32_t ftiE = 0, ftiB = 0;
    size_t headerLen = 0;                 // bytes up to the FEC payload ID
};
bool parseLct(const uint8_t* d, size_t n, LctHeader& h);

// RFC 5052 clause 9.1: how an object of L bytes is cut into source blocks of at most B symbols of E bytes
struct BlockPlan {
    uint64_t T = 0, N = 0, large = 0, small = 0, nLarge = 0;
    uint64_t symbols(uint64_t sbn) const { return sbn < nLarge ? large : small; }
    uint64_t firstSymbol(uint64_t sbn) const { return sbn <= nLarge ? sbn * large : nLarge * large + (sbn - nLarge) * small; }
};
bool planBlocks(uint64_t L, uint32_t B, uint32_t E, BlockPlan& out);   // false for L = 0, B = 0, E = 0 or a plan that needs more than 65536 blocks

struct FdtFile {
    std::string location, type, encoding, md5;
    uint64_t toi = 0, contentLength = 0, transferLength = 0;
    int fecId = 0;
    uint32_t E = 0, B = 0;
};
struct Fdt {
    std::vector<FdtFile> files;
    uint64_t expires = 0;
};
bool parseFdt(const std::string& xml, Fdt& out);        // the FDT-Instance defaults are copied into each File that does not give its own

std::string md5Base64(const uint8_t* d, size_t n);      // the Content-MD5 of an FDT entry: base64 of the MD5 digest
std::string base64(const uint8_t* d, size_t n);

struct FluteFileInfo {
    uint64_t tsi = 0, toi = 0;
    std::string location, type;           // empty until the FDT names the TOI
    uint64_t length = 0;                  // transfer length in bytes, 0 until known
    uint64_t symbolsHave = 0, symbolsTotal = 0;
    bool known = false;                   // the FDT describes it
    bool complete = false;
    int md5 = -1;                         // 1 the digest matched, 0 it did not, -1 none given
    bool unsupportedFec = false;
    uint32_t E = 0, B = 0;
};

struct FluteStats {
    uint64_t packets = 0, bad = 0, duplicates = 0, ignored = 0, fdtInstances = 0, filesComplete = 0, md5Bad = 0, unsupportedFec = 0, dropped = 0;
};

class FluteReceiver {
public:
    // `tsi`: accept only this transport session (-1 any)
    explicit FluteReceiver(int64_t tsi = -1) : tsi_(tsi) {}
    // One UDP payload. Returns true when the packet was an ALC packet of this session.
    bool push(const uint8_t* udp, size_t n);
    // Called when a file is whole (after gunzip when the FDT says Content-Encoding gzip) and named by the FDT, once per object
    std::function<void(const FluteFileInfo&, const std::vector<uint8_t>&)> onFile;
    std::vector<FluteFileInfo> files() const;
    bool fileData(const std::string& location, std::vector<uint8_t>& out) const;   // the latest complete file of that Content-Location
    const FluteStats& stats() const { return st_; }
    void clear();
    static constexpr uint64_t kMaxObjectBytes = 64u << 20;
    static constexpr uint64_t kMaxPendingBytes = 48u << 20;
    static constexpr size_t kMaxEntries = 512;

private:
    using Key = std::tuple<uint64_t, uint64_t, uint32_t>;   // tsi, toi, FDT instance (0 for files)
    struct Obj {
        std::map<uint32_t, std::vector<uint8_t>> syms;       // sbn << 16 | esi
        bool known = false;
        uint64_t L = 0;
        uint32_t E = 0, B = 0;
        BlockPlan plan;
        uint64_t got = 0, bytes = 0, seen = 0;
        bool hasFti = false;
        uint64_t ftiL = 0;
        uint32_t ftiE = 0, ftiB = 0;
        bool close = false;
    };
    struct Done { std::vector<uint8_t> raw; bool delivered = false; };
    struct Entry { FdtFile f; bool unsupported = false; };
    void setParams(Obj& o, uint64_t L, uint32_t E, uint32_t B);
    bool validSymbol(const Obj& o, uint32_t sbn, uint32_t esi, size_t len) const;
    void rescan(Obj& o);
    bool tryComplete(const Key& k, Obj& o);
    void completed(const Key& k, std::vector<uint8_t> data);
    void fdtDone(uint64_t tsi, const std::vector<uint8_t>& data);
    void deliver(const Key& k);
    void trim();
    FluteFileInfo files_one(const std::pair<uint64_t, uint64_t>& id) const;
    int64_t tsi_;
    std::map<Key, Obj> pending_;
    std::map<Key, Done> done_;
    std::map<std::pair<uint64_t, uint64_t>, Entry> entries_;   // tsi, toi
    std::map<std::pair<uint64_t, uint64_t>, std::vector<uint8_t>> data_;   // decoded files
    std::map<std::string, std::pair<uint64_t, uint64_t>> byLocation_;
    std::map<std::pair<uint64_t, uint64_t>, int> md5_;
    FluteStats st_;
    uint64_t pendingBytes_ = 0, tick_ = 0;
};

} // namespace dvbnip
} // namespace dect2

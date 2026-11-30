// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Zigbee / Thread "Save PCAP": the good frames as received, in a classic libpcap file, link type IEEE802_15_4_WITHFCS (195).
// One record per frame: the 16-byte record header (time, length) and the PSDU with its FCS, never decrypted. The byte layouts come from
// wire_format.h (the same writer the PCAP files of the other modes use). ZigbeeReceiver owns the file and writes under its own lock.
#pragma once
#include "dect2/wirecap/wire_chan.h"
#include "dect2/wirecap/wire_format.h"
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>

namespace dect2::zigbee {

// the 24-byte file header
inline wire::Bytes pcapFileHeader() { return wire::pcapFileHeader(wire::kLink154Fcs); }

// the bytes one frame adds to the file: its record header, then the PSDU (FCS included). unixUsec: the time the frame was received.
inline wire::Bytes pcapFrameRecord(int64_t unixUsec, const uint8_t* psdu, size_t n) {
    wire::Bytes r;
    wire::appendPcapRecord(r, unixUsec, psdu, n);
    return r;
}

// the file: created (header written) by open(), one record per add(), closed by close() or the next open()
class PcapFrames {
public:
    ~PcapFrames() { close(); }
    PcapFrames() = default;
    PcapFrames(const PcapFrames&) = delete;
    PcapFrames& operator=(const PcapFrames&) = delete;

    bool open(const std::string& file) {
        close();
        f_ = std::fopen(file.c_str(), "wb");
        if (!f_) return false;
        path = file; packets = 0;
        const wire::Bytes h = pcapFileHeader();
        std::fwrite(h.data(), 1, h.size(), f_);
        return true;
    }
    void close() { if (f_) { std::fclose(f_); f_ = nullptr; } }
    bool isOpen() const { return f_ != nullptr; }
    void add(int64_t unixUsec, const uint8_t* psdu, size_t n) {
        if (!f_) return;
        const wire::Bytes r = pcapFrameRecord(unixUsec, psdu, n);
        std::fwrite(r.data(), 1, r.size(), f_);
        packets++;
    }

    std::string path;             // the file being written ("" none)
    uint64_t packets = 0;         // records written since open()
private:
    std::FILE* f_ = nullptr;
};

} // namespace dect2::zigbee

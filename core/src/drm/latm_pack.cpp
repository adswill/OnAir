// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/drm/latm_pack.h"

namespace dect2 { namespace drm { namespace latm {
namespace {

struct BitWriter {
    std::vector<uint8_t> out;
    size_t bits = 0;
    void put(uint32_t v, int n) {   // the low n bits of v, most significant first
        for (int i = n - 1; i >= 0; i--) {
            if (bits % 8 == 0) out.push_back(0);
            if ((v >> i) & 1) out.back() |= (uint8_t)(0x80 >> (bits % 8));
            bits++;
        }
    }
    void putBytes(const std::vector<uint8_t>& b) { for (uint8_t x : b) put(x, 8); }
    void align() { while (bits % 8) put(0, 1); }
    // LatmGetValue() writer (ISO 14496-3 1.7.3): a 2 bit count of following bytes minus one, then the value, big endian
    void latmValue(uint32_t v) {
        int n = 1;
        while (n < 4 && (v >> (8 * n)) != 0) n++;
        put((uint32_t)(n - 1), 2);
        for (int i = n - 1; i >= 0; i--) put((v >> (8 * i)) & 0xFF, 8);
    }
};

struct BitReader {
    const uint8_t* d;
    size_t len;
    size_t pos = 0;   // in bits
    bool ok = true;
    uint32_t get(int n) {
        uint32_t v = 0;
        for (int i = 0; i < n; i++) {
            if (pos / 8 >= len) { ok = false; return 0; }
            v = (v << 1) | ((d[pos / 8] >> (7 - pos % 8)) & 1);
            pos++;
        }
        return v;
    }
    uint32_t latmValue() {
        const int n = (int)get(2) + 1;
        uint32_t v = 0;
        for (int i = 0; i < n; i++) v = (v << 8) | get(8);
        return v;
    }
};

} // namespace

std::vector<uint8_t> packLoas(const std::vector<uint8_t>& asc, const std::vector<uint8_t>& au) {
    if (asc.empty() || au.empty()) return {};
    // AudioMuxElement first: its length goes in the sync header
    BitWriter el;
    el.put(0, 1);            // useSameStreamMux
    el.put(1, 1);            // audioMuxVersion 1
    el.put(0, 1);            // audioMuxVersionA 0
    el.latmValue(0);         // taraBufferFullness (audioMuxVersion 1)
    el.put(1, 1);            // allStreamsSameTimeFraming
    el.put(0, 6);            // numSubFrames - 1
    el.put(0, 4);            // numProgram - 1
    el.put(0, 3);            // numLayer - 1
    el.latmValue((uint32_t)asc.size() * 8);   // ascLen in bits
    el.putBytes(asc);
    el.put(0, 3);            // frameLengthType 0 (access units of varying length, PayloadLengthInfo)
    el.put(0xFF, 8);        // latmBufferFullness (0xFF: not used)
    el.put(0, 1);            // otherDataPresent
    el.put(0, 1);            // crcCheckPresent
    // PayloadLengthInfo: muxSlotLengthBytes as 8 bit steps, 255 continues
    size_t rest = au.size();
    while (rest >= 255) { el.put(255, 8); rest -= 255; }
    el.put((uint32_t)rest, 8);
    el.putBytes(au);
    el.align();
    const size_t elemBytes = el.out.size();
    if (elemBytes > 0x1FFF) return {};
    BitWriter s;
    s.put(0x2B7, 11);        // syncword
    s.put((uint32_t)elemBytes, 13);
    s.putBytes(el.out);
    return s.out;
}

bool parseLoas(const uint8_t* data, size_t len, std::vector<uint8_t>& asc, std::vector<uint8_t>& au) {
    asc.clear();
    au.clear();
    BitReader r{data, len};
    if (r.get(11) != 0x2B7) return false;
    const size_t elemBytes = r.get(13);
    if (!r.ok || elemBytes > len - 3) return false;
    if (r.get(1) != 0) return false;                   // useSameStreamMux
    if (r.get(1) != 1) return false;                   // audioMuxVersion
    if (r.get(1) != 0) return false;                   // audioMuxVersionA
    r.latmValue();                                     // taraBufferFullness
    if (r.get(1) != 1) return false;                   // allStreamsSameTimeFraming
    if (r.get(6) != 0 || r.get(4) != 0 || r.get(3) != 0) return false;   // one subframe, one program, one layer
    const uint32_t ascBits = r.latmValue();
    if (ascBits % 8 != 0 || !r.ok) return false;
    for (uint32_t i = 0; i < ascBits / 8; i++) { asc.push_back((uint8_t)r.get(8)); if (!r.ok) return false; }
    if (r.get(3) != 0) return false;                   // frameLengthType
    r.get(8);                                          // latmBufferFullness
    if (r.get(1) != 0 || r.get(1) != 0) return false;  // no other data, no CRC
    if (!r.ok) return false;
    size_t auLen = 0;
    for (;;) {
        const uint32_t v = r.get(8);
        if (!r.ok) return false;
        auLen += v;
        if (v != 255) break;
    }
    for (size_t i = 0; i < auLen; i++) { au.push_back((uint8_t)r.get(8)); if (!r.ok) return false; }
    if (!r.ok) return false;
    return !asc.empty() && !au.empty();
}

}}} // namespace dect2::drm::latm

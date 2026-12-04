// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// BGAN forward-bearer user data: the F80T4.5X-8B turbo code at its ten coding levels (L3 .. H6), connection PDUs, IPv4 carving and the pcap file.
// Known answers for the Annex C tables, block level round trips (clean and noisy), and the whole chain generator -> demodulator -> sink with noise,
// a frequency offset and a symbol clock error.
#include "dect2/bgan/bgan_data.h"
#include "dect2/bgan/bgan_demod.h"
#include "dect2/bgan/bgan_gen.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <random>
#include <set>
using namespace dect2; using namespace dect2::bgan;
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { std::printf("FAIL %d: ", __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); fails++; } } while (0)

static const int kFam = 3;                       // F80T45X
static const int kFirst = 5, kLast = 14;         // L3 .. H6: the ten published levels

// a valid IPv4 packet (UDP or TCP) with a payload of `pl` octets
static std::vector<uint8_t> makePacket(std::mt19937& rng, int pl, bool tcp, int id) {
    const size_t hl = 20, tl = tcp ? 20 : 8;
    std::vector<uint8_t> p(hl + tl + size_t(pl));
    p[0] = 0x45; p[2] = uint8_t(p.size() >> 8); p[3] = uint8_t(p.size()); p[4] = uint8_t(id >> 8); p[5] = uint8_t(id);
    p[8] = 64; p[9] = tcp ? 6 : 17;
    p[12] = 10; p[13] = 1; p[14] = uint8_t(rng()); p[15] = uint8_t(1 + rng() % 250);
    p[16] = 93; p[17] = 184; p[18] = 216; p[19] = uint8_t(1 + rng() % 250);
    uint32_t s = 0;
    for (size_t i = 0; i < hl; i += 2) s += uint32_t(p[i] << 8 | p[i + 1]);
    while (s >> 16) s = (s & 0xFFFF) + (s >> 16);
    p[10] = uint8_t(~s >> 8); p[11] = uint8_t(~s);
    p[hl] = uint8_t(1024 + rng() % 2000 >> 8); p[hl + 1] = uint8_t(rng());
    p[hl + 2] = 0x01; p[hl + 3] = tcp ? 0xBB : 0x35;          // 443 or 53
    if (!tcp) { p[hl + 4] = uint8_t((8 + pl) >> 8); p[hl + 5] = uint8_t(8 + pl); }
    else p[hl + 12] = 0x50;
    for (size_t i = hl + tl; i < p.size(); i++) p[i] = uint8_t(rng());
    return p;
}

static std::vector<std::vector<uint8_t>> makeSet(std::mt19937& rng, int n) {
    std::vector<std::vector<uint8_t>> v;
    static const int sizes[] = { 12, 120, 480, 900, 1300, 40, 700, 220 };
    for (int i = 0; i < n; i++) v.push_back(makePacket(rng, sizes[i % 8], i % 3 == 0, i + 1));
    return v;
}
static std::vector<uint8_t> concat(const std::vector<std::vector<uint8_t>>& v, int copies) {
    std::vector<uint8_t> o;
    for (int c = 0; c < copies; c++) for (const auto& p : v) o.insert(o.end(), p.begin(), p.end());
    return o;
}

// read a pcap back: link type and the packets
static bool readPcap(const std::string& bytes, uint32_t& link, std::vector<std::vector<uint8_t>>& pk) {
    if (bytes.size() < 24) return false;
    const uint8_t* b = reinterpret_cast<const uint8_t*>(bytes.data());
    auto u32 = [&](size_t o) { return uint32_t(b[o] | b[o + 1] << 8 | b[o + 2] << 16 | uint32_t(b[o + 3]) << 24); };
    if (u32(0) != 0xA1B2C3D4u) return false;
    link = u32(20);
    size_t o = 24;
    while (o + 16 <= bytes.size()) {
        const size_t n = u32(o + 8);
        if (u32(o + 12) != n || o + 16 + n > bytes.size()) return false;
        pk.emplace_back(b + o + 16, b + o + 16 + n);
        o += 16 + n;
    }
    return o == bytes.size();
}

static void tables() {
    // sizes of the ten blocks (data + 4 flush bits) and symbols, from the published Annex C.2 headers
    static const int N[10] = { 2004, 2324, 2668, 3004, 3444, 3844, 4228, 4644, 4924, 5124 };
    for (int s = kFirst; s <= kLast; s++) {
        const Table* t = table(kFam, s);
        CHECK(t != nullptr, "table %d missing", s);
        if (!t) continue;
        CHECK(t->N == N[s - kFirst] && t->bps == 4 && t->symbols == 1496, "level %s: N %d symbols %d", subtypeName(s), t->N, t->symbols);
        // interleaver: a permutation of 0..N-1
        std::vector<char> seen(size_t(t->N), 0);
        bool perm = true;
        for (int i = 0; i < t->N; i++) { if (t->perm[i] >= t->N || seen[t->perm[i]]) perm = false; else seen[t->perm[i]] = 1; }
        CHECK(perm, "level %s: interleaver is not a permutation", subtypeName(s));
        // puncturing map: all N data bits once, each parity bit at most once, nothing above 3N, and 5984 slots in all
        std::vector<int> used(size_t(3 * t->N), 0);
        for (int i = 0; i < t->symbols * t->bps; i++) { CHECK(t->map[i] < 3 * t->N, "map out of range"); used[t->map[i]]++; }
        int dataUsed = 0, pUsed = 0, qUsed = 0, dup = 0;
        for (int i = 0; i < 3 * t->N; i++) { if (used[i] > 1) dup++; if (used[i]) { if (i < t->N) dataUsed++; else if (i < 2 * t->N) pUsed++; else qUsed++; } }
        CHECK(dup == 0 && dataUsed == t->N, "level %s: map data %d dup %d", subtypeName(s), dataUsed, dup);
        CHECK(dataUsed + pUsed + qUsed == t->symbols * t->bps, "level %s: map bits %d", subtypeName(s), dataUsed + pUsed + qUsed);
        if (s == kFirst) CHECK(t->N - pUsed == 14, "L3: %d p bits punctured, expected 14", t->N - pUsed);   // Annex C.2 of F80T4.5XL3
    }
    // the code rate rises monotonically with the level
    double prev = 0;
    for (int s = kFirst; s <= kLast; s++) { const double r = double(table(kFam, s)->dataBits()) / (1496 * 4); CHECK(r > prev, "rate of %s", subtypeName(s)); prev = r; }
    // CRC: the PDU check of TS 102 744-3-1 clause 5.1.7 leaves 0xF0B8 over data plus its own CRC
    const uint8_t pdu[3] = { 0x0F, 0xAA, 0x55 };
    uint8_t w[5]; std::memcpy(w, pdu, 3);
    const uint16_t c = crcX25(pdu, 3);
    w[3] = uint8_t(c); w[4] = uint8_t(c >> 8);
    uint16_t r = 0xFFFF;
    for (uint8_t v : w) { r ^= v; for (int k = 0; k < 8; k++) r = (r & 1) ? uint16_t((r >> 1) ^ 0x8408) : uint16_t(r >> 1); }
    CHECK(r == 0xF0B8, "CRC residue %04X", r);
    // the IPv4 header checksum test refuses a flipped bit
    std::mt19937 rng(5);
    std::vector<uint8_t> p = makePacket(rng, 100, false, 1);
    CHECK(carveIpv4(p.data(), p.size()).size() == 1, "carve a good packet");
    p[13] ^= 0x10;
    CHECK(carveIpv4(p.data(), p.size()).empty(), "a corrupted header must not be carved");
}

// block level: build the blocks from the data stream, code them, optionally add noise, decode, compare, feed the sink
static void blockLevels(bool noisy) {
    std::mt19937 rng(noisy ? 11 : 12);
    std::normal_distribution<float> g(0, 1);
    TurboDecoder dec;
    for (int s = kFirst; s <= kLast; s++) {
        const Table* t = table(kFam, s);
        const auto set = makeSet(rng, 16);
        const std::vector<uint8_t> stream = concat(set, 1);
        size_t pos = 0;
        DataSink sink; sink.setEnabled(true);
        TxSig sig;
        int blocks = 0, exact = 0;
        while (pos < stream.size() && blocks < 64) {
            std::vector<uint8_t> in;
            buildBlock(sig, 100 + blocks, blocks == 0 ? 0 : 1, in, size_t(t->dataBytes()), &stream, &pos);
            std::vector<cf32> sy(size_t(t->symbols));
            encodeBlock(*t, Mod::Q16, in.data(), sy.data());
            std::vector<float> llr(size_t(t->symbols) * size_t(t->bps));
            const double rate = double(t->dataBits()) / (t->symbols * t->bps);
            // realistic: 4.5 dB above the Shannon limit of a 16-QAM link at this rate
            const double esn0 = noisy ? 10 * std::log10(std::pow(2.0, 2 * rate * 4 / 2) - 1) + 4.5 : 40.0;
            const float nv = float(std::pow(10.0, -esn0 / 10));
            for (int i = 0; i < t->symbols; i++) { cf32 y = sy[size_t(i)] + cf32(g(rng), g(rng)) * std::sqrt(nv / 2); softDemap(Mod::Q16, y, nv, &llr[size_t(i) * size_t(t->bps)]); }
            std::vector<uint8_t> out;
            dec.decode(*t, llr.data(), out, 8);
            if (out == in) exact++;
            sink.addBlock(0, out.data(), out.size(), blocks * 0.01);
            blocks++;
        }
        CHECK(pos == stream.size(), "level %s: the stream was not sent (%zu of %zu)", subtypeName(s), pos, stream.size());
        CHECK(exact == blocks, "level %s %s: %d of %d blocks bit-exact", subtypeName(s), noisy ? "noisy" : "clean", exact, blocks);
        if (noisy) { if (exact != blocks) continue; }
        CHECK(sink.packets() == set.size(), "level %s: %llu packets of %zu", subtypeName(s), (unsigned long long)sink.packets(), set.size());
        // pcap: written, read back, equal to what was sent
        uint32_t link = 0; std::vector<std::vector<uint8_t>> pk;
        CHECK(readPcap(sink.pcapBytes(), link, pk) && link == 101, "level %s: pcap does not parse", subtypeName(s));
        CHECK(pk == set, "level %s: pcap packets differ from the packets sent", subtypeName(s));
    }
}

static void fileRoundTrip() {
    std::mt19937 rng(21);
    const auto set = makeSet(rng, 8);
    const Table* t = table(kFam, 8);
    const std::vector<uint8_t> stream = concat(set, 1);
    size_t pos = 0;
    DataSink off, on; on.setEnabled(true);
    TxSig sig;
    int b = 0;
    while (pos < stream.size()) {
        std::vector<uint8_t> in;
        buildBlock(sig, b, b ? 1 : 0, in, size_t(t->dataBytes()), &stream, &pos);
        off.addBlock(0, in.data(), in.size(), 0);
        on.addBlock(0, in.data(), in.size(), 1.5 + b);
        b++;
    }
    CHECK(off.packets() == 0, "a disabled sink must keep nothing");
    const std::string path = "bgan_data_test.pcap";
    CHECK(on.savePcap(path) == int(set.size()), "savePcap count");
    std::ifstream f(path, std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    uint32_t link = 0; std::vector<std::vector<uint8_t>> pk;
    CHECK(readPcap(bytes, link, pk) && link == 101 && pk == set, "the saved pcap file reads back");
    std::remove(path.c_str());
    const std::string sum = on.summary();
    CHECK(sum.find("IPv4 packets") != std::string::npos && sum.find("UDP") != std::string::npos && sum.find("TCP") != std::string::npos, "summary: %s", sum.c_str());
    CHECK(sum.find("10.1.") != std::string::npos, "summary lists hosts");
}

// the whole chain: generator (real frame structure, coded data) -> demodulator -> sink
static void chain(int sub, double cn0, double offs, double ppm, uint32_t seed) {
    const int bi = 8;                                    // F80T4.5X-8B
    const Bearer& b = bearer(bi);
    std::mt19937 rng(seed * 7 + 3);
    const auto set = makeSet(rng, 24);
    const double fs = std::max(4.0 * b.symRate, 100000.0);
    GenConfig gc; gc.fs = fs; gc.bearer = bi; gc.subtype = sub; gc.offsetHz = offs; gc.clockPpm = ppm; gc.seed = seed;
    gc.sig.spotBeam = 77; gc.sig.beamType = 2;
    gc.data = concat(set, 60);
    Generator gen(gc);
    BearerDemod d; d.configure(fs, b.symRate);
    DataSink sink; sink.setEnabled(true);
    d.setDataSink(&sink, 1);
    std::mt19937 nr(seed * 113 + 9);
    std::normal_distribution<float> n(0, float(std::sqrt(fs * std::pow(10.0, -cn0 / 10) / 2)));
    const size_t chunk = size_t(fs * 0.02);
    std::vector<cf32> buf(chunk);
    for (int i = 0; i < 200; i++) {                       // 4 s
        std::fill(buf.begin(), buf.end(), cf32(0, 0));
        gen.generate(buf.data(), chunk);
        for (auto& v : buf) v += cf32(n(nr), n(nr));
        d.feed(buf.data(), chunk);
    }
    const std::string pc = sink.pcapBytes();
    uint32_t link = 0; std::vector<std::vector<uint8_t>> pk;
    CHECK(readPcap(pc, link, pk) && link == 101, "chain %s: pcap does not parse", subtypeName(sub));
    std::set<std::vector<uint8_t>> orig(set.begin(), set.end()), got;
    size_t foreign = 0;
    for (const auto& p : pk) { if (orig.count(p)) got.insert(p); else foreign++; }
    std::printf("chain F80T4.5X %s cn0 %.0f offset %.0f Hz: %s, %zu carved, %zu of %zu distinct, state %d frames %llu ok %llu\n", subtypeName(sub), cn0, offs, sink.summary().substr(0, 60).c_str(), pk.size(), got.size(), orig.size(), d.status().state, (unsigned long long)d.status().frames, (unsigned long long)d.status().blocksOk);
    CHECK(foreign == 0, "chain %s: %zu carved packets are not among the packets sent", subtypeName(sub), foreign);
    CHECK(got.size() * 10 >= orig.size() * 9, "chain %s: only %zu of %zu packets recovered", subtypeName(sub), got.size(), orig.size());
}

int main() {
    tables();
    blockLevels(false);
    blockLevels(true);
    fileRoundTrip();
    chain(5, 68, 3000, 2, 1);        // L3
    chain(8, 70, -2500, -3, 2);      // R
    chain(9, 72, 800, 1, 3);         // H1
    chain(14, 80, 4000, 2, 4);       // H6
    std::printf(fails ? "bgan data: %d FAILED\n" : "bgan data: all passed\n", fails);
    return fails ? 1 : 0;
}

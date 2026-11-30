// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// status() read from another thread while the decoder thread feeds the multiplex: every status() must equal one state the decoder published (no torn
// strings or half-updated groups), and the final state must match a single-threaded run. Run under ThreadSanitizer this also catches unlocked reads.
#include "dect2/fm/fm_subcarrier.h"
#include "dect2/common/stable_random.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <random>
#include <set>
#include <string>
#include <thread>
#include <vector>
using namespace dect2;
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: " __VA_ARGS__); printf("\n"); fails++; } } while (0)
static uint32_t crc(uint32_t d) { uint32_t r = d << 10; for (int i = 25; i >= 10; i--) if (r >> i & 1) r ^= 0x5B9u << (i - 10); return r & 0x3FF; }
static std::vector<int> bits(uint16_t seed, int groups) {
    static const uint32_t off[4] = {0x0FC, 0x198, 0x168, 0x1B4};
    std::vector<int> v; uint16_t c = seed;
    for (int g = 0; g < groups; g++) for (int b = 0; b < 4; b++) { c = (uint16_t)(c * 2053u + 13849u); uint32_t w = (uint32_t)c << 10 | (crc(c) ^ off[b]); for (int i = 25; i >= 0; i--) v.push_back(w >> i & 1); }
    return v;
}
struct Tx { double fHz; std::vector<int> b; int di = 0; double dev; };
static double bpskAt(const std::vector<int>& d, double t) {
    const double T = 1.0 / 1187.5; const double u = t / T; size_t k = (size_t)u; if (k >= d.size()) return 0;
    const double fr = u - (double)k; return (d[k] ? 1 : -1) * std::sin(2 * M_PI * fr);
}
static std::vector<int> diff(const std::vector<int>& b) { std::vector<int> d(b.size()); int p = 0; for (size_t i = 0; i < b.size(); i++) { p ^= b[i]; d[i] = p; } return d; }
// three RDS2 streams and a station's stereo + RDS multiplex, with light noise
static std::vector<float> mpx(const std::vector<Tx>& rds2, double fm, double secs) {
    std::vector<float> v((size_t)(secs * fm));
    std::mt19937 rng(11); dect2::normal_distribution<float> nd(0.f, 1.f);
    std::vector<std::vector<int>> ds; for (auto& t : rds2) ds.push_back(diff(t.b));
    for (size_t i = 0; i < v.size(); i++) {
        const double t = i / fm;
        double m = 0.45 * std::sin(2 * M_PI * 1000 * t) + 0.09 * std::cos(2 * M_PI * 19000 * t) + 0.2 * std::sin(2 * M_PI * 1500 * t) * std::cos(2 * M_PI * 38000 * t);
        for (size_t k = 0; k < rds2.size(); k++) m += rds2[k].dev * bpskAt(ds[k], t) * std::cos(2 * M_PI * rds2[k].fHz * t);
        v[i] = (float)m + 0.005f * nd(rng);
    }
    return v;
}
// one line per status: everything a viewer shows, so equal keys mean equal states
static std::string key(const FmSubcarrierStatus& st) {
    std::string k; char buf[160];
    for (int i = 0; i < 3; i++) {
        const Rds2Stream& r = st.rds2[i];
        snprintf(buf, sizeof buf, "%d|%.3f|%llu|%.1f|", r.synced, r.okPct, (unsigned long long)r.groups, r.carrierHz); k += buf;
        k += r.ps; k += '|'; k += r.rt; k += '|';
        for (const auto& g : r.lastGroups) { k += g; k += ','; }
        k += '#';
    }
    return k;
}
int main() {
    const double fm = 250000, secs = 8;
    const size_t blk = 4096;
    const double fr[3] = {66500, 71250, 76000};
    std::vector<Tx> rds2;
    for (int i = 0; i < 3; i++) rds2.push_back({fr[i], bits((uint16_t)(0x1234 + i), 120), 0, 2.0 / 75});
    const std::vector<float> v = mpx(rds2, fm, secs);

    // pass 1, one thread: every state the decoder publishes
    std::set<std::string> seen;
    size_t maxGroups = 0;
    FmSubcarriers ref; ref.configure(fm);
    seen.insert(key(ref.status()));
    for (size_t o = 0; o < v.size(); o += blk) {
        ref.feed(v.data() + o, std::min(blk, v.size() - o));
        const FmSubcarrierStatus st = ref.status();
        seen.insert(key(st));
        for (const auto& r : st.rds2) maxGroups = std::max<size_t>(maxGroups, (size_t)r.groups);
    }
    CHECK(maxGroups > 40, "the signal decoded only %zu groups, the race test would prove nothing", maxGroups);

    // pass 2: this thread feeds, another thread reads status() until the feed ends
    FmSubcarriers f; f.configure(fm);
    std::atomic<bool> done{false};
    size_t reads = 0, bad = 0;
    std::string firstBad;
    std::thread reader([&] {
        while (!done.load()) {
            const std::string k = key(f.status());
            reads++;
            if (!seen.count(k)) { if (bad == 0) firstBad = k; bad++; }
        }
    });
    for (size_t o = 0; o < v.size(); o += blk) f.feed(v.data() + o, std::min(blk, v.size() - o));
    done = true;
    reader.join();
    printf("status() reads during feed: %zu, states not seen in the single-threaded run: %zu\n", reads, bad);
    CHECK(reads > 0, "the reader never ran");
    CHECK(bad == 0, "torn or unknown status: %.200s", firstBad.c_str());
    CHECK(key(f.status()) == key(ref.status()), "final state differs from the single-threaded run");

    printf(fails ? "fm rds2 lock FAILED\n" : "fm rds2 lock passed\n");
    return fails ? 1 : 0;
}

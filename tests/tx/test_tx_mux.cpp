// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// #454: the multi-programme mux of the TV transmitters, through the real chain: TxRequest -> makeTxGenerator -> IQ at the radio's rate -> receiver -> transport stream.
// PAT / SDT carry every programme, and the stream's own clock (PCR) runs at the speed of the signal: the padding must fit the channel's real net bit rate.
#include "dect2/dtmb/dtmb_rx.h"
#include "dect2/t2/t2gen.h"
#include "dect2/tv/demo_ts.h"
#include "dect2/tx/tx.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>
#include "../common/test_util.h"
using namespace dect2;

struct TsStats { std::map<int, int> pmtPid; std::set<int> pmtSeen; std::map<int, int> lastCc; uint64_t ccBad = 0; std::set<int> programmes; std::set<std::string> names; std::map<int, uint64_t> pids; std::map<int, std::string> vid; double pcrSec = 0; uint64_t packets = 0; };

static void parseSections(const uint8_t* p, TsStats& s) {
    const int pid = ((p[1] & 0x1F) << 8) | p[2];
    const bool isPmt = (p[1] & 0x40) && pid != 0 && pid != 0x11 && s.pmtPid.size() && [&] { for (auto& kv : s.pmtPid) if (kv.second == pid) return true; return false; }();
    if (!(p[1] & 0x40) || (pid != 0 && pid != 0x11 && !isPmt)) return;
    const uint8_t* q = p + 4 + (p[3] & 0x20 ? 1 + p[4] : 0);
    q += 1 + q[0];
    const int len = ((q[1] & 15) << 8) | q[2];
    if (q + 3 + len > p + 188) return;
    if (pid == 0 && q[0] == 0) { for (int i = 8; i + 4 <= 3 + len - 4; i += 4) { const int n = (q[i] << 8) | q[i + 1]; if (n) { s.programmes.insert(n); s.pmtPid[n] = ((q[i + 2] & 0x1F) << 8) | q[i + 3]; } } }
    if (isPmt && q[0] == 2) s.pmtSeen.insert((q[3] << 8) | q[4]);
    if (pid == 0x11 && q[0] == 0x42) {
        for (int i = 11; i + 5 <= 3 + len - 4;) {
            const int dl = ((q[i + 3] & 15) << 8) | q[i + 4];
            for (int d = i + 5; d + 2 <= i + 5 + dl; d += 2 + q[d + 1]) if (q[d] == 0x48) { const int pl = q[d + 3]; s.names.insert(std::string((const char*)q + d + 5 + pl, q[d + 4 + pl])); }
            i += 5 + dl;
        }
    }
}

static TsStats runDtmb(int mapOpt, int rateOpt, double seconds, const std::vector<DemoTsService>* mux = nullptr) {
    const TxModeSpec* m = txModeById("dtmb");
    TxRequest r; r.modeId = "dtmb"; r.serviceId = 100;
    DemoTsService a; a.name = "Programme A"; DemoTsService b; b.name = "Programme B"; b.picture = 1;
    r.mux = {a, b};
    if (mux) r.mux = *mux;
    r.synth.modeOpt[1] = mapOpt; r.synth.modeOpt[2] = rateOpt;
    TsStats st;
    const double fs = 10e6;
    std::string err;
    auto g = makeTxGenerator(*m, r, fs, err);
    CHECK(g, "generator: %s", err.c_str());
    if (!g) return st;
    DtmbReceiver rx;
    rx.configure(fs, 8.0);
    rx.setLossless(true);   // generated faster than real time: a busy machine must not make the decoder drop words
    int64_t firstPcr = -1, lastPcr = -1; int pcrPid = -1;
    rx.setPacketCallback([&](const uint8_t* p, size_t n, double) {
        for (size_t i = 0; i < n; i++) {
            const uint8_t* k = p + i * 188; st.packets++;
            const int pid = ((k[1] & 0x1F) << 8) | k[2]; st.pids[pid]++;
            parseSections(k, st);
            if ((pid == 0x100 || pid == 0x110) && (k[3] & 0x10) && st.vid[pid].size() < 400000) { const int off = 4 + ((k[3] & 0x20) ? 1 + k[4] : 0); if (off < 188) st.vid[pid].append((const char*)k + off, 188 - off); }
            if (pid != 0x1FFF && (k[3] & 0x10)) {
                const int cc = k[3] & 15; auto it = st.lastCc.find(pid);
                if (it != st.lastCc.end() && cc != it->second && cc != ((it->second + 1) & 15)) st.ccBad++;
                st.lastCc[pid] = cc;
            }
            if ((k[3] & 0x20) && k[4] >= 7 && (k[5] & 0x10)) {
                if (pcrPid < 0) pcrPid = pid;
                if (pid == pcrPid) { const int64_t c = ((int64_t)k[6] << 25) | (k[7] << 17) | (k[8] << 9) | (k[9] << 1) | (k[10] >> 7); if (firstPcr < 0) firstPcr = c; lastPcr = c; }
            }
        }
    });
    std::vector<cf32> buf(1 << 16);
    for (double t = 0; t < seconds; t += buf.size() / fs) { g->generate(buf.data(), buf.size()); rx.feed(buf.data(), buf.size()); }
    if (firstPcr >= 0) st.pcrSec = (double)(lastPcr - firstPcr) / 90000.0;
    return st;
}

static void t2Rate(int plpMod, int plpCod) {   // the bit rate the generator reports is the number of packets it really takes
    TxParams tp; tp.payload = true; tp.plpMod = plpMod; tp.plpCod = plpCod;
    uint64_t pulled = 0;
    tp.tsSource = [&](uint8_t* p) { memset(p, 0, 188); p[0] = 0x47; pulled++; };
    T2Generator g(tp);
    const double native = 64e6 / 7;
    std::vector<cf32> f;
    size_t samples = 0;
    for (int i = 0; i < 20; i++) { g.nextFrame(f); samples += f.size(); }
    const double real = (double)pulled * 1504.0 / ((double)samples / native);
    printf("T2 mod %d cod %d: %.3f Mbit/s reported, %.3f taken\n", plpMod, plpCod, g.tsBitrate(native) / 1e6, real / 1e6);
    CHECK(std::fabs(g.tsBitrate(native) - real) < 0.02 * real, "T2 bit rate %.0f, packets taken at %.0f", g.tsBitrate(native), real);
    CHECK(std::fabs(g.tsBitrate(native) - 24e6) > 1e6 || plpMod == 3, "this PLP is not the 24 Mbit/s the old code assumed");
}

// the MPEG-2 sequence header (00 00 01 B3) carries the picture size: 12 bits wide, 12 bits high
static bool seqSize(const std::string& v, int& w, int& h) {
    for (size_t i = 0; i + 7 < v.size(); i++)
        if ((uint8_t)v[i] == 0 && (uint8_t)v[i + 1] == 0 && (uint8_t)v[i + 2] == 1 && (uint8_t)v[i + 3] == 0xB3) { w = ((uint8_t)v[i + 4] << 4) | ((uint8_t)v[i + 5] >> 4); h = (((uint8_t)v[i + 5] & 15) << 8) | (uint8_t)v[i + 6]; return true; }
    return false;
}

static void encodeBudget() {   // #458: the bit rate split and the overflow check
    std::vector<MuxEncode> e(3);
    e[0].videoKbps = 3000; e[1].videoKbps = -1; e[2].videoKbps = -1; e[2].audioKbps = 192;
    auto v = muxResolveVideoKbps(10e6, e);
    CHECK(v[0] == 3000 && v[1] == v[2] && v[1] > 2000 && v[1] < 3200, "auto share %d %d", v[1], v[2]);
    const MuxBudget fit = muxBudget(10e6, e);
    CHECK(!fit.over && fit.needBps <= fit.capBps + 1000, "auto fills the channel without overflow: %.0f of %.0f", fit.needBps, fit.capBps);
    e[0].videoKbps = 9000;
    CHECK(muxBudget(10e6, e).over, "9 Mbit/s video plus two more programmes overflows a 10 Mbit/s channel");
    CHECK(MuxEncode().isDefault() && muxAudioKbps(0) == 128 && muxAudioKbps(100) == 96 && muxAudioKbps(999) == 384, "audio rates snap to MP2 rates");
    int w, h; muxResolution(2, w, h); CHECK(w == 1280 && h == 720, "720p");
}

// #458: ATSC 1.0 (8-VSB) carries MPEG-2 video only; the other standards and codecs are not flagged
static void atscCodecs() {
    CHECK(!muxCodecNotCarried(true, 0), "ATSC 1.0 with MPEG-2 is carried");
    CHECK(muxCodecNotCarried(true, 1) && muxCodecNotCarried(true, 2), "ATSC 1.0 flags H.264 and HEVC");
    CHECK(!muxCodecNotCarried(false, 1) && !muxCodecNotCarried(false, 2), "other standards are not flagged");
}

static void differentResolutions() {
    DemoTsService a; a.name = "HD"; a.enc.res = 2; a.enc.videoKbps = 1500;
    DemoTsService b; b.name = "SD"; b.picture = 1; b.enc.res = 3; b.enc.audioKbps = 64;
    std::vector<DemoTsService> mux = {a, b};
    TsStats s = runDtmb(2, 2, 6.0, &mux);
    int w = 0, h = 0, w2 = 0, h2 = 0;
    CHECK(seqSize(s.vid[0x100], w, h) && w == 1280 && h == 720, "programme A decoded back at %dx%d, wanted 1280x720", w, h);
    CHECK(seqSize(s.vid[0x110], w2, h2) && w2 == 720 && h2 == 576, "programme B decoded back at %dx%d, wanted 720x576", w2, h2);
    CHECK(s.ccBad == 0, "%llu continuity counter jumps", (unsigned long long)s.ccBad);
}

int main() {
    encodeBudget();
    atscCodecs();
    differentResolutions();
    // QPSK 0.4 carries about 5.4 Mbit/s: with the old fixed 20 Mbit/s padding the PCR ran at a fifth of the signal
    for (int k = 0; k < 3; k++) {
        const int maps[3] = {0, 3, 2}, rates[3] = {0, 1, 2};
        const double dur = 6.0;
        TsStats s = runDtmb(maps[k], rates[k], dur);
        printf("DTMB map %d rate %d:", maps[k], rates[k]);
        for (int p : s.programmes) printf(" %d", p);
        for (auto& n : s.names) printf(" [%s]", n.c_str());
        printf(", %llu packets, PCR span %.2f s of %.1f s\n", (unsigned long long)s.packets, s.pcrSec, dur);
        CHECK(s.programmes.size() == 2 && s.programmes.count(100) && s.programmes.count(101), "both programmes in the PAT");
        CHECK(s.names.count("Programme A") && s.names.count("Programme B"), "both names in the SDT");
        CHECK(s.pmtPid.size() == 2, "PAT lists two PMT PIDs");
        { std::set<int> u; for (auto& kv : s.pmtPid) u.insert(kv.second); CHECK(u.size() == 2, "the two PMTs sit on distinct PIDs");
          for (int pp : u) CHECK(pp != 0 && pp != 0x11 && pp != 0x100 && pp != 0x101 && pp != 0x110 && pp != 0x111, "PMT PID %d collides with another PID", pp); }
        CHECK(s.pmtSeen.size() == 2 && s.pmtSeen.count(100) && s.pmtSeen.count(101), "a PMT for each programme was received");
        CHECK(s.ccBad == 0, "%llu continuity counter jumps", (unsigned long long)s.ccBad);
        CHECK(s.pids.count(0x100) && s.pids.count(0x101) && s.pids.count(0x110) && s.pids.count(0x111), "video and audio PIDs of both");
        CHECK(s.pcrSec > 0.85 * (dur - 1.2) && s.pcrSec < 1.02 * dur, "PCR span %.2f s in %.1f s of signal: wrong speed", s.pcrSec, dur);
    }
    t2Rate(2, 2); t2Rate(0, 0); t2Rate(1, 3);
    return testSummary("tx_mux");
}

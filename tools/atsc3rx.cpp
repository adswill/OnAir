// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// atsc3rx: decodes an ATSC 3.0 IQ recording to a transport stream and prints what it found (services, statistics). For checking recordings
// and the receiver without the GUI.
//   atsc3rx recording.cs8 --rate 10e6 [--format cs8|cu8|cs16|cf32] [--out out.ts] [--service id] [--all-plps] [--guide] [--guide-only]
#include "dect2/atsc3/atsc3_sync.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <string>
#include <thread>

using namespace dect2;
using namespace dect2::atsc3;

int main(int argc, char** argv) {
    std::string path, out, format = "cs8";
    double rate = 10e6;
    int service = -1;
    bool allPlps = false;
    bool guide = false, guideOnly = false;   // --guide-only: as a channel scan does it, no service played, only the signalling and guide PLPs
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto val = [&]() { return i + 1 < argc ? std::string(argv[++i]) : std::string(); };
        if (a == "--rate") rate = atof(val().c_str()); else if (a == "--format") format = val(); else if (a == "--out") out = val();
        else if (a == "--service") service = atoi(val().c_str()); else if (a == "--all-plps") allPlps = true; else if (a == "--guide") guide = true; else if (a == "--guide-only") guide = guideOnly = true; else if (a[0] != '-') path = a;
        else { printf("unknown option %s\n", a.c_str()); return 1; }
    }
    if (path.empty()) { printf("usage: atsc3rx recording --rate 10e6 [--format cs8|cu8|cs16|cf32] [--out out.ts] [--service id] [--all-plps] [--guide] [--guide-only]\n"); return 1; }
    std::ifstream f(path, std::ios::binary);
    if (!f) { printf("cannot open %s\n", path.c_str()); return 1; }
    Atsc3Receiver rx;
    rx.setDecodeAllPlps(allPlps);
    if (guideOnly) rx.setGuideOnly(true);
    else if (service >= 0) rx.selectService(service);
    std::vector<uint8_t> ts;
    std::thread reader([&] { uint8_t buf[8192]; for (;;) { int k = rx.readTs(buf, sizeof buf); if (k <= 0) break; ts.insert(ts.end(), buf, buf + k); } });
    Atsc3Sync sync(rate, &rx);
    sync.setThreads(getenv("ATSC3_THREADS") ? atoi(getenv("ATSC3_THREADS")) : 4);
    const size_t block = 1 << 18;
    const size_t bps = format == "cf32" ? 8 : format == "cs16" ? 4 : 2;   // bytes per sample
    std::vector<unsigned char> raw(block * bps);
    std::vector<cf32> x(block);
    long total = 0;
    auto t0 = std::chrono::steady_clock::now();
    bool pickedService = service >= 0 || guideOnly;
    size_t guideSeen = 0;
    while (f) {
        f.read((char*)raw.data(), (std::streamsize)raw.size());
        size_t got = (size_t)f.gcount() / bps;
        if (!got) break;
        for (size_t i = 0; i < got; i++) {
            if (format == "cf32") { float re, im; memcpy(&re, &raw[i * 8], 4); memcpy(&im, &raw[i * 8 + 4], 4); x[i] = cf32(re, im); }
            else if (format == "cs16") { int16_t re, im; memcpy(&re, &raw[i * 4], 2); memcpy(&im, &raw[i * 4 + 2], 2); x[i] = cf32(re / 32768.f, im / 32768.f); }
            else if (format == "cu8") x[i] = cf32(((int)raw[2 * i] - 127.5f) / 127.5f, ((int)raw[2 * i + 1] - 127.5f) / 127.5f);
            else x[i] = cf32((int8_t)raw[2 * i] / 127.f, (int8_t)raw[2 * i + 1] / 127.f);
        }
        sync.push(x.data(), got);
        total += (long)got;
        if (guide) {   // how the guide fills, against the signal time read so far (the decoder runs a little behind the reader)
            const size_t nf = rx.guideFragments();
            if (nf != guideSeen) { guideSeen = nf; printf("guide: %zu fragments after %.1f s of signal%s\n", nf, total / rate, rx.guideComplete() ? " (complete)" : ""); }
        }
        if (!pickedService) {   // the first video service
            for (auto& s : rx.services()) if (s.category == 1 && !s.hidden) { rx.selectService(s.serviceId); pickedService = true; break; }
        }
    }
    sync.flush();
    double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    for (int i = 0; i < 60 && !guideOnly; i++) { std::this_thread::sleep_for(std::chrono::milliseconds(50)); size_t a = ts.size(); std::this_thread::sleep_for(std::chrono::milliseconds(50)); if (a == ts.size() && a > 0) break; }
    rx.stop();
    reader.join();
    auto ss = sync.stats();
    auto rs = rx.stats();
    printf("read %.2f s of signal in %.1f s (%.1fx real time)\n", total / rate, secs, total / rate / std::max(1e-9, secs));
    printf("synchronisation: %ld bootstraps, %ld frames decoded, carrier offset %.1f Hz\n", ss.bootstraps, ss.frames, ss.cfoHz);
    printf("CPU time: bootstrap search %.1f s, frame cut and resampling %.1f s (includes the decode below), frame decoding %.1f s\n", ss.secSearch, ss.secCut, ss.secDecode);
    auto fi = rx.frameInfo();
    if (fi.valid) {
        printf("last frame: FFT %d, guard %d, %d symbols, %d preamble symbols\n", fi.fftSize, fi.guard, fi.symbols, fi.preambleSymbols);
        if (fi.snrValid) printf("  SNR %.1f dB (data cells, from the pilots)\n", fi.snrDb);
        for (auto& p : fi.plps) printf("  PLP %d: %d bits/cell, rate %d/15, %d-bit LDPC, %s\n", p.id, p.bitsPerCell, p.rate15, p.nInner, p.leftOut ? "left out (not needed by the service)" : ("blocks " + std::to_string(p.blocks) + " ok " + std::to_string(p.blocksOk)).c_str());
    }
    printf("physical layer: %ld baseband packets (%ld bad), %ld frames failed\n", rs.bbPackets, rs.bbBad, rs.framesFailed);
    printf("link layer: %ld ALP packets (%ld IP, %ld signaling, %ld compressed IP, %ld TS), %ld UDP datagrams, %ld service list tables, %ld ROUTE objects\n",
           rs.alpPackets, rs.alpIp, rs.alpSignaling, rs.alpCompressedIp, rs.alpTs, rs.udp, rs.llsTables, rs.routeObjects);
    for (auto& s : rx.services())
        printf("service %d: %d.%d  %s  category %d  %s\n", s.serviceId, s.majorChannel, s.minorChannel, s.shortName.c_str(), s.category, s.slsProtocol == 1 ? "ROUTE" : s.slsProtocol == 2 ? "MMTP" : "unknown protocol");
    printf("PLP selection: %ld PLP-frames left out, %ld switches to the service's PLPs, %ld back to every PLP\n", rs.plpsLeftOut, rs.plpSelections, rs.plpRelearns);
    if (guide) {   // the programme guide (ESG): programmes per service, the first few of each
        const auto g = rx.guide();
        printf("guide: %zu fragments, %zu services with programmes\n", rx.guideFragments(), g.size());
        for (const auto& kv : g) {
            printf("  service %d: %zu programmes\n", kv.first, kv.second.size());
            for (size_t i = 0; i < kv.second.size() && i < 4; i++) {
                const EpgEvent& e = kv.second[i];
                char tb[32];
                const time_t t = (time_t)e.start;
                strftime(tb, sizeof tb, "%Y-%m-%d %H:%M", gmtime(&t));
                printf("    %s UTC  %3d min  %s\n", tb, e.duration / 60, e.title.c_str());
            }
        }
    }
    printf("transport stream: %zu bytes\n", ts.size());
    if (!out.empty()) { std::ofstream o(out, std::ios::binary); o.write((const char*)ts.data(), (std::streamsize)ts.size()); printf("written to %s\n", out.c_str()); }
    return ts.empty() && !guideOnly ? 2 : 0;
}

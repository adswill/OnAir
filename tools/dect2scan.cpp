// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Command-line channel scanner:  dect2scan [--from MHz] [--to MHz] [--step MHz] [--bw MHz] [--quick] [--lna dB] [--vga dB] [--amp]
//                                          [--atsc3] [--device NAME] [--antenna NAME] [--autogain] [--gain dB] [--lock seconds]
// --atsc3: ATSC 3.0 on the 6 MHz raster; with the services (not --quick), the SLT's services and the programme guide of each multiplex.
#include "dect2/engine/scanner.h"
#include "dect2/source/device_pick.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <string>
using namespace dect2;
int main(int argc, char** argv) {
    ScanConfig c;
    std::string device, antenna;
    double gain = -1;   // --gain: the radio's overall gain in dB (a SoapySDR or native radio), instead of 60 % of its range
    c.tune.lnaDb = 32; c.tune.vgaDb = 34; c.tune.ampOn = false;   // the amp is off unless the user asks for it (--amp): it can be damaged by strong signals
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto nx = [&]() { return i + 1 < argc ? atof(argv[++i]) : 0.0; };
        if (a == "--from") c.startMHz = nx(); else if (a == "--to") c.stopMHz = nx(); else if (a == "--step") c.stepMHz = nx();
        else if (a == "--bw") { c.bwMhz = nx(); c.autoBandwidth = false; } else if (a == "--quick") c.identifyServices = false;
        else if (a == "--lna") c.tune.lnaDb = (int)nx(); else if (a == "--vga") c.tune.vgaDb = (int)nx(); else if (a == "--noamp") c.tune.ampOn = false; else if (a == "--amp") c.tune.ampOn = true;
        else if (a == "--occ") c.occupancyDb = nx();
        else if (a == "--atsc3") { c.atsc3 = true; c.autoBandwidth = false; if (c.stepMHz == 8) c.stepMHz = 6; }
        else if (a == "--autogain") c.autoGain = true;
        else if (a == "--gain") gain = nx();
        else if (a == "--lock") c.lockTimeoutSec = nx();
        else if (a == "--device" && i + 1 < argc) device = argv[++i];
        else if (a == "--antenna" && i + 1 < argc) antenna = argv[++i];
    }
    std::string err;
    auto list = listRadios(err);
    if (list.empty()) { fprintf(stderr, "no radio found (HackRF or SoapySDR)\n"); return 1; }
    int di = 0;
    if (!device.empty() || !antenna.empty()) {
        di = pickDevice(list, device, antenna, err);
        if (di < 0) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
    }
    const DeviceInfo& dev = list[(size_t)di];
    if (dev.isGeneric()) {
        if (dev.maxRateHz > 0) c.tune.sampleRate = std::min(c.tune.sampleRate, dev.maxRateHz);
        c.tune.gainDb = gain >= 0 ? gain : std::max(dev.gainMinDb, dev.gainMaxDb * 0.6);
        fprintf(stderr, "radio: %s, gain %.0f dB (range %.0f to %.0f)\n", dev.name.c_str(), c.tune.gainDb, dev.gainMinDb, dev.gainMaxDb);
    }
    Scanner s;
    if (!s.start(dev, c, err)) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
    size_t shown = 0;
    while (s.progress().running) {
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        auto r = s.results();
        for (; shown < r.size(); shown++) {
            auto& x = r[shown];
            printf("%7.1f MHz  level %6.1f dBFS  occ %+5.1f dB  %-9s", x.freqMHz, x.levelDbfs, x.occupancyDb, x.t2 ? x.standard.c_str() : x.occupied ? "signal" : "empty");
            if (x.t2) printf("  %s  SNR %.1f dB  %s  net 0x%04X \"%s\"", x.mode.c_str(), x.snrDb, x.plpInfo.c_str(), x.networkId, x.networkName.c_str());
            else if (x.occupied) printf("  %s", x.note.c_str());
            printf("\n");
            for (auto& sv : x.services) printf("            %s\n", sv.c_str());
            if (x.t2 && x.standard == "ATSC 3.0" && c.identifyServices) {
                for (const ScanGuide& g : s.guides()) {
                    if (g.freqMHz != x.freqMHz) continue;
                    size_t progs = 0;
                    if (g.guide) for (auto& kv : *g.guide) progs += kv.second.size();
                    printf("            guide: %zu services, %zu programmes, read in %.1f s\n", g.guide ? g.guide->size() : (size_t)0, progs, g.seconds);
                }
            }
            fflush(stdout);
        }
    }
    return 0;
}

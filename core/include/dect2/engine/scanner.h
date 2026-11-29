// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Channel scanner: steps through a frequency range, rejects empty channels from the spectrum, then tries to lock a
// DVB-T2 signal (P1 -> L1) and optionally reads the service list.
#pragma once
#include "engine.h"
#include <atomic>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <memory>

namespace dect2 {

struct ScanConfig {
    double startMHz = 474, stopMHz = 858, stepMHz = 8;
    double bwMhz = 8;
    bool atsc = false;             // scan for ATSC 8-VSB (6 MHz channels, centre frequencies of the US/Korea raster)
    bool isdbt = false;            // scan for ISDB-T (6 MHz channels, 13 segments)
    bool atsc3 = false;            // scan for ATSC 3.0 (6 MHz channels on the same raster as ATSC; locks when the bootstrap and L1 decode)
    bool dtmb = false;             // scan for DTMB (8 MHz channels; locks when the frame header is tracked and the system information decoded)
    bool autoBandwidth = true;     // measure the width of each signal found and decode it with the matching channel bandwidth
    bool identifyServices = true;
    double occupancyDb = 5.0;      // in-band power must exceed the out-of-band floor by this much
    double lockTimeoutSec = 5.0;   // time allowed to lock (the receiver alternates DVB-T2 and DVB-T searches)
    double serviceTimeoutSec = 9;  // time allowed to read the service list (identify = true)
    // ATSC 3.0: the service list comes from the SLT and the programme guide (ESG) is collected with it. The scan's receiver plays nothing
    // and decodes only the PLPs of the signalling and the guide, so a multiplex costs little more than the guide's repetition period.
    double guideTimeoutSec = 30;   // the most a multiplex may take for its guide (it ends as soon as the guide is whole)
    TuneSettings tune;             // gain / amp / filter settings
    bool autoGain = false;         // re-optimise the gain on every occupied channel before locking (dect2::ag::autogainRun, docs/AUTOGAIN.md);
                                   // the amp and the antenna power stay as they are
    double autoGainSec = 12;       // the most it may take per channel
    // Tests only: with this set, the built-in test signal stands in for the radio. It is called before every channel with the
    // centre frequency (MHz) and may change tune.synth, so that one channel carries a signal and the others stay empty.
    std::function<void(double, TuneSettings&)> testTune;
};

struct ScanResult {
    double freqMHz = 0, bwMhz = 8;
    double levelDbfs = -120;       // mean in-band power per bin (dBFS)
    double occupancyDb = 0;        // in-band minus out-of-band floor
    bool occupied = false;
    bool t2 = false;               // a DVB-T2 or DVB-T signal was locked (see `standard`)
    bool seen = false;             // the scanned standard is there: locked (t2), or only its preamble found, too weak to decode
                                   // (a signal of another kind leaves it false: the scan tab does not list those)
    std::string standard = "DVB-T2"; // "DVB-T2" or "DVB-T"
    bool l1post = false;
    std::string note;
    std::string mode;              // e.g. "T2-Base SISO 32K 1/8 PP8 ext"
    std::string plpInfo;           // e.g. "64-QAM 2/3 rotated, 1 PLP"
    float snrDb = 0;
    int cellId = 0, networkId = 0;
    std::string networkName;
    std::vector<std::string> services;
    std::vector<std::string> unsupported; // modes found that the receiver cannot decode (MISO, TI type 1, sub-slicing, ...)
    double muxKbps = 0;
    double fecGood = 0;            // fraction of FEC blocks decoded
    double gainDb = -1000;         // the gain the scan used on this channel (ScanConfig::autoGain; -1000: the toolbar's)
};

// What an ATSC 3.0 scan read on a multiplex besides ScanResult (which is saved field by field, results_fields.h, and stays as it is): the
// broadcast stream id, the services of the SLT and the programme guide per SLT service id (null: the multiplex sent none in time).
struct ScanGuide {
    double freqMHz = 0;
    int bsid = 0;
    std::vector<atsc3::SltService> services;
    std::shared_ptr<const std::map<int, std::vector<EpgEvent>>> guide;
    double seconds = 0;            // how long the service list and the guide took
};

struct ScanProgress {
    bool running = false;
    int index = 0, total = 0;
    double currentMHz = 0;
    std::string phase;
};

class Scanner {
public:
    Scanner();
    ~Scanner();
    // Whether this radio can scan with these settings (so the caller can find out before stopping the receiver).
    static bool check(const DeviceInfo& dev, const ScanConfig& cfg, std::string& err);
    bool start(const DeviceInfo& dev, const ScanConfig& cfg, std::string& err);
    void stop();
    ScanProgress progress() const;
    std::vector<ScanResult> results() const;
    std::vector<ScanGuide> guides() const;        // ATSC 3.0 multiplexes of this scan, in the order found
    void setResults(std::vector<ScanResult> r);   // restore persisted scan results (not while a scan runs)
    static std::vector<double> channels(const ScanConfig& cfg);

private:
    void run();
    bool sleepOrCancel(double seconds);
    mutable std::mutex mu_;
    std::vector<ScanResult> results_;
    std::vector<ScanGuide> guides_;
    ScanProgress prog_;
    ScanConfig cfg_;
    DeviceInfo dev_;
    std::thread th_;
    std::atomic<bool> cancel_{false};
    std::unique_ptr<Engine> eng_;
};

} // namespace dect2

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The Signal Hound driver (source_signalhound.cpp) against the fake of the three APIs (signalhound_fake.cpp), once for each family
// (BB60, SP145, SM200): a device in use elsewhere, the list, the rate steps, the reference level and the sample scale, the order of
// I and Q, retunes and a new rate (the stream ended and started again), the reference input, a stop that keeps the device open, a
// reference level the device refuses, a stream that does not start, an unplug, and a second source for the same device.
// With "one" as the second argument only bb_api is there: the other two families are simply not listed.
// Never touches a real device. The fake behaves as the API manuals say and as the BB60D that was measured (docs/SIGNAL-HOUND.md).
#include "../../core/src/source/native_common.h"
#include <filesystem>
#include <iostream>
using namespace dect2;

namespace dect2 { namespace native {
void listSignalHound(std::vector<DeviceInfo>& out);
std::unique_ptr<IqSource> makeSignalHound(const DeviceInfo& d);
} }

static int failures = 0;
static constexpr double kPi = 3.14159265358979323846;
#define CHECK(c) do { if (!(c)) { std::cerr << "FAIL line " << __LINE__ << " (" << fam << "): " #c << '\n'; ++failures; } } while (0)

static double (*numFn)(const char*) = nullptr;
static void (*setFn)(const char*, double) = nullptr;

static bool approx(double a, double b, double tol) { return std::fabs(a - b) <= tol; }

// waits for fresh samples (the ring emptied first, then 150 ms), returns the mean magnitude and the mean phase step of the last 4096
static bool tone(IqRing& ring, double& mag, double& step) {
    std::vector<cf32> b(1 << 20);
    while (ring.read(b.data(), b.size())) {}
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    size_t got = 0;
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (got < 8192 && std::chrono::steady_clock::now() < end) {
        got += ring.read(b.data() + got, b.size() - got);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    if (got < 8192) return false;
    const cf32* x = b.data() + got - 4096;
    double m = 0; std::complex<double> s = 0;
    for (int k = 0; k < 4096; k++) {
        m += std::abs(x[k]);
        if (k) s += std::complex<double>(x[k]) * std::conj(std::complex<double>(x[k - 1]));
    }
    mag = m / 4096;
    step = std::arg(s);
    return true;
}

struct Family {
    const char* fam;        // "bb", "sp", "sm"
    const char* model;      // of the first device
    const char* model2;     // of the second
    int serial;             // of the first device
    double base;            // the full rate
    int steps;
    double minHz, maxHz, maxHz2;
    double bw2M;            // the bandwidth asked for with the rate for 2 Msps (1/16 of the full rate)
};

static void family(const Family& f, const std::vector<DeviceInfo>& all) {
    const char* fam = f.fam;
    const std::string p = std::string(fam) + ".";
    auto num = [&](const char* k) { return numFn((p + k).c_str()); };
    auto setv = [&](const char* k, double v) { setFn((p + k).c_str(), v); };
    const std::string serial = std::to_string(f.serial), args = std::string(fam) + "|" + f.model + "|" + serial;

    // ---- the list: one device of this family, its rates and frequency range, nothing opened for it
    const DeviceInfo* found = nullptr;
    int mine = 0;
    for (const auto& d : all) if (d.nativeArgs.rfind(p.substr(0, 2) + "|", 0) == 0) { mine++; found = &d; }
    CHECK(mine == 1 && found);
    if (!found) return;
    const DeviceInfo dev = *found;
    CHECK(dev.board == "signalhound" && dev.kind == DeviceInfo::Native && dev.serial == serial && dev.nativeArgs == args);
    CHECK(dev.name == std::string("Signal Hound ") + f.model + " " + serial + " (experimental)");
    CHECK(dev.maxRateHz == f.base && dev.minRateHz == f.base / double(1 << (f.steps - 1)) && dev.minFreqHz == f.minHz && dev.maxFreqHz == f.maxHz && !dev.canTransmit);
    CHECK(dev.gainMinDb == 0 && dev.gainMaxDb == 60 && dev.settings.size() == 2);
    CHECK(num("open") == 0);
    for (const char* badArgs : {"nonsense", "xx|BB60D|1", "bb|BB60D|", "bb||5", "bb|BB60D|12a"}) {
        DeviceInfo bad = dev;
        bad.nativeArgs = badArgs;
        CHECK(native::makeSignalHound(bad) == nullptr);
    }

    IqRing ring(1 << 22);
    std::string err;
    TuneSettings t;
    t.centerHz = 100e6; t.sampleRate = 2e6; t.gainDb = 40;
    double mag = 0, step = 0;
    {
        // ---- a device another program has: the start says so
        setv("busy", 1);
        auto rx = native::makeSignalHound(dev);
        CHECK(rx && !rx->start(t, ring, err));
        CHECK(err.find("did not open") != std::string::npos && err.find(f.model) != std::string::npos);
        setv("busy", 0);
    }
    auto rx = native::makeSignalHound(dev);
    CHECK(rx != nullptr);
    if (!rx) return;
    const double rate2M = f.base / 16;   // 2 Msps is asked for: the slowest rate at or above it is 1/16 of the full rate for all three
    {
        // ---- a start
        err.clear();
        CHECK(rx->start(t, ring, err));
        if (!err.empty()) std::cerr << fam << " start: " << err << '\n';
        CHECK(num("open") == 1 && num("start") == 1);
        CHECK(num("dec_run") == 16 && rx->sampleRate() == rate2M && num("bw_run") == f.bw2M && num("dtype_run") == 0);
        CHECK(num("centre_run") == 100e6 && num("ref_run") == -20);   // gain 40 dB: +20 dBm - 40
        CHECK(num("atten") == -1 && num("ext_ref_run") == 0);         // the attenuator is the API's to choose
        CHECK(tone(ring, mag, step));
        CHECK(approx(mag, 0.5, 0.01));           // half the reference level arrives as 0.5
        CHECK(approx(step, kPi / 4, 1e-3));      // +rate/8: I and Q in their places
        CHECK(num("run_rate") == rate2M && num("pairs") == std::floor(rate2M / 50));
        // a retune: the frequency with a correction, the reference level (the scale follows it). A setting only counts at the next
        // configure, so the stream is ended, set and started again
        t.centerHz = 7.1e6; t.radio = {{"ppm", "10"}}; t.gainDb = 50;
        CHECK(rx->retune(t, err));
        CHECK(approx(num("centre_run"), 7.1e6 / (1 + 10e-6), 1e-3) && num("ref_run") == -30);
        CHECK(num("start") == 2 && num("abort") == 1 && num("open") == 1);
        CHECK(tone(ring, mag, step) && approx(mag, 0.5, 0.01) && approx(step, kPi / 4, 1e-3));
        // the same settings again: nothing is stopped
        CHECK(rx->retune(t, err));
        CHECK(num("start") == 2 && num("abort") == 1);
        // a gain beyond the top is taken as the top: -40 dBm
        t.gainDb = 130;
        CHECK(rx->retune(t, err) && num("ref_run") == -40 && num("start") == 3);
        CHECK(tone(ring, mag, step) && approx(mag, 0.5, 0.01));
        t.gainDb = 50;
        CHECK(rx->retune(t, err) && num("start") == 4);
        // the reference input: set while the stream is ended, and switched off again
        t.radio = {{"clock", "external"}};
        CHECK(rx->retune(t, err));
        CHECK(num("ext_ref_run") == 1 && num("start") == 5 && num("io_while_streaming") == 0);
        CHECK(tone(ring, mag, step) && approx(step, kPi / 4, 1e-3));
        t.radio.clear();
        CHECK(rx->retune(t, err));
        CHECK(num("ext_ref_run") == 0 && num("start") == 6 && num("io_while_streaming") == 0);
        // another rate
        t.sampleRate = f.base / 4 - 1000;
        CHECK(rx->retune(t, err));
        CHECK(num("dec_run") == 4 && rx->sampleRate() == f.base / 4 && num("start") == 7);
        CHECK(tone(ring, mag, step) && approx(step, kPi / 4, 1e-3) && num("run_rate") == f.base / 4);
        // every step: the exact rate, the widest and the narrowest at the ends
        for (int k = 0; k < f.steps; k++) {
            const double r = f.base / double(1 << k);
            for (const double want : {r, r * 0.6}) {   // the step itself, and a rate between it and the next slower one
                t.sampleRate = want;
                err.clear();
                CHECK(rx->retune(t, err));
                if (rx->sampleRate() != r) std::cerr << fam << " rate for " << want << ": " << rx->sampleRate() << '\n';
                CHECK(rx->sampleRate() == r && num("dec_run") == double(1 << k));
            }
        }
        t.sampleRate = 100.0;   // below the slowest: the slowest
        CHECK(rx->retune(t, err) && rx->sampleRate() == f.base / double(1 << (f.steps - 1)));
        CHECK(tone(ring, mag, step) && approx(step, kPi / 4, 1e-3));
        t.sampleRate = 100e6;   // beyond the device: the message says so
        err.clear();
        CHECK(rx->retune(t, err) && rx->sampleRate() == f.base);
        CHECK(err.find("only offers") != std::string::npos);
        // a stop ends the stream and keeps the device open (opening takes seconds on the device); the next start does not open it again
        rx->stop();
        CHECK(num("close") == 0 && num("open") == 1);
        t.sampleRate = 2e6;
        err.clear();
        CHECK(rx->start(t, ring, err));
        CHECK(num("open") == 1 && num("open_twice") == 0 && rx->sampleRate() == rate2M);
        CHECK(tone(ring, mag, step) && approx(mag, 0.5, 0.01));
        // the list while the device streams: the last one stands, the API is not asked
        const double lists = num("list");
        std::vector<DeviceInfo> again;
        native::listSignalHound(again);
        int n = 0;
        for (const auto& d : again) if (d.nativeArgs == args) n++;
        CHECK(n == 1 && num("list") == lists && num("list_while_streaming") == 0);
        // stopped and still open: the API no longer lists it, and it stays in OnAir's list
        rx->stop();
        again.clear();
        native::listSignalHound(again);
        n = 0;
        for (const auto& d : again) if (d.nativeArgs == args) n++;
        CHECK(n == 1 && num("list") == lists + 1);
    }
    {
        // ---- a reference level the device refuses: the start goes on and says that the gain does nothing
        setv("refuse_ref", 1);
        err.clear();
        CHECK(rx->start(t, ring, err));
        CHECK(err.find("gain slider has no effect") != std::string::npos);
        CHECK(tone(ring, mag, step));
        rx->stop();
        setv("refuse_ref", 0);
    }
    {
        // ---- lost samples and an overdriven input are said in the log; the stream goes on
        err.clear();
        CHECK(rx->start(t, ring, err));
        setv("loss", 1);
        setv("status", 2);   // (a warning: the ADC overflow of the BB and the SM API)
        CHECK(tone(ring, mag, step) && approx(mag, 0.5, 0.01));
        setv("loss", 0);
        setv("status", 0);
        rx->stop();
    }
    {
        // ---- a stream that does not start: the start fails and the device is let go of
        setv("fail_start", 1);
        const double closes = num("close");
        err.clear();
        CHECK(!rx->start(t, ring, err));
        CHECK(err.find("did not start") != std::string::npos && num("close") > closes);
        setv("fail_start", 0);
        err.clear();
        CHECK(rx->start(t, ring, err));
        CHECK(tone(ring, mag, step) && approx(mag, 0.5, 0.01));
    }
    {
        // ---- unplugged while it streams: the device is closed, then looked for and opened again
        const double opens = num("open");
        setv("fail_after", num("blocks") + 5);
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(8);
        while (std::chrono::steady_clock::now() < end && num("open") == opens) std::this_thread::sleep_for(std::chrono::milliseconds(50));
        CHECK(num("failed_stream") == 1 && num("open") == opens + 1);
        CHECK(tone(ring, mag, step) && approx(mag, 0.5, 0.01) && approx(step, kPi / 4, 1e-3));
    }
    {
        // ---- a second source for the same device while the first one streams: refused, and the first one is not disturbed
        auto rx2 = native::makeSignalHound(dev);
        IqRing ring2(1 << 16);
        err.clear();
        CHECK(rx2 && !rx2->start(t, ring2, err));
        CHECK(err.find("already in use") != std::string::npos);
        CHECK(tone(ring, mag, step));
        rx->stop();
    }
    {
        // ---- two devices of the family: both are listed with their models, the second one streams while the first is open
        setv("count", 2);
        std::vector<DeviceInfo> two;
        native::listSignalHound(two);
        const DeviceInfo* second = nullptr;
        int n = 0;
        for (const auto& d : two) if (d.nativeArgs.rfind(p.substr(0, 2) + "|", 0) == 0) { n++; if (d.nativeArgs != args) second = &d; }
        CHECK(n == 2 && second);
        if (second) {
            CHECK(second->nativeArgs == std::string(fam) + "|" + f.model2 + "|" + std::to_string(f.serial + 1) && second->maxFreqHz == f.maxHz2);
            auto rx2 = native::makeSignalHound(*second);
            IqRing ring2(1 << 22);
            err.clear();
            CHECK(rx2 && rx2->start(t, ring2, err));
            CHECK(tone(ring2, mag, step) && approx(mag, 0.5, 0.01));
            if (rx2) rx2->stop();
        }
        setv("count", 1);
    }
}

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    const bool one = argc > 2 && std::string(argv[2]) == "one";
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / ("onair-sh-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directory(dir);
#ifdef _WIN32
    const char* pre = ""; const char* ext = ".dll";
    _putenv_s("DECT2_NATIVE_LIBDIR", dir.string().c_str());
#elif defined(__APPLE__)
    const char* pre = "lib"; const char* ext = ".dylib";
    setenv("DECT2_NATIVE_LIBDIR", dir.string().c_str(), 1);
#else
    const char* pre = "lib"; const char* ext = ".so";
    setenv("DECT2_NATIVE_LIBDIR", dir.string().c_str(), 1);
#endif
    // the one fake library under the names of the three APIs. The copies are three libraries with a state each, so the test talks to
    // the one the driver loaded for each family.
    const char* fam = "main";
    native::DynLib fakes[3];
    double (*nums[3])(const char*) = {};
    void (*sets[3])(const char*, double) = {};
    const char* stems[3] = {"bb_api", "sp_api", "sm_api"};
    for (int i = 0; i < (one ? 1 : 3); i++) {
        const auto file = dir / (std::string(pre) + stems[i] + ext);
        fs::copy_file(argv[1], file);
        if (!fakes[i].open({file.string()}) || !fakes[i].get(nums[i], "fake_sh_num") || !fakes[i].get(sets[i], "fake_sh_set")) return 2;
    }

    std::vector<DeviceInfo> devs;
    native::listSignalHound(devs);
    CHECK(native::signalHoundApiInstalled());
    if (one) {
        // only bb_api is there: its device is listed, the other two families are not, and nothing complains
        CHECK(devs.size() == 1 && devs[0].nativeArgs == "bb|BB60D|23000001");
        DeviceInfo sp = devs.empty() ? DeviceInfo{} : devs[0];
        sp.nativeArgs = "sp|SP145|24000001";
        auto rx = native::makeSignalHound(sp);
        IqRing ring(1 << 16);
        TuneSettings t;
        std::string err;
        CHECK(rx && !rx->start(t, ring, err));
        CHECK(err.find("Signal Hound API is not installed") != std::string::npos);
    } else {
        CHECK(devs.size() == 3);
        CHECK(nums[0]("bb.list") == 1 && nums[1]("sp.list") == 1 && nums[2]("sm.list") == 1);   // each library was asked once
        const Family fams[3] = {
            {"bb", "BB60D", "BB60C", 23000001, 40e6, 14, 9e3, 6.4e9, 6e9, 2e6},
            {"sp", "SP145", "SP145", 24000001, 61.44e6, 13, 9e3, 15e9, 15e9, 2.5e6},
            {"sm", "SM200B", "SM435B", 22000001, 50e6, 13, 100e3, 20.6e9, 44.2e9, 2.4e6},
        };
        for (int i = 0; i < 3; i++) {
            numFn = nums[i];
            setFn = sets[i];
            family(fams[i], devs);
        }
        // the BB API has its own way to the reference input: port 1 of a BB60D
        CHECK(nums[0]("bb.set_io") == 2 && nums[0]("bb.gain") == -1);
        CHECK(nums[2]("sm.base") == 0 && nums[2]("sm.filter_run") == 1 && nums[1]("sp.filter_run") == 1);
    }
    std::error_code ec;
    fs::remove_all(dir, ec);
    if (failures) { std::cerr << failures << " failure(s)\n"; return 1; }
    std::cout << (one ? "signalhound_one" : "signalhound") << ": all checks passed\n";
    return 0;
}

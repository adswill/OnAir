// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The Signal Hound driver (source_signalhound.cpp) against the fake of the three APIs (signalhound_fake.cpp), once for each family
// (BB60, SP145, SM200): a device in use elsewhere, the list, the rate steps, the reference level and the sample scale, the order of
// I and Q, retunes and a new rate (the stream ended and started again), the reference input, a stop that keeps the device open, a
// reference level the device refuses, a stream that does not start, a reset at the open, an unplug, a second source for the same
// device, a gain change inside one step of the device (the stream goes on), the preselector, the GPS and the LTE rates.
// Then the VSG60A generator (vsg_api) as a transmitter. With "one" as the second argument only bb_api is there: the other families
// are simply not listed.
// Never touches a real device. The fake behaves as the API manuals say and as the BB60D that was measured (docs/SIGNAL-HOUND.md).
#include "../../core/src/source/native_common.h"
#include <filesystem>
#include <iostream>
using namespace dect2;

namespace dect2 { namespace native {
void listSignalHound(std::vector<DeviceInfo>& out);
std::unique_ptr<IqSource> makeSignalHound(const DeviceInfo& d);
std::unique_ptr<TxSink> makeSignalHoundTx(const DeviceInfo& d);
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
    double maxRate;         // the fastest rate in the list (an SM200 has a second base rate)
    double gainMax;         // the end of the gain slider: the reference level is 20 dBm minus it
    size_t settings;        // how many radio settings the family lists
    int overflow;           // the status the family's read returns for an overdriven converter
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
    CHECK(dev.maxRateHz == f.maxRate && dev.minRateHz == f.base / double(1 << (f.steps - 1)) && dev.minFreqHz == f.minHz && dev.maxFreqHz == f.maxHz && !dev.canTransmit);
    CHECK(dev.gainMinDb == 0 && dev.gainMaxDb == f.gainMax && dev.settings.size() == f.settings);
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
        t.centerHz = 7.1e6; t.radio = {{"ppm", "10"}}; t.gainDb = 35;
        CHECK(rx->retune(t, err));
        CHECK(approx(num("centre_run"), 7.1e6 / (1 + 10e-6), 1e-3) && num("ref_run") == -15);
        CHECK(num("start") == 2 && num("abort") == 1 && num("open") == 1);
        CHECK(tone(ring, mag, step) && approx(mag, 0.5, 0.01) && approx(step, kPi / 4, 1e-3));
        // the same settings again: nothing is stopped
        CHECK(rx->retune(t, err));
        CHECK(num("start") == 2 && num("abort") == 1);
        // 2 dB more gain: the device stays on its 5 dB step (-15 dBm), the stream is not touched, and the samples are 2 dB larger
        t.gainDb = 37;
        CHECK(rx->retune(t, err));
        CHECK(num("start") == 2 && num("abort") == 1 && num("ref_run") == -15);
        CHECK(tone(ring, mag, step) && approx(mag, 0.5 * std::pow(10.0, 2.0 / 20), 0.01) && approx(step, kPi / 4, 1e-3));
        // 7 dB more, across a multiple of 5 dB: -22 dBm is still served from the -15 dBm step (a look of the auto gain there and back
        // does not switch the attenuator)
        t.gainDb = 42;
        CHECK(rx->retune(t, err) && num("start") == 2 && num("ref_run") == -15);
        CHECK(tone(ring, mag, step) && approx(mag, 0.5 * std::pow(10.0, 7.0 / 20), 0.01));
        t.gainDb = 35;
        CHECK(rx->retune(t, err) && num("start") == 2);
        CHECK(tone(ring, mag, step) && approx(mag, 0.5, 0.01));
        // 8 dB more: the device follows to the step of that level (-23 dBm: -20 dBm); a level above its step sends it up again
        // (-19 dBm: -15 dBm), since the device must not be set below what was asked for
        t.gainDb = 43;
        CHECK(rx->retune(t, err) && num("start") == 3 && num("ref_run") == -20);
        CHECK(tone(ring, mag, step) && approx(mag, 0.5 * std::pow(10.0, 3.0 / 20), 0.01));
        t.gainDb = 44;
        CHECK(rx->retune(t, err) && num("start") == 3 && num("ref_run") == -20);
        t.gainDb = 39;
        CHECK(rx->retune(t, err) && num("start") == 4 && num("ref_run") == -15);
        CHECK(tone(ring, mag, step) && approx(mag, 0.5 * std::pow(10.0, 4.0 / 20), 0.01));
        t.gainDb = 35;
        CHECK(rx->retune(t, err) && num("start") == 4 && num("ref_run") == -15);
        // a gain beyond the top is taken as the top
        t.gainDb = 130;
        CHECK(rx->retune(t, err) && num("ref_run") == 20 - f.gainMax && num("start") == 5);
        CHECK(tone(ring, mag, step) && approx(mag, 0.5, 0.01));
        t.gainDb = 35;
        CHECK(rx->retune(t, err) && num("start") == 6 && num("ref_run") == -15);
        // the reference input: set while the stream is ended, and switched off again
        t.radio = {{"clock", "external"}};
        CHECK(rx->retune(t, err));
        CHECK(num("ext_ref_run") == 1 && num("start") == 7 && num("io_while_streaming") == 0);
        CHECK(tone(ring, mag, step) && approx(step, kPi / 4, 1e-3));
        t.radio.clear();
        CHECK(rx->retune(t, err));
        CHECK(num("ext_ref_run") == 0 && num("start") == 8 && num("io_while_streaming") == 0);
        // the settings a family has: the preselector, the GPS, the LTE rates. Each is set while the stream is ended; a family
        // without one leaves the stream alone
        const bool spsm = std::string(fam) != "bb", smOnly = std::string(fam) == "sm";
        double starts = 8;
        t.radio = {{"presel", "0"}};
        CHECK(rx->retune(t, err));
        if (spsm) starts++;
        CHECK(num("start") == starts && num("io_while_streaming") == 0 && (!spsm || num("presel_run") == 0));
        t.radio = {{"gps", "1"}};
        CHECK(rx->retune(t, err));
        if (spsm) starts++;   // the preselector back on and the GPS on: one restart for both
        CHECK(num("start") == starts && num("io_while_streaming") == 0 && (!spsm || (num("presel_run") == 1 && num("gps_run") == 1)));
        t.radio = {{"lte", "1"}};
        CHECK(rx->retune(t, err));
        if (spsm) starts++;
        CHECK(num("start") == starts && (!smOnly || (num("lte_run") == 1 && rx->sampleRate() == 61.44e6 / 16)));
        CHECK(tone(ring, mag, step) && approx(step, kPi / 4, 1e-3));
        t.radio.clear();
        CHECK(rx->retune(t, err));
        if (smOnly) starts++;
        CHECK(num("start") == starts && rx->sampleRate() == rate2M && num("io_while_streaming") == 0);
        // another rate
        t.sampleRate = f.base / 4 - 1000;
        CHECK(rx->retune(t, err));
        CHECK(num("dec_run") == 4 && rx->sampleRate() == f.base / 4 && num("start") == starts + 1);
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
        CHECK(tone(ring, mag, step) && rx->adcOverloadSamples() == 0);
        setv("loss", 1);
        setv("status", f.overflow);   // (a warning: the family's "ADC overflow")
        CHECK(tone(ring, mag, step) && approx(mag, 0.5, 0.01));
        CHECK(rx->adcOverloadSamples() >= 8192);   // the samples of those blocks are counted for the gain meter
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
        // the next start opens the device again, this time with the reset the radio settings ask for: the device is reset, is away
        // for two tries, and opens
        const double opens = num("open");
        t.radio = {{"reset", "1"}};
        err.clear();
        CHECK(rx->start(t, ring, err));
        CHECK(num("preset") == 1 && num("open_while_booting") == 2 && num("open") == opens + 2);
        CHECK(tone(ring, mag, step) && approx(mag, 0.5, 0.01));
        t.radio.clear();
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

// The VSG60A generator: listed as a radio that only transmits, the level, the rate and the frequency it is set to, the pace of the
// writes (the generator's queue is a fifth of a second), a retune while it sends, the end, and a generator that goes away.
static void generator(const std::vector<DeviceInfo>& all) {
    const char* fam = "vsg";
    auto num = [&](const char* k) { return numFn((std::string("vsg.") + k).c_str()); };
    auto setv = [&](const char* k, double v) { setFn((std::string("vsg.") + k).c_str(), v); };
    const DeviceInfo* found = nullptr;
    for (const auto& d : all) if (d.nativeArgs.rfind("vsg|", 0) == 0) found = &d;
    CHECK(found != nullptr);
    if (!found) return;
    const DeviceInfo dev = *found;
    CHECK(dev.board == "signalhound" && dev.nativeArgs == "vsg|VSG60A|25000001" && dev.name == "Signal Hound VSG60A 25000001 (generator, experimental)");
    CHECK(dev.canTransmit && dev.txMinRateHz == 12.5e3 && dev.txMaxRateHz == 54e6 && dev.txGainMinDb == -120 && dev.txGainMaxDb == 10);
    CHECK(dev.minFreqHz == 30e6 && dev.maxFreqHz == 6e9 && num("open") == 0);
    {
        // as a receiver it says what it is
        auto rx = native::makeSignalHound(dev);
        IqRing ring(1 << 16);
        TuneSettings t;
        std::string err;
        CHECK(rx && !rx->start(t, ring, err));
        CHECK(err.find("only transmits") != std::string::npos);
    }
    DeviceInfo notGen = dev;
    notGen.nativeArgs = "bb|BB60D|23000001";
    CHECK(native::makeSignalHoundTx(notGen) == nullptr);   // an analyser has no transmitter

    auto tx = native::makeSignalHoundTx(dev);
    CHECK(tx != nullptr);
    if (!tx) return;
    TxTune t;
    t.centerHz = 433.92e6; t.offsetHz = 1000; t.sampleRate = 1e6; t.gainDb = -30; t.radio = {{"ppm", "10"}};
    std::string err;
    setv("busy", 1);
    CHECK(!tx->open(t, err) && err.find("did not open") != std::string::npos);
    setv("busy", 0);
    err.clear();
    CHECK(tx->open(t, err));
    if (!err.empty()) std::cerr << "vsg open: " << err << '\n';
    CHECK(num("open") == 1 && num("rate") == 1e6 && tx->sampleRate() == 1e6 && num("level") == -30 && num("rf") == 1 && num("timebase") == 0);
    CHECK(approx(num("freq"), (433.92e6 + 1000) / (1 + 10e-6), 1e-3));
    CHECK(tx->name() == "Signal Hound VSG60A");
    // a second sink for the same generator is refused
    {
        auto tx2 = native::makeSignalHoundTx(dev);
        std::string e2;
        CHECK(tx2 && !tx2->open(t, e2) && e2.find("already sending") != std::string::npos);
    }
    // one second of samples: the first 0.2 s fit the queue, the rest is taken at the generator's pace
    std::vector<cf32> block(40000, cf32(0.5f, -0.25f));
    const auto t0 = std::chrono::steady_clock::now();
    for (int k = 0; k < 25; k++) CHECK(tx->write(block.data(), block.size(), err));
    const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    CHECK(took > 0.85 && took < 1.5);   // (the queue was filled with 0.15 s of silence at the open, so only 0.05 s more go in at once)
    CHECK(num("samples") == 1e6 + 150000 && approx(num("peak"), 0.5, 1e-6) && num("first_i") == 0 && num("submit_while_off") == 0);
    // a retune while it sends: the frequency and the level follow, another rate is refused
    t.centerHz = 434.5e6; t.gainDb = 30;   // (beyond the generator's +10 dBm: limited, with a note)
    err.clear();
    CHECK(tx->retune(t, err));
    CHECK(approx(num("freq"), (434.5e6 + 1000) / (1 + 10e-6), 1e-3) && num("level") == 10 && err.find("limited") != std::string::npos);
    t.sampleRate = 2e6;
    err.clear();
    CHECK(!tx->retune(t, err) && err.find("sample rate") != std::string::npos && num("rate_while_sending") == 0);
    t.sampleRate = 1e6;
    // the end: what is queued is sent, then the output is off; the generator stays open, and the next open does not open it again
    tx->close();
    CHECK(num("flush") == 1 && num("rf") == 0 && num("sent_at_off") == 1e6 + 150000 && num("close") == 0);
    t.radio = {{"clock", "external"}};
    t.gainDb = -200;   // below the generator's range: -120 dBm
    err.clear();
    CHECK(tx->open(t, err));
    CHECK(num("open") == 1 && num("timebase") == 1 && num("level") == -120 && num("rf") == 1);
    // the generator goes away while it sends: the write says so, and the next open looks for it again
    setv("fail_after", num("samples") + 40001);   // (one whole write goes through, the next one fails; the silence of the open is in already)
    CHECK(tx->write(block.data(), block.size(), err));
    err.clear();
    CHECK(!tx->write(block.data(), block.size(), err) && err.find("did not take the samples") != std::string::npos);
    tx->close();
    CHECK(num("close") == 1);
    err.clear();
    CHECK(tx->open(t, err) && num("open") == 2);
    tx->close();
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
    // the one fake library under the names of the four APIs. The copies are four libraries with a state each, so the test talks to
    // the one the driver loaded for each family.
    const char* fam = "main";
    native::DynLib fakes[4];
    double (*nums[4])(const char*) = {};
    void (*sets[4])(const char*, double) = {};
    const char* stems[4] = {"bb_api", "sp_api", "sm_api", "vsg_api"};
    for (int i = 0; i < (one ? 1 : 4); i++) {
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
        CHECK(devs.size() == 4);   // three analysers and the generator
        CHECK(nums[0]("bb.list") == 1 && nums[1]("sp.list") == 1 && nums[2]("sm.list") == 1);   // each library was asked once
        const Family fams[3] = {
            {"bb", "BB60D", "BB60C", 23000001, 40e6, 14, 9e3, 6.4e9, 6e9, 2e6, 40e6, 60, 3, 2},
            {"sp", "SP145", "SP145", 24000001, 61.44e6, 14, 9e3, 15e9, 15e9, 2.5e6, 61.44e6, 50, 5, 3},
            {"sm", "SM200B", "SM435B", 22000001, 50e6, 13, 100e3, 20.6e9, 44.2e9, 2.4e6, 61.44e6, 60, 6, 2},
        };
        for (int i = 0; i < 3; i++) {
            numFn = nums[i];
            setFn = sets[i];
            family(fams[i], devs);
        }
        numFn = nums[3];
        setFn = sets[3];
        generator(devs);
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

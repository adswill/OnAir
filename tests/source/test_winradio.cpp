// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The WiNRADiO drivers (source_winradio.cpp: G39DDCe, G69DDCe, G305e) against fake vendor libraries (winradio_fake.cpp, one per family):
// the pure helpers (winradio_convert.h), listing, opening, tuning (front end + DDC1 split, attenuator, preamp), a rate change, streaming
// blocks and closing, and the hint when a library is missing.
//   test_winradio <fake G39> <fake G69> <fake G305>
//   test_winradio --missing                            : empty library folder (run by the first form as a second process)
// Never touches a real radio.
#include "../../core/src/source/native_common.h"
#include "../../core/src/source/winradio_convert.h"
#include <filesystem>
#include <iostream>
using namespace dect2;
namespace wr = dect2::native::winradio;

namespace dect2 { namespace native {
void listWinradio(std::vector<DeviceInfo>& out);
std::unique_ptr<IqSource> makeWinradio(const DeviceInfo& d);
} }

static int failures = 0;
static constexpr double kPi = 3.14159265358979323846;
#define CHECK(c) do { if (!(c)) { std::cerr << "FAIL line " << __LINE__ << ": " #c << '\n'; ++failures; } } while (0)
static bool approx(double a, double b, double tol) { return std::fabs(a - b) <= tol; }

static void setDir(const std::string& d) {
#ifdef _WIN32
    _putenv_s("DECT2_NATIVE_LIBDIR", d.c_str());
#else
    setenv("DECT2_NATIVE_LIBDIR", d.c_str(), 1);
#endif
}

// the mean magnitude and the mean phase step of the last 4096 samples, after the ring was emptied and 150 ms of fresh data arrived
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

static void helpers() {
    // conversion: 16 and 32 bits, full scale, other widths refused
    std::vector<std::complex<float>> out;
    const int16_t a[4] = {16384, -16384, -32768, 0};
    CHECK(wr::convertIq(a, 2, 16, out) && out.size() == 2 && approx(out[0].real(), 0.5, 1e-6) && approx(out[0].imag(), -0.5, 1e-6) && approx(out[1].real(), -1, 1e-6) && out[1].imag() == 0);
    const int32_t b[2] = {1073741824, -2147483647 - 1};
    CHECK(wr::convertIq(b, 1, 32, out) && out.size() == 1 && approx(out[0].real(), 0.5, 1e-6) && approx(out[0].imag(), -1, 1e-6));
    CHECK(!wr::convertIq(a, 2, 24, out) && !wr::convertIq(nullptr, 2, 16, out));
    // attenuator: gain at the top of the slider is no attenuation; steps; clamped
    CHECK(wr::attenuatorDb(18, 18, 6) == 0 && wr::attenuatorDb(0, 18, 6) == 18 && wr::attenuatorDb(12, 18, 6) == 6 && wr::attenuatorDb(10, 18, 6) == 6);
    CHECK(wr::attenuatorDb(100, 18, 6) == 0 && wr::attenuatorDb(-5, 18, 6) == 18);
    CHECK(wr::attenuatorDb(21, 21, 3) == 0 && wr::attenuatorDb(0, 21, 3) == 21 && wr::attenuatorDb(6, 21, 3) == 15);
    // rate picking: the smallest rate that is enough, else the largest; zero entries skipped; empty list -1
    const std::vector<uint32_t> r{96000, 0, 6144000, 384000};
    CHECK(wr::pickRate(r, 100000) == 3 && wr::pickRate(r, 384000) == 3 && wr::pickRate(r, 1) == 0 && wr::pickRate(r, 1e9) == 2 && wr::pickRate({}, 1e6) == -1 && wr::pickRate({0, 0}, 1e6) == -1);
    // frequency split: HF direct (front end 0), else a multiple of the step and the rest in the DDC1
    uint64_t fe = 1; int32_t ddc = 0;
    wr::splitFrequency(7.1e6, 60000000, 250000, fe, ddc);
    CHECK(fe == 0 && ddc == 7100000);
    wr::splitFrequency(100.3e6, 60000000, 250000, fe, ddc);
    CHECK(fe == 100250000 && ddc == 50000);
    wr::splitFrequency(433.6e6, 49999999, 1000000, fe, ddc);
    CHECK(fe == 434000000 && ddc == -400000);
    wr::splitFrequency(100e6, 60000000, 0, fe, ddc);   // step 0 is read as 1
    CHECK(fe == 100000000 && ddc == 0);
    // IF to I/Q: a tone 1 kHz above the IF comes out at +1 kHz, and 1 kHz below an inverted IF too; the phase runs on between calls
    const double fs = 48000;
    for (double ifHz : {12000.0, -12000.0}) {
        const double f = ifHz >= 0 ? ifHz + 1000 : -ifHz - 1000;
        std::vector<int16_t> x(4096);
        std::vector<std::complex<float>> y1, y2;
        double ph = 0, mixPh = 0, mixPh1 = 0;
        wr::IfHist h1{}, h2{}, h3{};
        for (size_t i = 0; i < x.size(); i++) { x[i] = (int16_t)std::lround(std::cos(ph) * 0.25 * 32767.0); ph += 2 * kPi * f / fs; }
        wr::ifToIq(x.data(), 2048, ifHz, fs, mixPh, h1, y1);
        wr::ifToIq(x.data() + 2048, 2048, ifHz, fs, mixPh, h1, y2);
        y1.insert(y1.end(), y2.begin(), y2.end());
        // the same samples in one block, and in blocks of 7 (a size that cuts through the filter), must give the same output
        std::vector<std::complex<float>> big, small, part;
        wr::ifToIq(x.data(), x.size(), ifHz, fs, mixPh1, h2, big);
        double mixPh7 = 0;
        for (size_t at = 0; at < x.size(); at += 7) { const size_t k = std::min<size_t>(7, x.size() - at); wr::ifToIq(x.data() + at, k, ifHz, fs, mixPh7, h3, part); small.insert(small.end(), part.begin(), part.end()); }
        bool same = big.size() == y1.size() && small.size() == big.size();
        for (size_t i = 0; same && i < big.size(); i++) same = big[i] == y1[i] && big[i] == small[i];
        CHECK(same);
        std::complex<double> s = 0; double m = 0;
        for (size_t i = 100; i < y1.size(); i++) { s += std::complex<double>(y1[i]) * std::conj(std::complex<double>(y1[i - 1])); m += std::abs(y1[i]); }
        m /= (double)(y1.size() - 100);
        CHECK(approx(std::arg(s), 2 * kPi * 1000 / fs, 0.03));
        CHECK(m > 0.2 && m < 0.3);   // half the input amplitude: the mix keeps one of the two sidebands
    }
}

static void checkStream(IqRing& ring, double expStep, double magLo, double magHi, double stepTol) {
    double mag = 0, step = 0;
    CHECK(tone(ring, mag, step));
    CHECK(mag > magLo && mag < magHi);
    CHECK(approx(step, expStep, stepTol));
}

static const DeviceInfo* byBoard(const std::vector<DeviceInfo>& v, const char* b) { for (const auto& d : v) if (d.board == b) return &d; return nullptr; }

static void withFakes(char** argv) {
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / ("onair-winradio-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directory(dir);
    setDir(dir.string());
#ifdef _WIN32
    const char* names[3] = {"G39DDCAPI.dll", "G69DDCAPI.dll", "WRG305API.DLL"};
#elif defined(__APPLE__)
    const char* names[3] = {"libg39ddcapi.dylib", "libg69ddcapi.dylib", "libwrg305api.dylib"};
#else
    const char* names[3] = {"libg39ddcapi.so", "libg69ddcapi.so", "libwrg305api.so"};
#endif
    native::DynLib lib[3];
    double (*num[3])(const char*) = {nullptr, nullptr, nullptr};
    void (*setv[3])(const char*, double) = {nullptr, nullptr, nullptr};
    for (int i = 0; i < 3; i++) {
        const auto file = dir / names[i];
        fs::copy_file(argv[1 + i], file);
        if (!lib[i].open({file.string()}) || !lib[i].get(num[i], "fake_wr_num") || !lib[i].get(setv[i], "fake_wr_set")) { std::cerr << "cannot load fake " << i << '\n'; failures++; return; }
    }

    // ---- listing
    std::vector<DeviceInfo> devs;
    native::listWinradio(devs);
    CHECK(devs.size() == 3);
    const DeviceInfo* g39 = byBoard(devs, "g39ddc");
    const DeviceInfo* g69 = byBoard(devs, "g69ddc");
    const DeviceInfo* g305 = byBoard(devs, "g305");
    CHECK(g39 && g69 && g305);
    if (!g39 || !g69 || !g305) return;
    CHECK(g39->serial == "WR012345" && g69->serial == "WR012345" && g305->serial == "1");
    CHECK(g39->nativeArgs == "WR012345|60000000|250000|1000000000");
    CHECK(g69->nativeArgs == "WR012345|49999999|1000000|6000000000");
    CHECK(g39->minRateHz == 96000 && g39->maxRateHz == 6144000 && g69->maxRateHz == 6144000 && g305->minRateHz == 48000 && g305->maxRateHz == 48000);
    CHECK(g39->gainMaxDb == 18 && g69->gainMaxDb == 21 && g305->gainMaxDb == 100);
    CHECK(g39->name.find("G39DDCe") != std::string::npos && g69->name.find("G69DDCe") != std::string::npos && g305->name.find("G305e") != std::string::npos);
    CHECK(num[0]("close") >= 1);   // the listing opened the radio and closed it again
    CHECK(num[1]("createddc") == num[1]("deleteddc") && num[1]("createddc") >= 1);

    IqRing ring(1 << 22);
    std::string err;
    TuneSettings t;
    // ---- G39DDCe and G69DDCe: the same flow, other numbers
    for (int fam = 0; fam < 2; fam++) {
        const DeviceInfo& d = fam == 0 ? *g39 : *g69;
        auto N = num[fam]; auto S = setv[fam];
        S("bits32", fam == 0 ? 0 : 1);   // the G69 streams 32 bits in this test
        t = TuneSettings();
        t.centerHz = fam == 0 ? 100.3e6 : 433.6e6; t.sampleRate = 1e6; t.gainDb = fam == 0 ? 18 : 21;
        auto rx = native::makeWinradio(d);
        CHECK(rx != nullptr);
        if (!rx) continue;
        err.clear();
        CHECK(rx->start(t, ring, err));
        CHECK(N("type") == 2 && rx->sampleRate() == 1536000);     // the smallest rate that is enough
        CHECK(N("power") == 1);
        if (fam == 0) CHECK(N("fe") == 100250000 && N("ddc") == 50000);
        else CHECK(N("fe") == 434000000 && N("ddc") == -400000 && N("ddcid") == 7);
        CHECK(N("att") == 0 && N("pre") == 0);
        checkStream(ring, kPi / 4, 0.45, 0.55, 1e-3);
        CHECK(N("blocks") > 0);
        // live retune: gain and preamp, no restart
        const double starts = N("start");
        t.gainDb = 6; t.radio = {{"preamp", "on"}};
        CHECK(rx->retune(t, err));
        CHECK(N("att") == (fam == 0 ? 12 : 15) && N("pre") == 1);
        CHECK(N("start") == starts);
        checkStream(ring, kPi / 4, 0.45, 0.55, 1e-3);
        // a new rate: restart on another DDC type
        t.sampleRate = 6e6; err.clear();
        CHECK(rx->retune(t, err));
        std::cerr << "rate change: type " << N("type") << " rate " << rx->sampleRate() << " start " << N("start") << " (was " << starts << ")\n";
        CHECK(N("type") == 3);
        CHECK(rx->sampleRate() == 6144000);
        CHECK(N("start") == starts + 1);
        checkStream(ring, kPi / 4, 0.45, 0.55, 1e-3);
        rx->stop();
        CHECK(N("power") == 0 && N("stop") >= 2);
        if (fam == 1) CHECK(N("deleteddc") == N("createddc"));
        // a radio that cannot be opened
        S("fail_open", 1);
        auto bad = native::makeWinradio(d);
        err.clear();
        CHECK(!bad->start(t, ring, err));
        CHECK(err.find("cannot open") != std::string::npos);
        S("fail_open", 0);
    }

    // ---- G305e
    {
        auto N = num[2]; auto S = setv[2];
        t = TuneSettings();
        t.centerHz = 7.1e6; t.sampleRate = 48000; t.gainDb = 50; t.radio = {{"agc", "fast"}, {"atten", "on"}};
        auto rx = native::makeWinradio(*g305);
        CHECK(rx != nullptr);
        if (rx) {
            err.clear();
            CHECK(rx->start(t, ring, err));
            CHECK(rx->sampleRate() == 48000);
            CHECK(N("power") == 1 && N("freq") == 7100000 && N("ifgain") == 50 && N("agc") == 3 && N("atten") == 1 && N("rfamp") == 0);
            checkStream(ring, 2 * kPi * 1000 / 48000, 0.2, 0.3, 0.03);   // a tone 1 kHz above the second IF arrives at +1 kHz
            t.centerHz = 7.2e6; t.gainDb = 20; t.radio = {{"agc", "off"}, {"preamp", "on"}};
            CHECK(rx->retune(t, err));
            CHECK(N("freq") == 7200000 && N("ifgain") == 20 && N("agc") == 0 && N("atten") == 0 && N("rfamp") == 1);
            checkStream(ring, 2 * kPi * 1000 / 48000, 0.2, 0.3, 0.03);
            rx->stop();
            CHECK(N("power") == 0 && N("stop") >= 1 && N("start") >= 1);
            S("fail_open", 1);
            auto bad = native::makeWinradio(*g305);
            err.clear();
            CHECK(!bad->start(t, ring, err));
            CHECK(err.find("cannot open") != std::string::npos);
            S("fail_open", 0);
        }
    }
    std::error_code ec;
    fs::remove_all(dir, ec);
}

static void missing() {
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / ("onair-winradio-miss-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directory(dir);
    setDir(dir.string());
    std::vector<DeviceInfo> v;
    native::listWinradio(v);
    CHECK(v.empty());
    const struct { const char* board; const char* args; const char* lib; } fam[3] = {
        {"g39ddc", "WR012345|60000000|250000|1000000000", "G39DDCAPI.dll"},
        {"g69ddc", "WR012345|49999999|1000000|6000000000", "G69DDCAPI.dll"},
        {"g305", "1|0|1|1800000000", "WRG305API.DLL"}};
    for (const auto& f : fam) {
        DeviceInfo d;
        d.kind = DeviceInfo::Native; d.board = f.board; d.nativeArgs = f.args;
        auto rx = native::makeWinradio(d);
        CHECK(rx != nullptr);
        if (!rx) continue;
        IqRing ring(1 << 16);
        TuneSettings t;
        std::string err;
        CHECK(!rx->start(t, ring, err));
        CHECK(err.find(f.lib) != std::string::npos && err.find("missing") != std::string::npos);
        std::cerr << f.board << ": " << err << '\n';
    }
    std::error_code ec;
    fs::remove_all(dir, ec);
}

int main(int argc, char** argv) {
    if (argc == 2 && std::string(argv[1]) == "--missing") {
        missing();
        if (failures) { std::cerr << failures << " failure(s)\n"; return 1; }
        std::cout << "winradio (missing libraries): all checks passed\n";
        return 0;
    }
    if (argc != 4) return 2;
    helpers();
    withFakes(argv);
    // the missing-library cases in a process of their own (each library is loaded once per process)
    std::string cmd = "\"" + std::string(argv[0]) + "\" --missing";
#ifdef _WIN32
    cmd = "\"" + cmd + "\"";
#endif
    CHECK(std::system(cmd.c_str()) == 0);
    if (failures) { std::cerr << failures << " failure(s)\n"; return 1; }
    std::cout << "winradio: all checks passed\n";
    return 0;
}

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Native driver for Signal Hound's USB spectrum analysers as receivers, through Signal Hound's device APIs: the BB60A / BB60C / BB60D
// (bb_api), the SP145 (sp_api) and the SM200A / SM200B / SM435B (sm_api). OnAir does not ship the libraries: the user gets them with
// Spike or with Signal Hound's SDK, and they are loaded at run time (native_common.h). The functions used are declared in
// signalhound_api_min.h. The three APIs are separate libraries with the same shape, so each is a small adapter below and one source
// class drives all three. A library that is missing only takes its own family out of the list.
//
// What the API manuals say, and what this driver does with it:
// - "IQ streaming" hands out float I/Q pairs scaled so that I*I + Q*Q is the power in mW, at the family's base rate divided by a power
//   of two: 40 Msps for a BB60 (down to 1/8192), 61.44 Msps for an SP145 and 50 Msps for an SM200 / SM435 on USB (down to 1/4096).
//   OnAir takes the slowest of them at or above the rate that was asked for, with the widest bandwidth the manual gives for it.
// - The gain slider sets the reference level (0 dB = +20 dBm, the APIs' highest; each dB more is 1 dB lower) with the attenuator and
//   the gain left to the API, and the samples are scaled so that a signal at the reference level is 1.0.
// - A setting only counts at the next configure, which ends the stream that runs: so every retune and every new level stops the
//   stream, sets the values and starts it again. The samples have a gap there.
// - The APIs are not thread safe: every call of one library takes its turn under that library's mutex.
// - Opening a device takes seconds (a BB60 about 3 s, an SM200 about 20 s), so a device stays open from its first start to the end of
//   the program: a stop only ends the stream.
//
// Measured on a BB60D with the BB API 5.0.9 of Spike 4.0.18 on Windows 11 and a USB 3 port (docs/SIGNAL-HOUND.md has the numbers):
// - Opening takes 1.5 s; a configure 10 to 50 ms and the first block 45 ms after it, so a retune is a gap of about 60 ms.
// - The fourteen rates are exact (40 Msps to 4882.8125 sps) and the bandwidths of the manual are taken as they are.
// - 60 s at 40 Msps: 99.96 % of the samples in the time, no sample loss flag.
// - I and Q are in their places, and the samples are in mW as the manual says (an FM station reads the same at every reference level).
// - The library no longer lists a device this program has open, and lists one another program has open (its open then fails).
// - The noise falls with the reference level down to -40 dBm and stays there below it: the gain ends at 60 dB.
// - Unplugged while streaming: the read fails (-14), and the device opens again once it is back.
// The SP145 and the SM200 / SM435 were NOT run on a device: their adapters are written from the manuals and headers of Signal Hound's
// SDK (the libraries of Spike load and have every function used here) and run against a fake (tests/source/signalhound_fake.cpp).
// Not covered at all: the SM200C / SM435C on 10 GbE, the GPS, triggers and the preselector setting.
#include "native_common.h"
#include "signalhound_api_min.h"
#include <map>
#include <set>

namespace dect2 {
namespace native {

namespace sh = dect2::sighound;

namespace {

constexpr double kRefTopDbm = 20;      // gain 0 dB = this reference level (the APIs' highest)
// -40 dBm. Measured on a BB60D: the noise falls with the reference level down to -40 dBm and stays where it is below that, so more gain
// would only multiply the samples; and with the FM band on a whip the API reports an ADC overflow at -40 dBm already.
constexpr double kGainMaxDb = 60;
constexpr const char* kMissingMsg =
    "Signal Hound API is not installed: the BB60, SP145 and SM200 need Signal Hound's API library (bb_api, sp_api or sm_api), which "
    "comes with Spike and with Signal Hound's SDK, from signalhound.com. Install Spike, then restart OnAir. docs/SIGNAL-HOUND.md";

std::string mhz(double hz) { char b[40]; snprintf(b, sizeof b, "%.6g MHz", hz / 1e6); return b; }

#ifdef _WIN32
constexpr char kSep = '\\';
std::string libFile(const char* stem) { return std::string(stem) + ".dll"; }
#elif defined(__APPLE__)
constexpr char kSep = '/';
std::string libFile(const char* stem) { return "lib" + std::string(stem) + ".dylib"; }
#else
constexpr char kSep = '/';
std::string libFile(const char* stem) { return "lib" + std::string(stem) + ".so"; }
#endif

// Where a library is looked for. ONAIR_SIGNALHOUND_DIR: the folder that holds bb_api / sp_api / sm_api (the SDK has one folder per
// library: copy the ones of your devices, with ftd2xx for bb_api, into one folder). Then Spike's folder on Windows, then the usual search (next to OnAir,
// the PATH; /usr/local/lib and /usr/lib, where the SDK's notes for Linux put them).
std::vector<std::string> shLibNames(const char* stem) {
    std::vector<std::string> v;
    const std::string file = libFile(stem);
    if (const char* e = getenv("ONAIR_SIGNALHOUND_DIR")) if (*e) v.push_back(std::string(e) + kSep + file);
#ifdef _WIN32
    // Spike's folder has the three libraries (seen with Spike 4.0.18)
    for (const char* var : {"ProgramW6432", "ProgramFiles"})
        if (const char* pf = getenv(var)) if (*pf) v.push_back(std::string(pf) + "\\Signal Hound\\Spike\\" + file);
#else
    for (const char* dir : {"/usr/local/lib", "/usr/lib"}) v.push_back(std::string(dir) + kSep + file);
#endif
    v.push_back(file);
    return v;
}

// Loads one of the libraries. On Windows its folder is added to the search for the libraries it needs in turn (bb_api needs ftd2xx).
bool shLoad(DynLib& lib, const char* stem) {
    const std::vector<std::string> names = shLibNames(stem);
    if (getenv("DECT2_NATIVE_LIBDIR")) return lib.open(names);   // tests: the fake library
#ifdef _WIN32
    // (AddDllDirectory is looked up at run time, and the flags are spelled out: older MinGW headers lack them)
    typedef void* (WINAPI * AddDirFn)(const wchar_t*);
    const AddDirFn addDir = reinterpret_cast<AddDirFn>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "AddDllDirectory")));
    constexpr DWORD kSearchDllLoadDir = 0x00000100, kSearchUserDirs = 0x00000400, kSearchDefaultDirs = 0x00001000;
    for (const auto& n : names) {
        const size_t cut = n.find_last_of('\\');
        if (cut == std::string::npos) continue;
        if (GetFileAttributesA(n.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
        const std::string dir = n.substr(0, cut);
        const std::wstring wdir(dir.begin(), dir.end()), wlib(n.begin(), n.end());
        HMODULE m = nullptr;
        if (addDir) {
            addDir(wdir.c_str());
            m = LoadLibraryExW(wlib.c_str(), nullptr, kSearchDefaultDirs | kSearchUserDirs | kSearchDllLoadDir);
        } else {
            SetDllDirectoryW(wdir.c_str());   // (Windows 7 without the update: the older way)
            m = LoadLibraryExW(wlib.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
            SetDllDirectoryW(nullptr);
        }
        if (m) { lib.h = (void*)m; lib.path = n; fprintf(stderr, "radio library: %s\n", n.c_str()); fflush(stderr); return true; }
        fprintf(stderr, "radio library %s is there but does not load (Windows error %lu)\n", n.c_str(), (unsigned long)GetLastError());
        fflush(stderr);
    }
#endif
    return lib.open(names);
}

struct Found { int serial; std::string model; };

// What a start or a retune sets
struct Setup {
    double centreHz = 0;
    int step = 0;            // the rate is the base rate divided by 2^step
    double refDbm = 0;
    bool extRef = false;     // an external 10 MHz on the reference input
    bool extRefWas = false;  // the reference input was switched on by an earlier setUp of this source
};

// One of the three libraries, loaded once. Its calls take turns under `mu`; the devices it has open are kept here.
struct ShApi {
    const char* tag;          // "bb", "sp", "sm": the start of nativeArgs
    const char* family;       // for the messages
    double baseRateHz;
    int steps;                // the rates are baseRateHz / 2^k, k < steps
    sh::Status adcOverflow;   // the warning a read returns when the input was clipped

    bool ok = false;
    std::mutex mu;                       // every call of the library, and the fields below
    std::map<int, int> handles;          // serial -> the handle of a device that is open
    std::map<int, std::string> models;   // serial -> the model of a device that is open (the library no longer lists it then)
    std::set<int> streaming;             // the serials a source of this program streams from
    std::vector<Found> last;             // the last list
    size_t logged = (size_t)-1;          // the device count that was last written to the log
    DynLib lib;

    ShApi(const char* t, const char* f, double base, int n, sh::Status over) : tag(t), family(f), baseRateHz(base), steps(n), adcOverflow(over) {}
    virtual ~ShApi() = default;   // (the devices are not closed at the end of the program: they end with it)

    virtual std::vector<Found> list() = 0;                               // (mu) the devices that are not open in this program
    virtual sh::Status open(int serial, int& device) = 0;                // (mu)
    virtual void close(int device) = 0;                                  // (mu)
    virtual void abort(int device) = 0;                                  // (mu) ends the stream; the device stays open
    // (mu, the stream ended) everything of `su`. False with `err` when the device cannot run with it; what it only limits goes to
    // `err` as a note. refTaken: the reference level was accepted.
    virtual bool setUp(int device, const std::string& model, const Setup& su, std::string& err, bool& refTaken) = 0;
    virtual sh::Status start(int device) = 0;                            // (mu) the stream runs with what setUp set
    virtual sh::Status rate(int device, double& sampleRate) = 0;         // (mu, streaming)
    virtual sh::Status fetch(int device, float* iq, int pairs, bool& loss) = 0;   // (mu, streaming) blocks until the pairs are there
    virtual double bandwidthFor(int step) const = 0;
    virtual double minHz(const std::string& model) const = 0;
    virtual double maxHz(const std::string& model) const = 0;

    std::string text(sh::Status s) const {
        const char* t = errorString_ ? errorString_(s) : nullptr;
        char b[32];
        snprintf(b, sizeof b, " (%d)", (int)s);
        return std::string(t && *t ? t : "error") + b;
    }
    std::string who(const std::string& model, int serial) const { return "Signal Hound " + model + " " + std::to_string(serial); }

protected:
    sh::ErrorStringFn errorString_ = nullptr;
    sh::VersionFn version_ = nullptr;
    void logVersion() const {
        if (!ok || !version_) return;
        const char* v = version_();
        fprintf(stderr, "Signal Hound: %s API %s\n", family, v && *v ? v : "(no version)");
        fflush(stderr);
    }
};

// ---- BB60A / BB60C / BB60D
struct BbApi : ShApi {
    sh::BbListFn List = nullptr;
    sh::OpenBySerialFn Open = nullptr;
    sh::DeviceFn Close = nullptr, Abort = nullptr;
    sh::BbGainAttenFn GainAtten = nullptr;
    sh::SetDoubleFn RefLevel = nullptr, Centre = nullptr;
    sh::BbConfigureIqFn ConfigureIq = nullptr;
    sh::SetIntFn DataType = nullptr;
    sh::BbTwoWordsFn Initiate = nullptr, ConfigureIo = nullptr;   // (ConfigureIo is optional: the reference input)
    sh::GetIqParametersFn Parameters = nullptr;
    sh::BbGetIqFn GetIq = nullptr;

    BbApi() : ShApi("bb", "BB60", 40e6, 14, sh::kBbAdcOverflow) {
        if (nativeDisabled() || !shLoad(lib, "bb_api")) return;
        ok = lib.get(List, "bbGetSerialNumberList2") && lib.get(Open, "bbOpenDeviceBySerialNumber") && lib.get(Close, "bbCloseDevice") &&
             lib.get(Abort, "bbAbort") && lib.get(GainAtten, "bbConfigureGainAtten") && lib.get(RefLevel, "bbConfigureRefLevel") &&
             lib.get(Centre, "bbConfigureIQCenter") && lib.get(ConfigureIq, "bbConfigureIQ") && lib.get(DataType, "bbConfigureIQDataType") &&
             lib.get(Initiate, "bbInitiate") && lib.get(Parameters, "bbQueryIQParameters") && lib.get(GetIq, "bbGetIQUnpacked");
        lib.opt(ConfigureIo, "bbConfigureIO");
        lib.opt(errorString_, "bbGetErrorString");
        lib.opt(version_, "bbGetAPIVersion");
        logVersion();
    }
    std::vector<Found> list() override {
        std::vector<Found> v;
        int serials[sh::kBbMaxDevices] = {}, types[sh::kBbMaxDevices] = {}, n = 0;
        if (List(serials, types, &n) < 0) return v;
        for (int i = 0; i < n && i < sh::kBbMaxDevices; i++)
            v.push_back({serials[i], types[i] == sh::kBbTypeBb60a ? "BB60A" : types[i] == sh::kBbTypeBb60c ? "BB60C" : types[i] == sh::kBbTypeBb60d ? "BB60D" : "BB60"});
        return v;
    }
    sh::Status open(int serial, int& device) override { return Open(&device, serial); }
    void close(int device) override { Close(device); }
    void abort(int device) override { Abort(device); }
    bool setUp(int device, const std::string& model, const Setup& su, std::string& err, bool& refTaken) override {
        sh::Status st = GainAtten(device, sh::kAuto, sh::kAuto);
        if (st >= 0) st = RefLevel(device, su.refDbm);
        refTaken = st >= 0;
        if (!refTaken) addNote(err, "Signal Hound " + model + ": the device refused the reference level: " + text(st) + ": the gain slider has no effect");
        if ((st = Centre(device, su.centreHz)) < 0) { err = "Signal Hound " + model + ": the device refused " + mhz(su.centreHz) + ": " + text(st); return false; }
        if ((st = ConfigureIq(device, 1 << su.step, bandwidthFor(su.step))) < 0) { err = "Signal Hound " + model + ": the rate was refused: " + text(st); return false; }
        if ((st = DataType(device, sh::kData32fc)) < 0) { err = "Signal Hound " + model + ": the sample type was refused: " + text(st); return false; }
        // the 10 MHz input is port 1; it is only touched when the setting asks for it, or to switch it off again
        if (su.extRef || su.extRefWas) {
            const bool d = model == "BB60D", c = model == "BB60C";
            if (!ConfigureIo || !(c || d)) { if (su.extRef) addNote(err, "Signal Hound " + model + ": no external reference with this device or this version of the API"); }
            else if ((st = ConfigureIo(device, su.extRef ? (d ? sh::kBb60dPort1RefIn : sh::kBb60cPort1RefIn) : 0u, 0u)) < 0)
                addNote(err, "Signal Hound " + model + ": the reference input was not set: " + text(st));
        }
        return true;
    }
    sh::Status start(int device) override { return Initiate(device, sh::kBbStreaming, sh::kBbStreamIq); }
    sh::Status rate(int device, double& sampleRate) override { double bw = 0; return Parameters(device, &sampleRate, &bw); }
    sh::Status fetch(int device, float* iq, int pairs, bool& loss) override {
        int remaining = 0, lost = 0, sec = 0, nano = 0;
        const sh::Status st = GetIq(device, iq, pairs, nullptr, 0, 0, &remaining, &lost, &sec, &nano);
        loss = lost != 0;
        return st;
    }
    // the widest bandwidth the manual gives for each decimation ("I/Q filtering and bandwidth limitations")
    double bandwidthFor(int step) const override {
        static const double k[14] = {27e6, 17.8e6, 8e6, 3.75e6, 2e6, 1e6, 0.5e6, 0.25e6, 140e3, 65e3, 30e3, 15e3, 8e3, 4e3};
        return k[std::clamp(step, 0, 13)];
    }
    double minHz(const std::string&) const override { return 9e3; }
    double maxHz(const std::string& model) const override { return model == "BB60D" ? 6.4e9 : 6e9; }
};

// The reference level, the centre, the decimation and the reference input of the SP and the SM API, which share their shape
template <class Api> bool setUpSpSm(Api& a, int device, const std::string& model, const Setup& su, std::string& err, bool& refTaken) {
    sh::Status st = a.Attenuator(device, sh::kAuto);
    if (st >= 0) st = a.RefLevel(device, su.refDbm);
    refTaken = st >= 0;
    if (!refTaken) addNote(err, "Signal Hound " + model + ": the device refused the reference level: " + a.text(st) + ": the gain slider has no effect");
    if ((st = a.Centre(device, su.centreHz)) < 0) { err = "Signal Hound " + model + ": the device refused " + mhz(su.centreHz) + ": " + a.text(st); return false; }
    if ((st = a.Decimation(device, 1 << su.step)) < 0) { err = "Signal Hound " + model + ": the rate was refused: " + a.text(st); return false; }
    if ((st = a.DataType(device, sh::kData32fc)) < 0) { err = "Signal Hound " + model + ": the sample type was refused: " + a.text(st); return false; }
    if (a.Reference) {
        if ((st = a.Reference(device, su.extRef ? sh::kRefExternal : sh::kRefInternal)) < 0 && (su.extRef || su.extRefWas))
            addNote(err, "Signal Hound " + model + ": the reference input was not set: " + a.text(st));
    } else if (su.extRef) addNote(err, "Signal Hound " + model + ": no external reference with this version of the API");
    return true;
}
template <class Api> sh::Status readSpSm(Api& a, int device, float* iq, int pairs, bool& loss) {
    int lost = 0, remaining = 0;
    int64_t ns = 0;
    const sh::Status st = a.GetIq(device, iq, pairs, nullptr, 0, &ns, sh::kFalse, &lost, &remaining);
    loss = lost != 0;
    return st;
}

// ---- SP145
struct SpApi : ShApi {
    sh::SpListFn List = nullptr;
    sh::OpenBySerialFn Open = nullptr;
    sh::DeviceFn Close = nullptr, Abort = nullptr;
    sh::SetIntFn Attenuator = nullptr, Decimation = nullptr, DataType = nullptr, Configure = nullptr;
    sh::SetIntFn Reference = nullptr, SoftwareFilter = nullptr;   // optional
    sh::SetDoubleFn RefLevel = nullptr, Centre = nullptr;
    sh::SetDoubleFn Bandwidth = nullptr;                          // optional
    sh::GetIqParametersFn Parameters = nullptr;
    sh::GetIqFn GetIq = nullptr;

    // (61.44 Msps; the manual's table of rates ends at 1/4096)
    SpApi() : ShApi("sp", "SP145", 61.44e6, 13, sh::kSpAdcOverflow) {
        if (nativeDisabled() || !shLoad(lib, "sp_api")) return;
        ok = lib.get(List, "spGetDeviceList") && lib.get(Open, "spOpenDeviceBySerial") && lib.get(Close, "spCloseDevice") && lib.get(Abort, "spAbort") &&
             lib.get(Attenuator, "spSetAttenuator") && lib.get(RefLevel, "spSetRefLevel") && lib.get(Centre, "spSetIQCenterFreq") &&
             lib.get(Decimation, "spSetIQSampleRate") && lib.get(DataType, "spSetIQDataType") && lib.get(Configure, "spConfigure") &&
             lib.get(Parameters, "spGetIQParameters") && lib.get(GetIq, "spGetIQ");
        lib.opt(Reference, "spSetReference");
        lib.opt(SoftwareFilter, "spSetIQSoftwareFilter");
        lib.opt(Bandwidth, "spSetIQBandwidth");
        lib.opt(errorString_, "spGetErrorString");
        lib.opt(version_, "spGetAPIVersion");
        logVersion();
    }
    std::vector<Found> list() override {
        std::vector<Found> v;
        int serials[sh::kSpMaxDevices] = {}, n = sh::kSpMaxDevices;
        if (List(serials, &n) < 0) return v;
        for (int i = 0; i < n && i < sh::kSpMaxDevices; i++) v.push_back({serials[i], "SP145"});
        return v;
    }
    sh::Status open(int serial, int& device) override { return Open(&device, serial); }
    void close(int device) override { Close(device); }
    void abort(int device) override { Abort(device); }
    bool setUp(int device, const std::string& model, const Setup& su, std::string& err, bool& refTaken) override {
        if (!setUpSpSm(*this, device, model, su, err, refTaken)) return false;
        // the software filter: it takes the local oscillator's feedthrough out at the full rate, and sets the bandwidth
        if (SoftwareFilter) SoftwareFilter(device, sh::kTrue);
        if (Bandwidth) Bandwidth(device, bandwidthFor(su.step));
        return true;
    }
    sh::Status start(int device) override { return Configure(device, sh::kSpModeIqStreaming); }
    sh::Status rate(int device, double& sampleRate) override { double bw = 0; return Parameters(device, &sampleRate, &bw); }
    sh::Status fetch(int device, float* iq, int pairs, bool& loss) override { return readSpSm(*this, device, iq, pairs, loss); }
    double bandwidthFor(int step) const override { return 40e6 / double(1 << step); }   // (the SP145's 40 MHz at the full rate; the API limits what it cannot do)
    double minHz(const std::string&) const override { return 9e3; }
    double maxHz(const std::string&) const override { return 15e9; }
};

// ---- SM200A / SM200B / SM435B on USB
struct SmApi : ShApi {
    sh::SmListFn List = nullptr;
    sh::OpenBySerialFn Open = nullptr;
    sh::DeviceFn Close = nullptr, Abort = nullptr;
    sh::SetIntFn Attenuator = nullptr, Decimation = nullptr, DataType = nullptr, Configure = nullptr;
    sh::SetIntFn Reference = nullptr, BaseRate = nullptr;         // optional
    sh::SetDoubleFn RefLevel = nullptr, Centre = nullptr;
    sh::SmBandwidthFn Bandwidth = nullptr;                        // optional
    sh::GetIqParametersFn Parameters = nullptr;
    sh::GetIqFn GetIq = nullptr;

    SmApi() : ShApi("sm", "SM200", 50e6, 13, sh::kSmAdcOverflow) {
        if (nativeDisabled() || !shLoad(lib, "sm_api")) return;
        ok = lib.get(List, "smGetDeviceList2") && lib.get(Open, "smOpenDeviceBySerial") && lib.get(Close, "smCloseDevice") && lib.get(Abort, "smAbort") &&
             lib.get(Attenuator, "smSetAttenuator") && lib.get(RefLevel, "smSetRefLevel") && lib.get(Centre, "smSetIQCenterFreq") &&
             lib.get(Decimation, "smSetIQSampleRate") && lib.get(DataType, "smSetIQDataType") && lib.get(Configure, "smConfigure") &&
             lib.get(Parameters, "smGetIQParameters") && lib.get(GetIq, "smGetIQ");
        lib.opt(Reference, "smSetReference");
        lib.opt(BaseRate, "smSetIQBaseSampleRate");
        lib.opt(Bandwidth, "smSetIQBandwidth");
        lib.opt(errorString_, "smGetErrorString");
        lib.opt(version_, "smGetAPIVersion");
        logVersion();
    }
    std::vector<Found> list() override {
        std::vector<Found> v;
        int serials[sh::kSmMaxDevices] = {}, types[sh::kSmMaxDevices] = {}, n = 0;
        if (List(serials, types, &n) < 0) return v;
        for (int i = 0; i < n && i < sh::kSmMaxDevices; i++) {
            // (the list has the USB devices only; a 10 GbE model on its USB port is not one this driver can stream from)
            if (types[i] == sh::kSmTypeSm200c || types[i] == sh::kSmTypeSm435c) continue;
            v.push_back({serials[i], types[i] == sh::kSmTypeSm200a ? "SM200A" : types[i] == sh::kSmTypeSm200b ? "SM200B" : types[i] == sh::kSmTypeSm435b ? "SM435B" : "SM200"});
        }
        return v;
    }
    sh::Status open(int serial, int& device) override { return Open(&device, serial); }
    void close(int device) override { Close(device); }
    void abort(int device) override { Abort(device); }
    bool setUp(int device, const std::string& model, const Setup& su, std::string& err, bool& refTaken) override {
        if (BaseRate) BaseRate(device, sh::kSmBaseRateNative);   // 50 Msps (the other base rate is 61.44 Msps)
        if (!setUpSpSm(*this, device, model, su, err, refTaken)) return false;
        if (Bandwidth) Bandwidth(device, sh::kTrue, bandwidthFor(su.step));
        return true;
    }
    sh::Status start(int device) override { return Configure(device, sh::kSmModeIqStreaming); }
    sh::Status rate(int device, double& sampleRate) override { double bw = 0; return Parameters(device, &sampleRate, &bw); }
    sh::Status fetch(int device, float* iq, int pairs, bool& loss) override { return readSpSm(*this, device, iq, pairs, loss); }
    // the widest bandwidth with the software filter on, for USB devices ("I/Q sample rates")
    double bandwidthFor(int step) const override { return step == 0 ? 41.5e6 : 38.4e6 / double(1 << step); }
    double minHz(const std::string&) const override { return 100e3; }
    double maxHz(const std::string& model) const override { return model.rfind("SM435", 0) == 0 ? 44.2e9 : 20.6e9; }
};

BbApi& bbApi() { static BbApi a; return a; }
SpApi& spApi() { static SpApi a; return a; }
SmApi& smApi() { static SmApi a; return a; }
ShApi* apiFor(const std::string& tag) {
    if (tag == "bb") return &bbApi();
    if (tag == "sp") return &spApi();
    if (tag == "sm") return &smApi();
    return nullptr;
}

std::vector<RadioSetting> shSettings() {
    std::vector<RadioSetting> v = {ppmSetting(0.01)};
    v.push_back(choiceSetting("clock", "Frequency reference",
                              "Internal: the device's own oscillator. External: a 10 MHz signal on the device's reference input\n"
                              "(a BB60A has none). Changing it restarts the stream.",
                              {"internal", "external"}, {"Internal", "External 10 MHz"}, "internal"));
    return v;
}

// "bb|BB60D|12345678" -> the library, the model, the serial
bool splitArgs(const std::string& a, std::string& tag, std::string& model, int& serial) {
    const size_t b1 = a.find('|'), b2 = b1 == std::string::npos ? b1 : a.find('|', b1 + 1);
    if (b2 == std::string::npos) return false;
    tag = a.substr(0, b1);
    model = a.substr(b1 + 1, b2 - b1 - 1);
    const std::string num = a.substr(b2 + 1);
    if (num.empty() || num.size() > 9 || num.find_first_not_of("0123456789") != std::string::npos) return false;
    serial = std::stoi(num);
    return !model.empty();
}

class SignalHoundSource : public NativeSource {
public:
    SignalHoundSource(ShApi& api, std::string model, int serial) : api_(api), model_(std::move(model)), serial_(serial) {}
    ~SignalHoundSource() override { stop(); }

protected:
    bool openDevice(const TuneSettings& s, std::string& err) override {
        if (!api_.ok) { err = kMissingMsg; openFailure_ = OpenFailure::Final; return false; }
        std::lock_guard<std::mutex> lk(api_.mu);
        if (api_.streaming.count(serial_) && !mine_) { err = who() + ": the device is already in use in this program"; openFailure_ = OpenFailure::Final; return false; }
        const auto it = api_.handles.find(serial_);
        if (it != api_.handles.end()) h_ = it->second;
        else {
            int h = -1;
            const sh::Status st = api_.open(serial_, h);
            if (st < 0) { err = who() + ": the device did not open: " + api_.text(st) + ". Is it unplugged, or in use by Spike or another program?"; return false; }
            h_ = h;
            api_.handles[serial_] = h;
            api_.models[serial_] = model_;
            fprintf(stderr, "Signal Hound: opened %s %d\n", model_.c_str(), serial_);
            fflush(stderr);
        }
        return apply(s, err);
    }
    bool configure(const TuneSettings& s, std::string& err, bool live) override {
        std::lock_guard<std::mutex> lk(api_.mu);
        if (!mine_) return false;
        // (live: the stream thread runs and waits for api_.mu. Either way the stream is ended, set and started again: see the top of this file)
        if (live && !changed(s)) return true;
        return apply(s, err);
    }
    void closeDevice() override {
        if (!api_.ok) return;
        std::lock_guard<std::mutex> lk(api_.mu);
        halt();
        if (lost_) { drop(); lost_ = false; }
    }
    void streamLoop() override {
        bool saidLoss = false, saidOver = false;
        while (run_) {
            sh::Status st;
            bool loss = false;
            {
                std::lock_guard<std::mutex> lk(api_.mu);
                if (!mine_) return;
                st = api_.fetch(h_, buf_.data(), block_, loss);
                if (st >= 0) {
                    const float sc = scale_;
                    conv_.resize((size_t)block_);
                    for (int k = 0; k < block_; k++) conv_[(size_t)k] = cf32(buf_[2 * (size_t)k] * sc, buf_[2 * (size_t)k + 1] * sc);
                }
            }
            if (st < 0) {
                if (run_) { fprintf(stderr, "%s: the stream ended: %s\n", who().c_str(), api_.text(st).c_str()); fflush(stderr); }
                lost_ = true;
                return;   // (NativeSource opens it again every second until it is back)
            }
            scrubNonFinite(conv_.data(), conv_.size());
            push(conv_.data(), conv_.size());
            // said once per start: lost samples, and an input that was clipped (the level meter shows the rest)
            if (loss && !saidLoss) {
                saidLoss = true;
                fprintf(stderr, "%s: samples were lost: at this rate the USB port or the computer does not keep up\n", who().c_str());
                fflush(stderr);
            }
            if (st == api_.adcOverflow && !saidOver) {
                saidOver = true;
                fprintf(stderr, "%s: the input is overdriven (ADC overflow): lower the gain\n", who().c_str());
                fflush(stderr);
            }
        }
    }

private:
    std::string who() const { return api_.who(model_, serial_); }
    // The step for a rate: the slowest at or above it (the fastest when it is beyond that)
    int stepFor(double want) const {
        int k = 0;
        while (k + 1 < api_.steps && api_.baseRateHz / double(1 << (k + 1)) >= want * 0.999) k++;
        return k;
    }
    // what a setting asks for
    static double centreOf(const TuneSettings& s) { return ppmCorrectedHz(std::max(s.centerHz, 0.0), radioPpm(s)); }   // (the APIs have no frequency correction)
    static double refOf(const TuneSettings& s) { return kRefTopDbm - std::clamp(s.gainDb, 0.0, kGainMaxDb); }
    static bool extRefOf(const TuneSettings& s) { return radioOption(s, "clock", "internal") == "external"; }
    // (api_.mu) whether a retune asks for something else than the device runs with
    bool changed(const TuneSettings& s) const {
        return std::fabs(centreOf(s) - centreSet_) > 0.5 || std::fabs(refOf(s) - refSet_) > 0.01 || extRefOf(s) != extRefSet_;
    }
    // (api_.mu, the device open) ends the stream if it runs, sets everything and starts it
    bool apply(const TuneSettings& s, std::string& err) {
        if (mine_) api_.abort(h_);
        const double want = s.sampleRate > 0 ? s.sampleRate : 2.5e6;
        Setup su;
        su.centreHz = centreOf(s);
        su.step = stepFor(want);
        su.refDbm = refOf(s);
        su.extRef = extRefOf(s);
        su.extRefWas = extRefSet_;
        bool refTaken = false;
        if (!api_.setUp(h_, model_, su, err, refTaken)) { giveUp(); return false; }
        const sh::Status st = api_.start(h_);
        if (st < 0) { err = who() + ": the IQ stream did not start: " + api_.text(st); giveUp(); return false; }
        addNote(err, freqSpecNote(("Signal Hound " + model_).c_str(), s.centerHz, api_.minHz(model_), api_.maxHz(model_)));
        double sr = 0;
        if (api_.rate(h_, sr) < 0 || !(sr > 0)) sr = api_.baseRateHz / double(1 << su.step);
        rate_ = sr;
        requested_ = s.sampleRate;
        checkRate(s.sampleRate, err);
        centreSet_ = su.centreHz;
        refSet_ = su.refDbm;
        extRefSet_ = su.extRef;
        if (refTaken) scale_ = float(std::pow(10.0, -su.refDbm / 20.0));   // sqrt(mW) -> 1.0 at the reference level
        // a block is about a fiftieth of a second (the read waits for it)
        block_ = std::clamp(int(sr / 50.0), 256, 1 << 17);
        buf_.assign(2 * (size_t)block_, 0.f);
        mine_ = true;
        api_.streaming.insert(serial_);
        fprintf(stderr, "%s streams at %.6g Msps on %.6f MHz (bandwidth %.6g MHz, reference level %.4g dBm)\n", who().c_str(), sr / 1e6, su.centreHz / 1e6, api_.bandwidthFor(su.step) / 1e6, su.refDbm);
        fflush(stderr);
        return true;
    }
    // (api_.mu) the stream is ended; the device stays open (see the top of this file). Safe twice.
    void halt() {
        if (!mine_) return;
        api_.abort(h_);
        mine_ = false;
        api_.streaming.erase(serial_);
    }
    // (api_.mu) the device is closed, so that the next open looks for it again
    void drop() {
        const auto it = api_.handles.find(serial_);
        if (it == api_.handles.end()) return;
        api_.close(it->second);
        api_.handles.erase(it);
        api_.models.erase(serial_);
        h_ = -1;
    }
    // (api_.mu) a start that failed: nothing streams, and the device is let go of
    void giveUp() {
        mine_ = false;
        api_.streaming.erase(serial_);
        drop();
    }

    ShApi& api_;
    std::string model_;
    int serial_;
    int h_ = -1;                    // (api_.mu) the handle of the open device
    bool mine_ = false;             // (api_.mu) this source has the device streaming
    bool lost_ = false;             // the stream ended by itself: the device is closed at the close
    float scale_ = 1;               // (api_.mu) sqrt(mW) -> 1.0 at the reference level
    double centreSet_ = -1, refSet_ = 1e9;   // (api_.mu) what the device was last set to
    bool extRefSet_ = false;
    int block_ = 4096;              // (api_.mu) the pairs of one read
    std::vector<float> buf_;        // (api_.mu) one block of I/Q pairs
};

void listFamily(ShApi& api, std::vector<DeviceInfo>& out) {
    if (!api.ok) return;
    std::lock_guard<std::mutex> lk(api.mu);
    // the library is not asked for its list while one of its devices streams: the last list stands
    std::vector<Found> found = api.streaming.empty() ? api.list() : api.last;
    // the library lists the devices this program has not opened: the open ones are added from what is kept here
    for (const auto& m : api.models) {
        bool there = false;
        for (const auto& f : found) there = there || f.serial == m.first;
        if (!there) found.push_back({m.first, m.second});
    }
    api.last = found;
    if (found.size() != api.logged) {
        api.logged = found.size();
        fprintf(stderr, "Signal Hound: the %s API lists %zu device(s)\n", api.family, found.size());
        fflush(stderr);
    }
    for (const auto& f : found) {
        DeviceInfo d;
        d.kind = DeviceInfo::Native;
        d.board = "signalhound";
        d.serial = std::to_string(f.serial);
        d.nativeArgs = std::string(api.tag) + "|" + f.model + "|" + d.serial;
        d.name = "Signal Hound " + f.model + " " + d.serial + " (experimental)";
        d.minRateHz = api.baseRateHz / double(1 << (api.steps - 1));
        d.maxRateHz = api.baseRateHz;
        d.gainMinDb = 0; d.gainMaxDb = kGainMaxDb;
        d.gainNote = "Signal Hound: the gain sets the reference level, 0 dB = +20 dBm, each dB more is 1 dB lower, up to 60 dB = -40 dBm (the attenuator "
                     "and the amplifier follow it; below -40 dBm a BB60D adds no sensitivity); a new level restarts the stream";
        d.minFreqHz = api.minHz(f.model); d.maxFreqHz = api.maxHz(f.model);
        d.settings = shSettings();
        out.push_back(d);
    }
}

} // namespace

bool signalHoundApiInstalled() { return bbApi().ok || spApi().ok || smApi().ok; }

// ------------------------------------------------------------------ the list

void listSignalHound(std::vector<DeviceInfo>& out) {
    listFamily(bbApi(), out);
    listFamily(spApi(), out);
    listFamily(smApi(), out);
}

std::unique_ptr<IqSource> makeSignalHound(const DeviceInfo& d) {
    std::string tag, model;
    int serial = 0;
    if (!splitArgs(d.nativeArgs, tag, model, serial)) return nullptr;
    ShApi* api = apiFor(tag);
    if (!api) return nullptr;
    return std::make_unique<SignalHoundSource>(*api, model, serial);
}

} // namespace native
} // namespace dect2

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Native driver for Signal Hound's USB devices through Signal Hound's device APIs. The spectrum analysers as receivers: the BB60A / BB60C
// / BB60D (bb_api), the SP145 (sp_api) and the SM200A / SM200B / SM435B (sm_api). The vector signal generators VSG60A / VSG200 as
// transmitters (vsg_api, at the end of this file). OnAir does not ship the libraries: the user gets them with Spike or with Signal
// Hound's SDK, and they are loaded at run time (native_common.h). The functions used are declared in signalhound_api_min.h. The three
// analyser APIs are separate libraries with the same shape, so each is a small adapter below and one source class drives all three. A
// library that is missing only takes its own family out of the list.
//
// What the API manuals say, and what this driver does with it:
// - "IQ streaming" hands out float I/Q pairs scaled so that I*I + Q*Q is the power in mW, at the family's base rate divided by a power
//   of two: 40 Msps for a BB60 and 61.44 Msps for an SP145 (down to 1/8192), 50 or 61.44 Msps for an SM200 / SM435 on USB (down to
//   1/4096). OnAir takes the slowest of them at or above the rate that was asked for, with the widest bandwidth the manual gives for it.
// - The gain slider is the reference level (0 dB = +20 dBm, the APIs' highest; each dB more is 1 dB lower) with the attenuator and
//   the gain left to the API, and the samples are scaled so that a signal at the reference level is 1.0.
// - A setting only counts at the next configure, which ends the stream that runs: so every retune stops the stream, sets the values
//   and starts it again. The samples have a gap there (about 60 ms). The reference level is the exception: the device is set to it in
//   steps of 5 dB, with a hold, and the rest is the scale of the samples (deviceRef and heldRef below), so a small gain change costs
//   no gap.
// - The APIs are not thread safe: every call of one library takes its turn under that library's mutex.
// - Opening a device takes seconds, so a device stays open from its first start to the end of the program: a stop only ends the stream.
// - The converter sees more than the stream's bandwidth, and a strong signal outside it overdrives it without a sample near full
//   scale. The read then returns the API's "ADC overflow": those samples are counted (IqSource::adcOverloadSamples) and the engine
//   takes them as clipped.
// - OnAir's automatic gain is off for these devices (DeviceInfo::noAutoGain): it reads calibrated floats as gain that is wasted at
//   every setting.
//
// Measured on a BB60D (BB API 5.0.9) and an SP145 (SP API 1.0.9), both of Spike 4.0.18, on Windows 11 and USB 3 (docs/SIGNAL-HOUND.md
// has the numbers):
// - Opening takes 1.5 s (BB60D) and 0.6 s (SP145); a configure 10 to 50 ms and the first block 20 to 45 ms after it.
// - The rates are exact, fourteen for each (the SP145 has the 1/8192 step that its manual's table leaves out), and the bandwidths
//   asked for are taken as they are.
// - The full rates arrive without loss: 60 s at 40 Msps, 10 s at 61.44 Msps.
// - I and Q are in their places, and the two devices on one antenna read the same station within 0.6 dB.
// - The library no longer lists a device this program has open, and lists one another program has open (its open then fails).
// - The noise falls with the reference level in steps of about 10 dB and stops at -30 to -40 dBm (BB60D) and at -20 dBm (SP145):
//   the gain ends at 60 and at 50 dB.
// - A reset at the open: the BB60D is back after 7.7 s, the SP145 after 11.3 s.
// - Unplugged while streaming: the read fails, and the device opens again once it is back.
// The SM200 / SM435 were NOT run on a device: their adapter is written from the manuals and headers of Signal Hound's SDK (the
// library of Spike loads and has every function used here) and runs against a fake (tests/source/signalhound_fake.cpp).
// Not covered at all: the SM200C / SM435C on 10 GbE, GPS time stamps and triggers.
#include "native_common.h"
#include "signalhound_api_min.h"
#include <atomic>
#include <map>
#include <set>

namespace dect2 {
namespace native {

namespace sh = dect2::sighound;

namespace {

constexpr double kRefTopDbm = 20;      // gain 0 dB = this reference level (the APIs' highest)
constexpr double kRefStepDb = 5;       // the device is set to reference levels on this grid (see deviceRef)
constexpr double kRefHoldDb = 8;       // ... and stays on one while the level asked for is less than this below it (see heldRef)
constexpr double kLteBaseHz = 61.44e6; // the SM200's other base rate
constexpr const char* kMissingMsg =
    "Signal Hound API is not installed: the BB60, SP145 and SM200 need Signal Hound's API library (bb_api, sp_api or sm_api), which "
    "comes with Spike and with Signal Hound's SDK, from signalhound.com. Install Spike, then restart OnAir SDR. docs/SIGNAL-HOUND.md";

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
    bool presel = true;      // the preselector filters (SM200 / SM435, SP145B)
    bool gps = false;        // the timebase follows the GPS once it is locked (SP145, SM200 / SM435)
    bool lte = false;        // SM200 / SM435 on USB: the 61.44 Msps base rate instead of 50 Msps
};

// One of the three libraries, loaded once. Its calls take turns under `mu`; the devices it has open are kept here.
struct ShApi {
    const char* tag;          // "bb", "sp", "sm": the start of nativeArgs
    const char* family;       // for the messages
    double baseRateHz;
    int steps;                // the rates are baseRateHz / 2^k, k < steps
    sh::Status adcOverflow;   // the warning a read returns when the input was clipped
    double gainMaxDb;         // the gain at which the reference level stops adding sensitivity (see the top of this file)
    bool hasPresel = false, hasGps = false, hasLte = false, hasPreset = false;   // what this family's library offers

    bool ok = false;
    std::mutex mu;                       // every call of the library, and the fields below
    std::map<int, int> handles;          // serial -> the handle of a device that is open
    std::map<int, std::string> models;   // serial -> the model of a device that is open (the library no longer lists it then)
    std::set<int> streaming;             // the serials a source of this program streams from
    std::vector<Found> last;             // the last list
    size_t logged = (size_t)-1;          // the device count that was last written to the log
    DynLib lib;

    ShApi(const char* t, const char* f, double base, int n, sh::Status over, double gainMax) : tag(t), family(f), baseRateHz(base), steps(n), adcOverflow(over), gainMaxDb(gainMax) {}
    virtual ~ShApi() = default;   // (the devices are not closed at the end of the program: they end with it)

    virtual std::vector<Found> list() = 0;                               // (mu) the devices that are not open in this program
    virtual sh::Status open(int serial, int& device) = 0;                // (mu)
    virtual void close(int device) = 0;                                  // (mu)
    virtual void abort(int device) = 0;                                  // (mu) ends the stream; the device stays open
    // (mu) a full reset of the device, as a power cycle; the handle is closed by it, and the device is to be opened again once it is back
    virtual sh::Status preset(int device) = 0;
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
    sh::DeviceFn Preset = nullptr;                                // optional
    sh::BbGainAttenFn GainAtten = nullptr;
    sh::SetDoubleFn RefLevel = nullptr, Centre = nullptr;
    sh::BbConfigureIqFn ConfigureIq = nullptr;
    sh::SetIntFn DataType = nullptr;
    sh::BbTwoWordsFn Initiate = nullptr, ConfigureIo = nullptr;   // (ConfigureIo is optional: the reference input)
    sh::GetIqParametersFn Parameters = nullptr;
    sh::BbGetIqFn GetIq = nullptr;

    BbApi() : ShApi("bb", "BB60", 40e6, 14, sh::kBbAdcOverflow, 60) {
        if (nativeDisabled() || !shLoad(lib, "bb_api")) return;
        ok = lib.get(List, "bbGetSerialNumberList2") && lib.get(Open, "bbOpenDeviceBySerialNumber") && lib.get(Close, "bbCloseDevice") &&
             lib.get(Abort, "bbAbort") && lib.get(GainAtten, "bbConfigureGainAtten") && lib.get(RefLevel, "bbConfigureRefLevel") &&
             lib.get(Centre, "bbConfigureIQCenter") && lib.get(ConfigureIq, "bbConfigureIQ") && lib.get(DataType, "bbConfigureIQDataType") &&
             lib.get(Initiate, "bbInitiate") && lib.get(Parameters, "bbQueryIQParameters") && lib.get(GetIq, "bbGetIQUnpacked");
        lib.opt(ConfigureIo, "bbConfigureIO");
        hasPreset = lib.opt(Preset, "bbPreset");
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
    sh::Status preset(int device) override {   // (bbPreset power cycles the device and leaves the handle to the program)
        const sh::Status st = Preset ? Preset(device) : sh::Status(-1);
        Close(device);
        return st;
    }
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
    // (an SP145A has no preselector and refuses the call: that is only worth a word when the setting was moved)
    if (a.Preselector && (st = a.Preselector(device, su.presel ? sh::kTrue : sh::kFalse)) < 0 && !su.presel)
        addNote(err, "Signal Hound " + model + ": this device has no preselector to switch off");
    if (a.GpsUpdate && (st = a.GpsUpdate(device, su.gps ? sh::kTrue : sh::kFalse)) < 0 && su.gps)
        addNote(err, "Signal Hound " + model + ": the GPS setting was not taken: " + a.text(st));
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
    sh::SetIntFn Preselector = nullptr, GpsUpdate = nullptr;      // optional
    sh::DeviceFn Preset = nullptr;                                // optional
    sh::SetDoubleFn RefLevel = nullptr, Centre = nullptr;
    sh::SetDoubleFn Bandwidth = nullptr;                          // optional
    sh::GetIqParametersFn Parameters = nullptr;
    sh::GetIqFn GetIq = nullptr;

    // (61.44 Msps down to 1/8192: the manual's table of rates ends at 1/4096, the device has the fourteenth too)
    SpApi() : ShApi("sp", "SP145", 61.44e6, 14, sh::kSpAdcOverflow, 50) {
        if (nativeDisabled() || !shLoad(lib, "sp_api")) return;
        ok = lib.get(List, "spGetDeviceList") && lib.get(Open, "spOpenDeviceBySerial") && lib.get(Close, "spCloseDevice") && lib.get(Abort, "spAbort") &&
             lib.get(Attenuator, "spSetAttenuator") && lib.get(RefLevel, "spSetRefLevel") && lib.get(Centre, "spSetIQCenterFreq") &&
             lib.get(Decimation, "spSetIQSampleRate") && lib.get(DataType, "spSetIQDataType") && lib.get(Configure, "spConfigure") &&
             lib.get(Parameters, "spGetIQParameters") && lib.get(GetIq, "spGetIQ");
        lib.opt(Reference, "spSetReference");
        lib.opt(SoftwareFilter, "spSetIQSoftwareFilter");
        lib.opt(Bandwidth, "spSetIQBandwidth");
        hasPresel = lib.opt(Preselector, "spSetPreselector");
        hasGps = lib.opt(GpsUpdate, "spSetGPSTimebaseUpdate");
        hasPreset = lib.opt(Preset, "spPresetDevice");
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
    sh::Status preset(int device) override { return Preset ? Preset(device) : sh::Status(-1); }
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
    sh::SetIntFn Preselector = nullptr, GpsUpdate = nullptr;      // optional
    sh::DeviceFn Preset = nullptr;                                // optional
    sh::SetDoubleFn RefLevel = nullptr, Centre = nullptr;
    sh::SmBandwidthFn Bandwidth = nullptr;                        // optional
    sh::GetIqParametersFn Parameters = nullptr;
    sh::GetIqFn GetIq = nullptr;

    SmApi() : ShApi("sm", "SM200", 50e6, 13, sh::kSmAdcOverflow, 60) {
        if (nativeDisabled() || !shLoad(lib, "sm_api")) return;
        ok = lib.get(List, "smGetDeviceList2") && lib.get(Open, "smOpenDeviceBySerial") && lib.get(Close, "smCloseDevice") && lib.get(Abort, "smAbort") &&
             lib.get(Attenuator, "smSetAttenuator") && lib.get(RefLevel, "smSetRefLevel") && lib.get(Centre, "smSetIQCenterFreq") &&
             lib.get(Decimation, "smSetIQSampleRate") && lib.get(DataType, "smSetIQDataType") && lib.get(Configure, "smConfigure") &&
             lib.get(Parameters, "smGetIQParameters") && lib.get(GetIq, "smGetIQ");
        lib.opt(Reference, "smSetReference");
        hasLte = lib.opt(BaseRate, "smSetIQBaseSampleRate");
        hasPresel = lib.opt(Preselector, "smSetPreselector");
        hasGps = lib.opt(GpsUpdate, "smSetGPSTimebaseUpdate");
        hasPreset = lib.opt(Preset, "smPreset");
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
    sh::Status preset(int device) override { return Preset ? Preset(device) : sh::Status(-1); }
    bool setUp(int device, const std::string& model, const Setup& su, std::string& err, bool& refTaken) override {
        if (BaseRate) BaseRate(device, su.lte ? sh::kSmBaseRateLte : sh::kSmBaseRateNative);   // 61.44 or 50 Msps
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

std::vector<RadioSetting> shSettings(const ShApi& api) {
    std::vector<RadioSetting> v = {ppmSetting(0.01)};
    v.push_back(choiceSetting("clock", "Frequency reference",
                              "Internal: the device's own oscillator. External: a 10 MHz signal on the device's reference input\n"
                              "(a BB60A has none). Changing it restarts the stream.",
                              {"internal", "external"}, {"Internal", "External 10 MHz"}, "internal"));
    if (api.hasPresel)
        v.push_back(boolSetting("presel", "Preselector",
                                "The preselector filters in front of the mixer (SM200 / SM435 below 645 MHz, SP145B below 520 MHz; an SP145A has none).\n"
                                "On keeps strong signals of other bands out; off is for a span wider than a filter.", true));
    if (api.hasGps)
        v.push_back(boolSetting("gps", "Follow the GPS",
                                "The device corrects its frequency reference from its GPS receiver once that has a lock\n(a GPS antenna on the device)."));
    if (api.hasLte)
        v.push_back(boolSetting("lte", "LTE sample rates",
                                "The rates are 61.44 Msps divided by 1, 2, 4 ... (30.72, 15.36, 7.68 Msps: the rates LTE is sampled at)\n"
                                "instead of 50 Msps divided by the same.", false, true));
    if (api.hasPreset)
        v.push_back(boolSetting("reset", "Reset when opened",
                                "A full reset of the device, as unplugging it, before it is opened: for a device that got stuck.\n"
                                "It takes seconds (an SM200 about 20 s), at the first start only.", false, true));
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

    // The samples of the blocks the API marked "ADC overflow": the converter clips on what is outside the stream's bandwidth too, which
    // the samples themselves do not show
    uint64_t adcOverloadSamples() const override { return over_.load(std::memory_order_relaxed); }

protected:
    bool openDevice(const TuneSettings& s, std::string& err) override {
        if (!api_.ok) { err = kMissingMsg; openFailure_ = OpenFailure::Final; return false; }
        std::lock_guard<std::mutex> lk(api_.mu);
        if (api_.streaming.count(serial_) && !mine_) { err = who() + ": the device is already in use in this program"; openFailure_ = OpenFailure::Final; return false; }
        const auto it = api_.handles.find(serial_);
        if (it != api_.handles.end()) h_ = it->second;
        else {
            int h = -1;
            sh::Status st = api_.open(serial_, h);
            if (st >= 0 && api_.hasPreset && radioFlag(s, "reset")) {
                // the reset closes the device, which then needs its time to come back (a BB60 about 3 s, an SM200 about 20 s)
                fprintf(stderr, "%s: reset, as the radio settings ask for\n", who().c_str());
                fflush(stderr);
                const sh::Status rs = api_.preset(h);
                if (rs < 0) addNote(err, who() + ": the reset was refused: " + api_.text(rs));
                st = -1;
                for (int k = 0; k < 80 && st < 0 && !openCancelled(); k++) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(500));
                    st = api_.open(serial_, h);
                }
            }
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
        if (live && !changed(s)) {
            // a level inside the same step of the device: only the scale of the samples moves, the stream goes on
            if (refTaken_) scale_ = scaleFor(refOf(s));
            return true;
        }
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
            if (st == api_.adcOverflow) over_.fetch_add((uint64_t)block_, std::memory_order_relaxed);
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
    int stepFor(double want, double base) const {
        int k = 0;
        while (k + 1 < api_.steps && base / double(1 << (k + 1)) >= want * 0.999) k++;
        return k;
    }
    // what a setting asks for
    static double centreOf(const TuneSettings& s) { return ppmCorrectedHz(std::max(s.centerHz, 0.0), radioPpm(s)); }   // (the APIs have no frequency correction)
    double refOf(const TuneSettings& s) const { return kRefTopDbm - std::clamp(s.gainDb, 0.0, api_.gainMaxDb); }
    // The reference level the device is set to: the next multiple of 5 dB at or above the one asked for. The devices change their
    // attenuator and amplifier in steps of 5 or 10 dB, and every new level ends the stream: so the device moves in steps, and the rest
    // of the gain is the scale of the samples (which is exact: they arrive in mW). A gain change inside a step leaves the stream alone.
    static double deviceRef(double ref) { return std::min(kRefTopDbm, std::ceil(ref / kRefStepDb - 1e-9) * kRefStepDb); }
    // (api_.mu) The step for a gain change while the stream runs: the device stays where it is as long as its level is not below the one
    // asked for (it would be overdriven before the samples say so) and less than kRefHoldDb above it. Auto gain looks at a dB or two
    // more and less every few seconds: without this, a look across a multiple of 5 dB switches the attenuator there and back, and
    // the noise floor moves by what the attenuator does while the signals stay.
    double heldRef(double ref) const { return refSet_ <= kRefTopDbm && ref <= refSet_ + 1e-9 && refSet_ - ref < kRefHoldDb ? refSet_ : deviceRef(ref); }
    static float scaleFor(double ref) { return float(std::pow(10.0, -ref / 20.0)); }   // sqrt(mW) -> 1.0 at the reference level
    static bool extRefOf(const TuneSettings& s) { return radioOption(s, "clock", "internal") == "external"; }
    bool preselOf(const TuneSettings& s) const { return !api_.hasPresel || radioFlag(s, "presel", true); }
    bool gpsOf(const TuneSettings& s) const { return api_.hasGps && radioFlag(s, "gps"); }
    bool lteOf(const TuneSettings& s) const { return api_.hasLte && radioFlag(s, "lte"); }
    double baseOf(const TuneSettings& s) const { return lteOf(s) ? kLteBaseHz : api_.baseRateHz; }
    // (api_.mu) whether a retune asks for something else than the device runs with
    bool changed(const TuneSettings& s) const {
        return std::fabs(centreOf(s) - centreSet_) > 0.5 || std::fabs(heldRef(refOf(s)) - refSet_) > 0.01 || extRefOf(s) != extRefSet_ ||
               preselOf(s) != preselSet_ || gpsOf(s) != gpsSet_ || lteOf(s) != lteSet_;
    }
    // (api_.mu, the device open) ends the stream if it runs, sets everything and starts it
    bool apply(const TuneSettings& s, std::string& err) {
        if (mine_) api_.abort(h_);
        const double want = s.sampleRate > 0 ? s.sampleRate : 2.5e6;
        Setup su;
        su.centreHz = centreOf(s);
        const double base = baseOf(s), ref = refOf(s);
        su.step = stepFor(want, base);
        su.refDbm = deviceRef(ref);
        su.extRef = extRefOf(s);
        su.extRefWas = extRefSet_;
        su.presel = preselOf(s);
        su.gps = gpsOf(s);
        su.lte = lteOf(s);
        bool refTaken = false;
        if (!api_.setUp(h_, model_, su, err, refTaken)) { giveUp(); return false; }
        const sh::Status st = api_.start(h_);
        if (st < 0) { err = who() + ": the IQ stream did not start: " + api_.text(st); giveUp(); return false; }
        addNote(err, freqSpecNote(("Signal Hound " + model_).c_str(), s.centerHz, api_.minHz(model_), api_.maxHz(model_)));
        double sr = 0;
        if (api_.rate(h_, sr) < 0 || !(sr > 0)) sr = base / double(1 << su.step);
        rate_ = sr;
        requested_ = s.sampleRate;
        checkRate(s.sampleRate, err);
        centreSet_ = su.centreHz;
        refSet_ = su.refDbm;
        extRefSet_ = su.extRef;
        preselSet_ = su.presel;
        gpsSet_ = su.gps;
        lteSet_ = su.lte;
        refTaken_ = refTaken;
        if (refTaken) scale_ = scaleFor(ref);
        // a block is about a fiftieth of a second (the read waits for it)
        block_ = std::clamp(int(sr / 50.0), 256, 1 << 17);
        buf_.assign(2 * (size_t)block_, 0.f);
        mine_ = true;
        api_.streaming.insert(serial_);
        fprintf(stderr, "%s streams at %.6g Msps on %.6f MHz (bandwidth %.6g MHz, reference level %.4g dBm)\n", who().c_str(), sr / 1e6, su.centreHz / 1e6, api_.bandwidthFor(su.step) / 1e6 * base / api_.baseRateHz, su.refDbm);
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
    double centreSet_ = -1, refSet_ = 1e9;   // (api_.mu) what the device was last set to (the reference level: the device's step)
    bool extRefSet_ = false, preselSet_ = true, gpsSet_ = false, lteSet_ = false;
    bool refTaken_ = false;         // (api_.mu) the device took the reference level, so the scale follows the gain
    std::atomic<uint64_t> over_{0}; // the samples of the blocks that came with "ADC overflow"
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
        d.maxRateHz = api.hasLte ? kLteBaseHz : api.baseRateHz;
        d.gainMinDb = 0; d.gainMaxDb = api.gainMaxDb;
        d.gainNote = "Signal Hound: the gain sets the reference level, 0 dB = +20 dBm, each dB more is 1 dB lower. The device follows in steps of "
                     "5 dB (its attenuator and amplifier; each step is a short gap in the stream), the rest is exact scaling. More gain than "
                     "the slider has adds no sensitivity";
        d.minFreqHz = api.minHz(f.model); d.maxFreqHz = api.maxHz(f.model);
        d.settings = shSettings(api);
        out.push_back(d);
    }
}

// ------------------------------------------------------------------ VSG60A / VSG200: the vector signal generators (transmit only)
//
// vsg_api takes float I/Q at any sample rate from 12.5 kHz to 54 MHz; a sample of magnitude 1.0 leaves the generator at the level that
// was set, in dBm. vsgSubmitIQ blocks while the generator's queue (about a fifth of a second) is full, which paces the caller as TxSink
// asks for; the frequency and the level can be set while it sends (they are queued with the samples), a new sample rate cannot.
// Measured on a VSG60A (VSG API 1.2.1 of the SDK) into a BB60D through a cable with 9 dB of attenuation (docs/SIGNAL-HOUND.md):
// the first open takes 15.7 s and a later one 4.9 s, the close 0.45 s; a full-scale tone 100 kHz above the centre is there, on that
// side, 0.5 dB from the level that was set (at -10, -30 and -60 dBm); its envelope stays within 0.02 dB in blocks of 1 ms at 1, 20
// and 54 Msps (no gaps); a new frequency and level while it sends are taken; after the close nothing is left on the output.
// The VSG200 was not run on a device.
constexpr double kVsgLeadSec = 0.15;   // silence sent ahead of a transmission, to fill the generator's queue (see open)
constexpr const char* kVsgMissingMsg =
    "Signal Hound API is not installed: the VSG60A and VSG200 need Signal Hound's vsg_api library, which comes with Signal Hound's SDK from "
    "signalhound.com. Put it next to OnAir SDR, then restart OnAir SDR. docs/SIGNAL-HOUND.md";

struct VsgApi {
    sh::SmListFn List = nullptr;                                   // vsgGetDeviceList2
    sh::OpenBySerialFn Open = nullptr;
    sh::DeviceFn Close = nullptr, Abort = nullptr, FlushAndWait = nullptr;
    sh::SetIntFn OutputState = nullptr;
    sh::SetIntFn Timebase = nullptr;                               // optional
    sh::SetDoubleFn Frequency = nullptr, Level = nullptr, SampleRate = nullptr;
    sh::GetDoubleFn GetSampleRate = nullptr;
    sh::VsgSubmitFn Submit = nullptr;
    sh::ErrorStringFn ErrorString = nullptr;
    sh::VersionFn Version = nullptr;

    bool ok = false;
    std::mutex mu;                       // every call of the library, and the fields below
    std::map<int, int> handles;          // serial -> the handle of a generator that is open
    std::map<int, std::string> models;   // serial -> its model (the library no longer lists it once it is open)
    std::set<int> sending;               // the serials a sink of this program sends through
    size_t logged = (size_t)-1;
    DynLib lib;

    VsgApi() {
        if (nativeDisabled() || !shLoad(lib, "vsg_api")) return;
        ok = lib.get(List, "vsgGetDeviceList2") && lib.get(Open, "vsgOpenDeviceBySerial") && lib.get(Close, "vsgCloseDevice") && lib.get(Abort, "vsgAbort") &&
             lib.get(FlushAndWait, "vsgFlushAndWait") && lib.get(OutputState, "vsgSetRFOutputState") && lib.get(Frequency, "vsgSetFrequency") &&
             lib.get(Level, "vsgSetLevel") && lib.get(SampleRate, "vsgSetSampleRate") && lib.get(GetSampleRate, "vsgGetSampleRate") && lib.get(Submit, "vsgSubmitIQ");
        lib.opt(Timebase, "vsgSetTimebase");
        lib.opt(ErrorString, "vsgGetErrorString");
        lib.opt(Version, "vsgGetAPIVersion");
        if (ok && Version) { const char* v = Version(); fprintf(stderr, "Signal Hound: VSG API %s\n", v && *v ? v : "(no version)"); fflush(stderr); }
    }
    std::string text(sh::Status s) const {
        const char* t = ErrorString ? ErrorString(s) : nullptr;
        char b[32];
        snprintf(b, sizeof b, " (%d)", (int)s);
        return std::string(t && *t ? t : "error") + b;
    }
    // (mu) the generators that are not open in this program
    std::vector<Found> list() {
        std::vector<Found> v;
        int serials[sh::kVsgMaxDevices] = {}, types[sh::kVsgMaxDevices] = {}, n = sh::kVsgMaxDevices;
        if (List(serials, types, &n) < 0) return v;
        for (int i = 0; i < n && i < sh::kVsgMaxDevices; i++) v.push_back({serials[i], types[i] == sh::kVsgType200 ? "VSG200" : "VSG60A"});
        return v;
    }
    static double minHz(const std::string& model) { return model == "VSG200" ? 100e3 : 30e6; }
    static double maxHz(const std::string& model) { return model == "VSG200" ? 20e9 : 6e9; }
};
VsgApi& vsgApi() { static VsgApi a; return a; }

class SignalHoundTx : public TxSink {
public:
    SignalHoundTx(std::string model, int serial) : model_(std::move(model)), serial_(serial) {}
    ~SignalHoundTx() override { close(); }

    bool open(const TxTune& t, std::string& err) override {
        close();
        auto& api = vsgApi();
        if (!api.ok) { err = kVsgMissingMsg; return false; }
        std::lock_guard<std::mutex> lk(api.mu);
        if (api.sending.count(serial_)) { err = who() + ": the generator is already sending in this program"; return false; }
        const auto it = api.handles.find(serial_);
        if (it != api.handles.end()) h_ = it->second;
        else {
            int h = -1;
            const sh::Status st = api.Open(&h, serial_);
            if (st < 0) { err = who() + ": the generator did not open: " + api.text(st) + ". Is it unplugged, or in use by another program?"; return false; }
            h_ = h;
            api.handles[serial_] = h;
            api.models[serial_] = model_;
            fprintf(stderr, "Signal Hound: opened %s %d\n", model_.c_str(), serial_);
            fflush(stderr);
        }
        api.Abort(h_);   // idle, whatever it did before
        sh::Status st;
        if (api.Timebase) {
            const bool ext = t.radio.count("clock") && t.radio.at("clock") == "external";
            if ((st = api.Timebase(h_, ext ? sh::kVsgTimebaseExternal : sh::kVsgTimebaseInternal)) < 0 && ext) addNote(err, who() + ": the reference input was not set: " + api.text(st));
        }
        const double want = std::clamp(t.sampleRate > 0 ? t.sampleRate : 1e6, sh::kVsgMinRateHz, sh::kVsgMaxRateHz);
        if ((st = api.SampleRate(h_, want)) < 0) { err = who() + ": the sample rate was refused: " + api.text(st); return false; }
        double got = 0;
        rate_ = api.GetSampleRate(h_, &got) >= 0 && got > 0 ? got : want;
        if (!tune(t, err)) return false;
        if ((st = api.OutputState(h_, sh::kTrue)) < 0) { err = who() + ": the RF output did not switch on: " + api.text(st); return false; }
        // The generator's queue is empty and takes its fifth of a second at once: a signal that is made in real time cannot fill it that
        // fast, and the session would send silence in between (seen with DAB: 70 gaps in the first moments). So the queue is filled with
        // silence first, and the writes are paced by the generator from the first sample on.
        {
            const std::vector<float> quiet(2 * 8192, 0.f);
            for (long long left = (long long)(rate_ * kVsgLeadSec); left > 0; left -= 8192)
                if (api.Submit(h_, const_cast<float*>(quiet.data()), (int)std::min<long long>(left, 8192)) < 0) break;
        }
        api.sending.insert(serial_);
        open_ = true;
        fprintf(stderr, "%s sends at %.6g Msps on %.6f MHz, %.4g dBm at full scale\n", who().c_str(), rate_ / 1e6, freqSet_ / 1e6, levelSet_);
        fflush(stderr);
        return true;
    }
    bool write(const cf32* x, size_t n, std::string& err) override {
        auto& api = vsgApi();
        std::lock_guard<std::mutex> lk(api.mu);
        if (!open_) { err = who() + ": the generator is not open"; return false; }
        for (size_t i = 0; i < n;) {
            const size_t len = std::min<size_t>(n - i, 16384);
            // (the samples are float pairs already, and the library only reads them)
            const sh::Status st = api.Submit(h_, const_cast<float*>(reinterpret_cast<const float*>(x + i)), (int)len);
            if (st < 0) { err = who() + ": the generator did not take the samples: " + api.text(st); lost_ = true; return false; }
            i += len;
        }
        return true;
    }
    // the frequency and the level are queued with the samples; another sample rate would end the stream
    bool retune(const TxTune& t, std::string& err) override {
        auto& api = vsgApi();
        std::lock_guard<std::mutex> lk(api.mu);
        if (!open_) return false;
        if (t.sampleRate > 0 && std::fabs(t.sampleRate - rate_) > 1e-4 * rate_) { err = who() + ": the sample rate cannot change while it sends"; return false; }
        const double f0 = freqSet_, l0 = levelSet_;
        if (!tune(t, err)) return false;
        if (freqSet_ != f0 || levelSet_ != l0) { fprintf(stderr, "%s now sends on %.6f MHz, %.4g dBm at full scale\n", who().c_str(), freqSet_ / 1e6, levelSet_); fflush(stderr); }
        return true;
    }
    void close() override {
        auto& api = vsgApi();
        if (!api.ok) return;
        std::lock_guard<std::mutex> lk(api.mu);
        if (!open_) return;
        open_ = false;
        // what is queued is sent, then the output is switched off (which also ends anything that still ran); the generator stays open
        if (!lost_) api.FlushAndWait(h_);
        api.OutputState(h_, sh::kFalse);
        api.sending.erase(serial_);
        if (lost_) {   // the generator went away: the next open looks for it again
            api.Close(h_);
            api.handles.erase(serial_);
            api.models.erase(serial_);
            lost_ = false;
        }
    }
    double sampleRate() const override { return rate_; }
    std::string name() const override { return "Signal Hound " + model_; }

private:
    std::string who() const { return "Signal Hound " + model_ + " " + std::to_string(serial_); }
    // (api.mu) the frequency and the level; safe while it sends
    bool tune(const TxTune& t, std::string& err) {
        auto& api = vsgApi();
        const double ppm = [&] { const auto it = t.radio.find("ppm"); return it == t.radio.end() ? 0.0 : strtod(it->second.c_str(), nullptr); }();
        const double f = ppmCorrectedHz(txRadioHz(t), ppm > -1000 && ppm < 1000 ? ppm : 0);
        sh::Status st = api.Frequency(h_, f);
        if (st < 0) { err = who() + ": the generator refused " + mhz(f) + ": " + api.text(st); return false; }
        addNote(err, freqSpecNote(("Signal Hound " + model_).c_str(), txRadioHz(t), VsgApi::minHz(model_), VsgApi::maxHz(model_)));
        const double level = std::clamp(t.gainDb, sh::kVsgMinLevelDbm, sh::kVsgMaxLevelDbm);
        if ((st = api.Level(h_, level)) < 0) { err = who() + ": the generator refused the level: " + api.text(st); return false; }
        if (st == sh::kVsgSettingClamped || level != t.gainDb) addNote(err, who() + ": the level was limited to what the generator does (-120 to +10 dBm)");
        freqSet_ = f;
        levelSet_ = level;
        return true;
    }

    std::string model_;
    int serial_;
    int h_ = -1;             // (api.mu)
    bool open_ = false;      // (api.mu) this sink has the generator sending
    bool lost_ = false;      // (api.mu) a write failed: the generator is closed at the close
    double rate_ = 0, freqSet_ = 0, levelSet_ = 0;
};

// A generator in the receive list: it cannot be a source, and says so
class GeneratorOnly : public NativeSource {
public:
    explicit GeneratorOnly(std::string who) : who_(std::move(who)) {}
    ~GeneratorOnly() override { stop(); }

protected:
    bool openDevice(const TuneSettings&, std::string& err) override {
        err = who_ + " is a signal generator: it only transmits. Choose it as the radio to transmit with, and another radio to receive.";
        openFailure_ = OpenFailure::Final;
        return false;
    }
    bool configure(const TuneSettings&, std::string&, bool) override { return false; }
    void closeDevice() override {}
    void streamLoop() override {}

private:
    std::string who_;
};

void listGenerators(std::vector<DeviceInfo>& out) {
    auto& api = vsgApi();
    if (!api.ok) return;
    std::lock_guard<std::mutex> lk(api.mu);
    std::vector<Found> found = api.list();
    for (const auto& m : api.models) {
        bool there = false;
        for (const auto& f : found) there = there || f.serial == m.first;
        if (!there) found.push_back({m.first, m.second});
    }
    if (found.size() != api.logged) {
        api.logged = found.size();
        fprintf(stderr, "Signal Hound: the VSG API lists %zu generator(s)\n", found.size());
        fflush(stderr);
    }
    for (const auto& f : found) {
        DeviceInfo d;
        d.kind = DeviceInfo::Native;
        d.board = "signalhound";
        d.serial = std::to_string(f.serial);
        d.nativeArgs = "vsg|" + f.model + "|" + d.serial;
        d.name = "Signal Hound " + f.model + " " + d.serial + " (generator, experimental)";
        d.minRateHz = sh::kVsgMinRateHz; d.maxRateHz = sh::kVsgMaxRateHz;
        d.minFreqHz = VsgApi::minHz(f.model); d.maxFreqHz = VsgApi::maxHz(f.model);
        d.canTransmit = true;
        d.txFullDuplex = true;   // (it never receives: a receiver on another radio is not in its way)
        d.txMinRateHz = sh::kVsgMinRateHz; d.txMaxRateHz = sh::kVsgMaxRateHz;
        d.txGainMinDb = sh::kVsgMinLevelDbm; d.txGainMaxDb = sh::kVsgMaxLevelDbm;
        d.txGainNote = "Signal Hound " + f.model + ": the output level in dBm of a full-scale signal, -120 to +10 dBm";
        d.settings = {ppmSetting(0.01), choiceSetting("clock", "Frequency reference",
                                                      "Internal: the generator's own oscillator. External: a 10 MHz signal on its reference input.",
                                                      {"internal", "external"}, {"Internal", "External 10 MHz"}, "internal", true)};
        out.push_back(d);
    }
}

} // namespace

bool signalHoundApiInstalled() { return bbApi().ok || spApi().ok || smApi().ok || vsgApi().ok; }

// ------------------------------------------------------------------ the list

void listSignalHound(std::vector<DeviceInfo>& out) {
    listFamily(bbApi(), out);
    listFamily(spApi(), out);
    listFamily(smApi(), out);
    listGenerators(out);
}

std::unique_ptr<IqSource> makeSignalHound(const DeviceInfo& d) {
    std::string tag, model;
    int serial = 0;
    if (!splitArgs(d.nativeArgs, tag, model, serial)) return nullptr;
    if (tag == "vsg") return std::make_unique<GeneratorOnly>("Signal Hound " + model + " " + std::to_string(serial));
    ShApi* api = apiFor(tag);
    if (!api) return nullptr;
    return std::make_unique<SignalHoundSource>(*api, model, serial);
}

std::unique_ptr<TxSink> makeSignalHoundTx(const DeviceInfo& d) {
    std::string tag, model;
    int serial = 0;
    if (!splitArgs(d.nativeArgs, tag, model, serial) || tag != "vsg") return nullptr;
    return std::make_unique<SignalHoundTx>(model, serial);
}

} // namespace native
} // namespace dect2

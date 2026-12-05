// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Native driver for the RTL-SDR: the radio's own library is loaded at run time when it is installed. See native_common.h.
#include "native_common.h"
#include "dect2/source/atten_map.h"
#include "dect2/common/diag.h"
#include "dect2/engine/mode_tuning.h"
#include "dect2/common/platform.h"
#include <deque>
#include <map>
#include "rtl_fd_shim.h"
#include "dect2/sweep/settle_gate.h"

namespace dect2 {
namespace native {


struct RtlApi {
    typedef struct rtlsdr_dev rtlsdr_dev_t;
    typedef void (DECT2_CALL* cb_t)(unsigned char* buf, uint32_t len, void* ctx);
    uint32_t (DECT2_CALL* get_device_count)(void) = nullptr;
    const char* (DECT2_CALL* get_device_name)(uint32_t) = nullptr;
    int (DECT2_CALL* get_device_usb_strings)(uint32_t, char*, char*, char*) = nullptr;
    int (DECT2_CALL* open)(rtlsdr_dev_t**, uint32_t) = nullptr;
    int (DECT2_CALL* close)(rtlsdr_dev_t*) = nullptr;
    int (DECT2_CALL* set_center_freq)(rtlsdr_dev_t*, uint32_t) = nullptr;
    int (DECT2_CALL* set_sample_rate)(rtlsdr_dev_t*, uint32_t) = nullptr;
    uint32_t (DECT2_CALL* get_sample_rate)(rtlsdr_dev_t*) = nullptr;
    int (DECT2_CALL* set_tuner_gain_mode)(rtlsdr_dev_t*, int) = nullptr;
    int (DECT2_CALL* get_tuner_gains)(rtlsdr_dev_t*, int*) = nullptr;
    int (DECT2_CALL* set_tuner_gain)(rtlsdr_dev_t*, int) = nullptr;
    int (DECT2_CALL* set_agc_mode)(rtlsdr_dev_t*, int) = nullptr;
    int (DECT2_CALL* set_tuner_if_gain)(rtlsdr_dev_t*, int, int) = nullptr;   // optional (stage 1-6, tenths of a dB): the E4000's six IF stages only
    int (DECT2_CALL* reset_buffer)(rtlsdr_dev_t*) = nullptr;
    int (DECT2_CALL* read_async)(rtlsdr_dev_t*, cb_t, void*, uint32_t, uint32_t) = nullptr;
    int (DECT2_CALL* cancel_async)(rtlsdr_dev_t*) = nullptr;
    int (DECT2_CALL* read_sync)(rtlsdr_dev_t*, void*, int, int*) = nullptr;   // optional (every librtlsdr has it): see streamLoop()
    int (DECT2_CALL* get_tuner_type)(rtlsdr_dev_t*) = nullptr;         // optional
    int (DECT2_CALL* set_direct_sampling)(rtlsdr_dev_t*, int) = nullptr;  // optional
    int (DECT2_CALL* set_bias_tee)(rtlsdr_dev_t*, int) = nullptr;         // optional: the RTL-SDR Blog library and osmocom 0.6 and later
    int (DECT2_CALL* set_freq_correction)(rtlsdr_dev_t*, int) = nullptr;  // optional (every librtlsdr has it): whole ppm
    int (DECT2_CALL* set_offset_tuning)(rtlsdr_dev_t*, int) = nullptr;    // optional
    int (DECT2_CALL* check_dongle_model)(rtlsdr_dev_t*, char*, char*) = nullptr;   // RTL-SDR Blog library only
    bool blogLib = false;
    bool ok = false;
    DynLib lib;
#ifdef DECT2_RUST_USB
    // Android: the radios come from the app as opened USB descriptors (usb_fd.h), driven by the Rust protocol layer; no librtlsdr, no libusb.
    // (A desktop build with DECT2_RUST_USB uses it when the app registered descriptors, which is also how the tests reach it.)
    static bool useUsbFd() {
#ifdef __ANDROID__
        return true;
#else
        return !usbFdList("rtlsdr").empty();
#endif
    }
    void fillFromUsbFd() {
        using namespace rtlfd;
        typedef rtlsdr_dev_t* D_;
        get_device_count = [] () -> uint32_t { return getDeviceCount(); };
        get_device_name = [] (uint32_t i) -> const char* { return getDeviceName(i); };
        get_device_usb_strings = [] (uint32_t i, char* a, char* b, char* c) -> int { return getUsbStrings(i, a, b, c); };
        open = [] (rtlsdr_dev_t** d, uint32_t i) -> int { return rtlfd::open(reinterpret_cast<void**>(d), i); };
        close = [] (rtlsdr_dev_t* d) -> int { return rtlfd::close(d); };
        set_center_freq = [] (rtlsdr_dev_t* d, uint32_t f) -> int { return setCenterFreq(d, f); };
        set_sample_rate = [] (rtlsdr_dev_t* d, uint32_t r) -> int { return setSampleRate(d, r); };
        get_sample_rate = [] (rtlsdr_dev_t* d) -> uint32_t { return getSampleRate(d); };
        set_tuner_gain_mode = [] (rtlsdr_dev_t* d, int m) -> int { return setGainMode(d, m); };
        get_tuner_gains = [] (rtlsdr_dev_t* d, int* g) -> int { return getGains(d, g); };
        set_tuner_gain = [] (rtlsdr_dev_t* d, int g) -> int { return setGain(d, g); };
        set_agc_mode = [] (rtlsdr_dev_t* d, int on) -> int { return setAgc(d, on); };
        reset_buffer = [] (rtlsdr_dev_t* d) -> int { return resetBuffer(d); };
        read_async = [] (rtlsdr_dev_t* d, cb_t cb, void* ctx, uint32_t n, uint32_t len) -> int { return readAsync(d, cb, ctx, n, len); };
        cancel_async = [] (rtlsdr_dev_t* d) -> int { return cancelAsync(d); };
        read_sync = [] (rtlsdr_dev_t* d, void* b, int len, int* got) -> int { return readSync(d, b, len, got); };
        get_tuner_type = [] (rtlsdr_dev_t* d) -> int { return getTunerType(d); };
        set_direct_sampling = [] (rtlsdr_dev_t* d, int m) -> int { return setDirect(d, m); };
        set_bias_tee = [] (rtlsdr_dev_t* d, int on) -> int { return setBias(d, on); };
        set_freq_correction = [] (rtlsdr_dev_t* d, int ppm) -> int { return setPpm(d, ppm); };
        set_offset_tuning = [] (rtlsdr_dev_t* d, int on) -> int { return setOffset(d, on); };
        check_dongle_model = [] (rtlsdr_dev_t* d, char* m, char* p) -> int { return checkModel(d, m, p); };
        blogLib = true;   // the protocol layer follows the RTL-SDR Blog fork (V3 / V4 handling)
        ok = true;
        lib.path = "usb descriptor";
        (void)sizeof(D_);
    }
#endif
    RtlApi() {
#ifdef DECT2_RUST_USB
        if (useUsbFd()) { fillFromUsbFd(); return; }
#endif
        if (nativeDisabled() || !lib.open(libNames("rtlsdr", {".0", ".2"}, {"rtlsdr.dll", "librtlsdr.dll"}))) return;
        ok = lib.get(get_device_count, "rtlsdr_get_device_count") && lib.get(get_device_name, "rtlsdr_get_device_name") &&
             lib.get(get_device_usb_strings, "rtlsdr_get_device_usb_strings") && lib.get(open, "rtlsdr_open") && lib.get(close, "rtlsdr_close") &&
             lib.get(set_center_freq, "rtlsdr_set_center_freq") && lib.get(set_sample_rate, "rtlsdr_set_sample_rate") &&
             lib.get(get_sample_rate, "rtlsdr_get_sample_rate") && lib.get(set_tuner_gain_mode, "rtlsdr_set_tuner_gain_mode") &&
             lib.get(get_tuner_gains, "rtlsdr_get_tuner_gains") && lib.get(set_tuner_gain, "rtlsdr_set_tuner_gain") &&
             lib.get(set_agc_mode, "rtlsdr_set_agc_mode") && lib.get(reset_buffer, "rtlsdr_reset_buffer") &&
             lib.get(read_async, "rtlsdr_read_async") && lib.get(cancel_async, "rtlsdr_cancel_async");
        if (ok) {
            lib.opt(get_tuner_type, "rtlsdr_get_tuner_type"); lib.opt(set_direct_sampling, "rtlsdr_set_direct_sampling"); lib.opt(set_bias_tee, "rtlsdr_set_bias_tee");
            lib.opt(set_freq_correction, "rtlsdr_set_freq_correction"); lib.opt(set_offset_tuning, "rtlsdr_set_offset_tuning");
            lib.opt(read_sync, "rtlsdr_read_sync"); lib.opt(set_tuner_if_gain, "rtlsdr_set_tuner_if_gain");
            lib.opt(check_dongle_model, "rtlsdr_check_dongle_model");
            blogLib = check_dongle_model != nullptr;
        }
    }
};
RtlApi& rtl() { static RtlApi a; return a; }

namespace {

enum { kTunerUnknown = 0, kE4000 = 1, kFC0012 = 2, kFC0013 = 3, kFC2580 = 4, kR820T = 5, kR828D = 6 };   // enum rtlsdr_tuner
constexpr double kDirectBelowHz = 24e6;   // the R820T/R828D tuners stop here

std::string mhz(double hz) {
    char b[32];
    const double m = hz / 1e6;
    snprintf(b, sizeof b, std::fabs(m - std::round(m)) < 1e-6 ? "%.0f" : "%.6g", m);
    return b;
}

// What the dongle's USB strings say about its HF input:
// - the RTL-SDR Blog V4 (R828D) and V4 Lite (R820T, USB product "Blog V4L") have an upconverter for HF that their library switches itself: no
//   direct sampling. Same test as the Blog library (rtlsdr_check_dongle_model with "Blog V4" and "Blog V4L"; it leaves the V4L out of its own
//   direct sampling below 24 MHz, tuner_r82xx.c upconverts below 28.8 MHz).
// - the RTL-SDR Blog V3 ("RTLSDRBlog" / "Blog V3") has its HF input on the RTL2832U's Q branch: direct sampling below 24 MHz.
// - any other dongle has no HF input unless it was modified (the user can pick the I or Q input in the radio settings)
// - the DXpatrol SDR (an RTL2832U dongle, 100 kHz to 2 GHz) has a shortwave antenna input on the Q branch: direct sampling below 28 MHz. USB
//   strings are matched on "dxpatrol" (any case, spaces and dashes ignored); the radio settings can also force it ("Treat as DXpatrol SDR")
enum RtlModel { kGeneric, kBlogV3, kBlogV4, kDxPatrol };
bool looksLikeDxpatrol(const std::string& s) {
    std::string t;
    for (char c : s) if (c != ' ' && c != '-' && c != '_') t += (char)tolower((unsigned char)c);
    return t.find("dxpatrol") != std::string::npos;
}
constexpr double kDxpDirectBelowHz = 28e6, kDxpMinHz = 0.1e6, kDxpMaxRate = 3.2e6;
double directBelow(RtlModel m) { return m == kDxPatrol ? kDxpDirectBelowHz : kDirectBelowHz; }
RtlModel rtlModelFromStrings(const std::string& v, const std::string& p) {
    if (looksLikeDxpatrol(v) || looksLikeDxpatrol(p)) return kDxPatrol;
    if ((v == "RTLSDRBlog" && (p == "Blog V4" || p == "Blog V4L")) || p.find("RTL-SDR Blog V4") != std::string::npos) return kBlogV4;
    if ((v == "RTLSDRBlog" && p == "Blog V3") || p.find("RTL-SDR Blog V3") != std::string::npos) return kBlogV3;
    return kGeneric;
}
// The RTL-SDR Blog V4 Lite (R828S tuner, diplexer instead of the V4's triplexer, no notch filters) reports the USB product "Blog V4L"
bool isBlogV4Lite(const std::string& v, const std::string& p) { return v == "RTLSDRBlog" && p == "Blog V4L"; }
RtlModel rtlModel(uint32_t index) {
    char vendor[256] = {0}, product[256] = {0}, serial[256] = {0};
    if (rtl().get_device_usb_strings(index, vendor, product, serial) != 0) return kGeneric;
    return rtlModelFromStrings(trimmed(vendor, sizeof vendor), trimmed(product, sizeof product));
}
void refineRtlModel(RtlApi::rtlsdr_dev_t* dev, uint32_t usbIndex, int tuner, RtlModel& model) {
    // rtlsdr_check_dongle_model(dev, manufact, product) is a comparison, not a getter: it returns 1 when the EEPROM strings are the
    // two given ones and fills no buffers (checked against the Blog library 1.4.0).
    if (dev && rtl().check_dongle_model) {
        static char blogVendor[] = "RTLSDRBlog", blogV4[] = "Blog V4", blogV4L[] = "Blog V4L", blogV3[] = "Blog V3";
        if (rtl().check_dongle_model(dev, blogVendor, blogV4) || rtl().check_dongle_model(dev, blogVendor, blogV4L)) model = kBlogV4;
        else if (rtl().check_dongle_model(dev, blogVendor, blogV3)) model = kBlogV3;
    }
    if (model == kGeneric && rtl().blogLib) {
        if (tuner == kR828D) model = kBlogV4;   // R828D is the V4 tuner; HF uses the upconverter in the Blog library
        else if (tuner == kR820T && rtlModel(usbIndex) == kBlogV4) model = kBlogV4;
    }
}

// Auto direct sampling: the V3's Q-branch HF input below 24 MHz
bool directCapable(int tuner, RtlModel m) { return (tuner == kR820T || tuner == kR828D) && (m == kBlogV3 || m == kDxPatrol) && rtl().set_direct_sampling; }
// librtlsdr's offset tuning (no DC spike) works with the E4000 and Fitipower tuners only; on an R820T/R828D the RTL-SDR Blog library even
// switches the antenna power with it (rtlsdr_set_offset_tuning), so it is never called there
bool offsetCapable(int tuner) { return (tuner == kE4000 || tuner == kFC0012 || tuner == kFC0013 || tuner == kFC2580) && rtl().set_offset_tuning; }

// The settings of the radio's entry (TuneSettings::radio)
std::vector<RadioSetting> rtlSettings(int tuner, RtlModel m) {
    std::vector<RadioSetting> v = {ppmSetting(1)};   // librtlsdr takes whole ppm
    if (m == kDxPatrol && rtl().set_direct_sampling)
        v.push_back(choiceSetting("ds", "HF input (direct sampling)",
                                  "The DXpatrol's shortwave antenna input is sampled directly by the RTL2832U (Q branch), 0.1 to 28 MHz; the VHF-and-up input uses the tuner.\n"
                                  "Auto: the HF input below 28 MHz, the tuner above. On: the HF input below 28 MHz whatever the frequency band says. Off: never (tuner only, from 24 MHz).",
                                  {"auto", "q", "off"}, {"Auto", "On", "Off"}, "auto"));
    else if (m != kBlogV4 && rtl().set_direct_sampling)
        v.push_back(choiceSetting("ds", "Direct sampling (HF)",
                                  "Below 24 MHz the tuner cannot receive: the RTL2832U can sample an HF antenna on one of its inputs directly.\n"
                                  "Auto: the Q input below 24 MHz on every dongle but the RTL-SDR Blog V4 (which upconverts HF itself); a stock dongle has no HF input, so\nthe signal may be weak or absent unless it is modified.\n"
                                  "I / Q: that input below 24 MHz, whatever the dongle (dongles modified for HF). Off: never.",
                                  {"auto", "off", "i", "q"}, {"Auto", "Off", "I input", "Q input"}, "auto"));
    if (offsetCapable(tuner))
        v.push_back(boolSetting("offset", "Offset tuning", "Tunes the E4000/FC00xx tuner off the centre and shifts back digitally: no DC spike in the middle\n(not with direct sampling)."));
    // #233: the RTL2832U's own digital AGC (rtlsdr_set_agc_mode). Off by default: OnAir sets the tuner gain itself. On, it lifts weak HF
    // signals in direct sampling (V3 Q branch), where the tuner gain does nothing.
    v.push_back(boolSetting("rtlagc", "RTL AGC (chip gain)", "The RTL2832U chip's own automatic gain, after the tuner. Mostly for HF with direct sampling (RTL-SDR Blog V3 Q branch),\n"
                            "where the tuner gain has no effect and weak signals stay low. On VHF/UHF leave it off: it can overload on strong signals."));
    // #233: the E4000's six IF gain stages by hand (librtlsdr rtlsdr_set_tuner_if_gain; the R820T family has no such stages). -1: left as the library sets them.
    if (tuner == kE4000 && rtl().set_tuner_if_gain) {
        struct If { int n; double lo, hi, step; const char* what; };
        static const If kIf[] = {{1, -3, 6, 9, "after the mixer: -3 or 6 dB"}, {2, 0, 9, 3, "0 to 9 dB in 3 dB steps"}, {3, 0, 9, 3, "0 to 9 dB in 3 dB steps"},
                                 {4, 0, 2, 1, "0 to 2 dB in 1 dB steps"}, {5, 3, 15, 3, "3 to 15 dB in 3 dB steps"}, {6, 3, 15, 3, "3 to 15 dB in 3 dB steps"}};
        for (const If& f : kIf) {
            RadioSetting r;
            r.type = RadioSetting::Number; r.key = "gain.if" + std::to_string(f.n); r.label = "Gain stage: IF " + std::to_string(f.n); r.unit = "dB";
            r.help = std::string("The E4000's IF amplifier stage ") + std::to_string(f.n) + " by hand (" + f.what + "). -1: left as it is (the default). "
                     "A stage set by hand is written on the next start or retune and stays until the radio is opened again.";
            r.minV = f.lo; r.maxV = f.hi; r.step = f.step; r.def = "-1";
            v.push_back(r);
        }
    }
    // #663 / #337: the V4 / V4L upconverter is switched by the Blog library from the frequency (below 28.8 MHz); a dongle whose USB strings do not say
    // "Blog V4" / "Blog V4L" is a generic one to OnAir and would get the Q-branch direct sampling, which a V4 does not have. This tells it.
    if (m == kGeneric)
        v.push_back(boolSetting("v4", "Treat as RTL-SDR Blog V4 / V4L", "For a V4 or V4 Lite that shows up under another name: HF (below 24 MHz) goes through the Blog library's built-in upconverter, no direct sampling, "
                                "tuning from 0.5 MHz. Needs the RTL-SDR Blog librtlsdr (bundled). Takes effect on the next start."));
    if (m != kBlogV4 && m != kBlogV3)
        v.push_back(boolSetting("dxp", "Treat as DXpatrol SDR", "For a DXpatrol that shows up under a generic name: use its HF input (direct sampling, Q branch) below 28 MHz and the 100 kHz lower limit.\n(Tick it on the radio list entry of the DXpatrol; takes effect on the next start.)", m == kDxPatrol));
    return v;
}

// tuning range by tuner, as librtlsdr's tuner drivers accept it
// (with the HF input of a V3 or the V4's upconverter from 0.5 MHz)
void tunerRange(int tuner, RtlModel m, double& lo, double& hi) {
    switch (tuner) {
    case kE4000: lo = 52e6; hi = 2200e6; break;
    case kFC0012: lo = 22e6; hi = 948.6e6; break;
    case kFC0013: lo = 22e6; hi = 1100e6; break;
    case kFC2580: lo = 146e6; hi = 924e6; break;
    case kR820T: case kR828D: lo = m == kDxPatrol && directCapable(tuner, m) ? kDxpMinHz : (m == kBlogV4 || directCapable(tuner, m)) ? 0.5e6 : kDirectBelowHz; hi = 1766e6; break;
    default: lo = hi = 0;
    }
}

// The radio must be open to tell its tuner; a radio that is streaming cannot be opened again, so the answer is kept.
std::mutex gTunerMu;
std::map<std::string, int> gTuner;

const char* familyOf(const TuneSettings& s) {
    if (s.synth.atsc) return "ATSC";
    if (s.synth.mode == 5) return "ATSC 3.0";
    if (s.synth.mode == 6) return "ISDB-T";
    if (const ModeTuning* mt = s.synth.mode >= 8 ? modeTuning(s.synth.mode) : nullptr) return mt->name;
    if (s.bandwidthMhz >= 5) return "DVB-T/T2";
    return "this mode";
}

} // namespace

class RtlSource : public NativeSource {
public:
    RtlSource(uint32_t index, std::string serial) : index_(index), serial_(std::move(serial)) {}
    ~RtlSource() override { stop(); }

protected:
    bool openDevice(const TuneSettings& s, std::string& err) override {
        // librtlsdr opens by position in the USB list: with two dongles, an unplug or a new one shifts it, and the other radio (with its
        // antenna power) would be opened. The serial of the listing finds the radio again.
        const int at = indexOfSerial();
        if (at == -2) { DIAG_ERROR(178818, "The RTL-SDR with serial %s is not in the USB list, so it cannot be opened (unplugged?).", serial_.c_str()); err = "RTL-SDR " + serial_ + " not found (unplugged?)"; return false; }
        const uint32_t index = at >= 0 ? (uint32_t)at : index_;
        // The USB strings are read before the open: librtlsdr cannot read them from a dongle it has open (libusb refuses, every
        // string comes back empty), so a V4 Lite that the listing had right became a generic radio here (#663).
        model_ = rtlModel(index);
        const int r = rtl().open(&dev_, index);
        if (r != 0 || !dev_) {
            dev_ = nullptr;
            // librtlsdr hands back libusb's error code; a missing driver or permission does not pass by trying again
            DIAG_ERROR(766086, "Opening the RTL-SDR at USB index %u failed with library code %d, so the radio stays closed.", (unsigned)index, r);
            err = "RTL-SDR: cannot open the radio: " + usbErrorText(r);
            if (r == -3 || r == -12 || (kOnWindows && usbDriverMissing(r))) openFailure_ = OpenFailure::Final;
            return false;
        }
        tuner_ = rtl().get_tuner_type ? rtl().get_tuner_type(dev_) : kTunerUnknown;
        refineRtlModel(dev_, index, tuner_, model_);
        if (model_ == kGeneric && radioFlag(s, "dxp")) model_ = kDxPatrol;   // the user said so
        if (model_ == kGeneric && radioFlag(s, "v4")) model_ = kBlogV4;      // #663 / #337: a V4 / V4L under another name (clone, rebranded, USB strings rewritten): HF through the library's upconverter
        v4_ = model_ == kBlogV4;
        fprintf(stderr, "RTL-SDR: %s librtlsdr, model %s, tuner %d, Blog HF upconverter in driver: %s\n",
                rtl().lib.path.c_str(), v4_ ? "V4" : model_ == kBlogV3 ? "V3" : model_ == kDxPatrol ? "DXpatrol" : "generic", tuner_,
                rtl().blogLib ? "yes" : "no");
        fflush(stderr);
        tunerRange(tuner_, model_, lo_, hi_);
        ds_ = 0;
        bias_ = offset_ = agc_ = false;
        ppm_ = 0;   // librtlsdr opens without a correction
        rtl().set_agc_mode(dev_, 0);
        rtl().set_tuner_gain_mode(dev_, 1);   // manual gain: OnAir runs its own AGC
        return configure(s, err, false);
    }
    double lastTuneHz_ = -1;
    bool scan_ = false;   // opened in scan mode (TuneSettings::scanMode): small USB transfers
    bool configure(const TuneSettings& s, std::string& err, bool live) override {
        if (!dev_) { DIAG_DEBUG(669489, "The RTL-SDR was asked to configure itself while no device is open, so nothing is changed."); return false; }
        if (!live) {
            scan_ = s.scanMode;
            // a TV channel cannot be squeezed into what a dongle delivers: say so instead of streaming a useless rate
            if (s.sampleRate > 3.2e6 && !s.rateChosen) {   // (a rate the user chose goes to the driver as it is; the DXpatrol is sold for up to 3.2 Msps, the same ceiling)
                char b[200];
                snprintf(b, sizeof b, "RTL-SDR gives at most 3.2 Msps; %s needs about %.0f Msps: use a faster radio", familyOf(s), s.sampleRate / 1e6);
                DIAG_ERROR(111715, "The RTL-SDR cannot deliver the %.1f Msps that %s needs (its limit is 3.2 Msps), so the radio is not started.", s.sampleRate / 1e6, familyOf(s));
                err = b;
                openFailure_ = OpenFailure::Final;
                return false;
            }
            // stable rates are 225-300 kHz and 0.9-3.2 MHz; above about 2.56 MHz most dongles drop samples
            double want = s.rateChosen && s.sampleRate > 0 ? s.sampleRate : std::min(s.sampleRate > 0 ? s.sampleRate : 2.048e6, model_ == kDxPatrol ? kDxpMaxRate : 2.56e6);   // (3.4: a chosen rate is not capped)
            if (want < 900001 && (want > 300000 || want <= 225000)) want = 900001;   // librtlsdr refuses 225 kHz and below as well
            // The RTL-SDR Blog library's set_sample_rate retunes to the frequency it last had: on a freshly opened R820T that is 0 Hz, below its
            // automatic direct-sampling threshold (24 MHz), so the tuner went to standby before the real tune and a PLL failure then left the
            // dongle in direct sampling at 0 Hz (#450). Tuned first, the retune it makes is the real frequency.
            if (s.centerHz >= kDirectBelowHz && s.centerHz <= 4.29e9) rtl().set_center_freq(dev_, (uint32_t)std::llround(s.centerHz));
            if (const int r = rtl().set_sample_rate(dev_, (uint32_t)std::lround(want)); r < 0) {
                DIAG_ERROR(713154, "The RTL-SDR driver refused a sample rate of %.3f Msps with error %d, so the radio is not started.", (double)want / 1e6, r);
                err = "RTL-SDR: the sample rate of " + mhz(want) + " Msps was refused (error " + std::to_string(r) + ")";
                return false;
            }
            rate_ = rtl().get_sample_rate(dev_);
            if (rate_ <= 0) rate_ = want;
            requested_ = s.sampleRate;
            checkRate(s.sampleRate, err);
        }
        const double f = std::max(s.centerHz, 0.0);   // (a negative frequency cannot be asked of the library)
        // below 24 MHz the R820T/R828D cannot tune: Auto picks the way down on its own for ANY frequency. The RTL-SDR Blog V4 upconverts in the
        // library (no direct sampling, never asked for); every other dongle samples the Q input of the RTL2832U directly (a V3's HF input; a
        // stock dongle has none unless it was modified: it still gets tried). The radio settings can name the I input, or switch it off.
        const std::string mode = radioOption(s, "ds", "auto");
        int ds = 0;   // librtlsdr: 0 off, 1 I input, 2 Q input
        const bool canDirect = !v4_ && rtl().set_direct_sampling;
        const double dsBelow = directBelow(model_);
        const double dsLo = model_ == kDxPatrol ? kDxpMinHz : 0.5e6;
        if (mode == "i" || mode == "q") ds = canDirect && f < dsBelow ? (mode == "i" ? 1 : 2) : 0;
        else if (mode != "off") {
            // R828D / V4: never auto direct sampling (no HF on the Q branch; HF needs the Blog upconverter in set_center_freq).
            if (v4_ || tuner_ == kR828D) ds = 0;
            else ds = canDirect && f < dsBelow ? 2 : 0;
        }
        if (v4_ && !rtl().blogLib && f < kDirectBelowHz)
            addNote(err, "this dongle is an RTL-SDR Blog V4: HF needs librtlsdr from rtl-sdr-blog (the stock osmocom library does not switch the upconverter). Install the Blog driver or use an OnAir SDR build that bundles it");
        // nothing here refuses a frequency: the driver is asked as is. Outside what the dongle is specified for it gets a note.
        const bool r82 = tuner_ == kR820T || tuner_ == kR828D;
        const double specLo = ds ? dsLo : v4_ ? lo_ : r82 ? ((model_ == kBlogV3 || model_ == kDxPatrol) && canDirect && mode != "off" ? dsLo : kDirectBelowHz) : lo_;
        if (hi_ > 0 && (f > hi_ || f < specLo)) {
            const std::string where = ds ? "direct sampling reaches from " + mhz(dsLo) + " MHz" : v4_ || f >= kDirectBelowHz ? "" : "direct sampling is " + std::string(canDirect ? "off" : "not available in this library");
            addNote(err, "this RTL-SDR is specified for " + mhz(specLo) + " to " + mhz(hi_) + " MHz" + (where.empty() ? std::string() : " (" + where + ")") + ": the driver may not reach " + mhz(f) + " MHz or the signal may be weak or absent");
        }
        if (ds && model_ != kBlogV3 && model_ != kBlogV4 && model_ != kDxPatrol)
            addNote(err, "below 24 MHz this dongle samples its Q input directly; a stock RTL-SDR has no HF input, so the signal may be weak or absent unless it is modified (the radio settings can pick the I input)");
        if (ds != ds_) {
            rtl().set_direct_sampling(dev_, ds);
            ds_ = ds;
            if (!ds) offset_ = false;   // offset tuning is refused while direct sampling is on: set again below
            fprintf(stderr, "RTL-SDR: direct sampling%s %s at %s MHz\n", ds == 1 ? " (I branch)" : " (Q branch)", ds ? "on" : "off", mhz(f).c_str());
            fflush(stderr);
        }
        // frequency correction in whole ppm (the library also corrects the sample clock); a library without it: the frequency asked for
        const double ppm = radioPpm(s);
        double tuneHz = f;
        if (rtl().set_freq_correction) {
            const int p = (int)std::lround(ppm);
            if (p != ppm_) {
                const int r = rtl().set_freq_correction(dev_, p);   // -2: already set
                if (r == 0 || r == -2) ppm_ = p;
                else { DIAG(541376, "The RTL-SDR driver refused a frequency correction of %d ppm with code %d, so the old correction stays.", p, r); fprintf(stderr, "RTL-SDR: the frequency correction of %d ppm was refused (%d)\n", p, r); fflush(stderr); }
            }
        } else tuneHz = ppmCorrectedHz(f, ppm);
        // offset tuning (E4000 / FC00xx only, TuneSettings "offset")
        if (offsetCapable(tuner_) && !ds_) {
            const bool off = radioFlag(s, "offset");
            if (off != offset_ && rtl().set_offset_tuning(dev_, off ? 1 : 0) == 0) offset_ = off;
        }
        // the library takes the frequency as a 32-bit Hz value: 4.29 GHz is all the wire format holds
        if (tuneHz > 4.29e9) addNote(err, "the RTL-SDR library takes at most 4.29 GHz (32-bit Hz): " + mhz(f) + " MHz was cut to that");
        // a retune that only changes the gain leaves the tuner alone (the same frequency set again glitches the stream)
        if ((!live || tuneHz != lastTuneHz_) && rtl().set_center_freq(dev_, (uint32_t)std::llround(std::min(tuneHz, 4.29e9))) < 0) {
            DIAG_ERROR(211091, "The RTL-SDR driver refused a centre frequency of %.6f MHz, so the tune fails.", f / 1e6);
            err = "RTL-SDR: the driver refused " + mhz(f) + " MHz" + (hi_ > 0 ? " (this radio is specified for " + mhz(specLo) + " to " + mhz(hi_) + " MHz)" : std::string());
            openFailure_ = OpenFailure::Final;
            return false;
        }
        lastTuneHz_ = tuneHz;
        {   // the chip's digital AGC (#233)
            const bool agc = radioFlag(s, "rtlagc");
            if (agc != agc_ && rtl().set_agc_mode(dev_, agc ? 1 : 0) == 0) agc_ = agc;
        }
        // At open the off state is written only on a Blog V3/V4, which can power up with the bias-tee on. On a generic dongle librtlsdr drives
        // GPIO0 for this, and that pin can be wired to something else (an input or LNA switch, #794), so it is left alone unless the user asks.
        const bool writeBias = live ? s.biasTee != bias_ : (s.biasTee || model_ == kBlogV3 || model_ == kBlogV4);
        if (rtl().set_bias_tee && writeBias) {
            if (rtl().set_bias_tee(dev_, s.biasTee ? 1 : 0) == 0) bias_ = s.biasTee;
            else if (s.biasTee) { DIAG(821014, "The RTL-SDR refused to switch the antenna bias-tee on, so the antenna gets no power."); fprintf(stderr, "RTL-SDR: the radio refused the bias-tee\n"); fflush(stderr); }
        }
        // the tuner offers a fixed list of gains (tenths of a dB): take the closest
        const int n = rtl().get_tuner_gains(dev_, nullptr);
        if (n > 0) {
            std::vector<int> g((size_t)n);
            rtl().get_tuner_gains(dev_, g.data());
            int best = g[0];
            for (int v : g) if (std::abs(v - (int)std::lround(s.gainDb * 10)) < std::abs(best - (int)std::lround(s.gainDb * 10))) best = v;
            rtl().set_tuner_gain(dev_, best);
        }
        if (tuner_ == kE4000 && rtl().set_tuner_if_gain)   // the IF stages set by hand (#233), after the tuner gain; -1 = not touched
            for (int st = 1; st <= 6; st++) {
                const double v = radioNumber(s, "gain.if" + std::to_string(st), -1);
                if (v != -1) rtl().set_tuner_if_gain(dev_, st, (int)std::lround(v * 10));
            }
        return true;
    }
    void closeDevice() override {
        if (dev_ && bias_ && rtl().set_bias_tee) rtl().set_bias_tee(dev_, 0);   // antenna power never stays on after OnAir lets go of the radio
        bias_ = false;
        if (dev_) rtl().close(dev_);
        dev_ = nullptr;
    }
    void streamLoop() override {
        rtl().reset_buffer(dev_);
#ifdef __APPLE__
        // On macOS the samples are read one block at a time. librtlsdr's read_async can return while a cancelled transfer is still in
        // flight and free it: libusb keeps it in its list of transfers, and the next control transfer (rtlsdr_close() setting the
        // demodulator back) walks into the freed one and crashes (issue #14, a Mac with an RTL-SDR crashing on Stop; the cancel there
        // completes later than on Linux or Windows). The radio streams without pause once reset_buffer() is done, so each read returns
        // within the 100 ms of samples it asks for, and stop() waits for at most that.
        if (rtl().read_sync) {
            readSyncLoop();
            return;
        }
#endif
        // blocks until cancel_async(); 15 buffers of 256 kB (the library's defaults)
        // scan mode (a scanner opened the radio): 16 KiB transfers, so the samples of the old frequency leave the pipe in ms after a retune
        rtl().read_async(dev_, &RtlSource::callback, this, 0, scan_ ? (uint32_t)sweep::kScanBlockBytes : 0);
    }
    void interrupt() override { if (dev_) rtl().cancel_async(dev_); }   // (a blocking read_sync ends with its block)

private:
#ifdef __APPLE__
    // read_sync has one USB transfer in flight: while none is, the dongle's small FIFO overflows and samples are lost. When each read
    // waited for the conversion, the app lost 0.4-0.65% of the samples at 2.56 Msps (more with the window in the background), and a
    // narrowband decoder loses its symbol timing at every gap. So this thread only reads, back to back, and a second thread converts the
    // blocks in order: 0.03-0.05%. Stop still waits for at most one block.
    void readSyncLoop() {
        const size_t bytes = scan_ ? sweep::kScanBlockBytes : (size_t)std::clamp(std::lround(rate_ * 2 * 0.1 / 16384) * 16384, 16384L, 262144L);
        std::mutex mu;
        std::condition_variable cv;
        std::deque<std::vector<unsigned char>> full;   // read, waiting for the conversion
        std::vector<std::vector<unsigned char>> spare;  // converted, for the next reads
        bool done = false;
        std::thread conv = dect2::namedThread("onair-sdr-conv", [&] {
            for (;;) {
                std::vector<unsigned char> b;
                {
                    std::unique_lock<std::mutex> lk(mu);
                    cv.wait(lk, [&] { return done || !full.empty(); });
                    if (full.empty()) return;
                    b = std::move(full.front());
                    full.pop_front();
                }
                if (run_) convert(b.data(), (uint32_t)b.size());
                std::lock_guard<std::mutex> lk(mu);
                spare.push_back(std::move(b));
            }
        });
        setThreadPriority(ThreadPriority::Realtime);
        while (run_) {
            std::vector<unsigned char> b;
            {
                std::lock_guard<std::mutex> lk(mu);
                if (!spare.empty()) { b = std::move(spare.back()); spare.pop_back(); }
            }
            b.resize(bytes);
            int got = 0;
            if (rtl().read_sync(dev_, b.data(), (int)bytes, &got) < 0) break;   // unplugged, or the stream died: reopened by the caller
            if (got <= 0) continue;
            b.resize((size_t)got);
            std::lock_guard<std::mutex> lk(mu);
            if (full.size() < 16) full.push_back(std::move(b));   // more than about 1 s behind: the ring would drop it anyway
            cv.notify_one();
        }
        { std::lock_guard<std::mutex> lk(mu); done = true; }
        cv.notify_one();
        conv.join();
    }
#endif
    // where the radio with serial_ is now: the listed position while it is still there, else the first with that serial (many dongles share
    // one, such as 00000001); -1 = unknown (no serial, or a radio whose strings cannot be read), -2 = every radio was read and it is not there
    int indexOfSerial() const {
        if (serial_.empty()) return -1;
        const uint32_t n = rtl().get_device_count();
        int first = -1;
        bool unread = false;
        for (uint32_t i = 0; i < n && i < 16; i++) {
            char vendor[256] = {0}, product[256] = {0}, serial[256] = {0};
            if (rtl().get_device_usb_strings(i, vendor, product, serial) != 0) { unread = true; continue; }
            if (trimmed(serial, sizeof serial) != serial_) continue;
            if (i == index_) return (int)i;
            if (first < 0) first = (int)i;
        }
        if (first >= 0) return first;
        return n > 0 && !unread ? -2 : -1;
    }
    static void DECT2_CALL callback(unsigned char* buf, uint32_t len, void* ctx) {
        auto* self = static_cast<RtlSource*>(ctx);
        if (!self->run_) { rtl().cancel_async(self->dev_); return; }
        self->convert(buf, len);
    }
    void convert(const unsigned char* buf, uint32_t len) {
        const size_t n = len / 2;
        conv_.resize(n);
        for (size_t i = 0; i < n; i++) conv_[i] = cf32((buf[2 * i] - 127.4f) / 128.f, (buf[2 * i + 1] - 127.4f) / 128.f);
        push(conv_.data(), n);
    }
    uint32_t index_;
    std::string serial_;
    RtlApi::rtlsdr_dev_t* dev_ = nullptr;
    int tuner_ = kTunerUnknown;
    RtlModel model_ = kGeneric;
    bool v4_ = false, bias_ = false, offset_ = false, agc_ = false;
    int ds_ = 0;    // direct sampling in use: 0 off, 1 I, 2 Q
    int ppm_ = 0;   // the correction the library has
    double lo_ = 0, hi_ = 0;
};

void listRtl(std::vector<DeviceInfo>& out) {
    if (!rtl().ok) return;
    const uint32_t n = rtl().get_device_count();
    const size_t first = out.size();
    for (uint32_t i = 0; i < n && i < 16; i++) {
        char vendor[256] = {0}, product[256] = {0}, serial[256] = {0};
        rtl().get_device_usb_strings(i, vendor, product, serial);
        DeviceInfo d;
        d.kind = DeviceInfo::Native;
        d.board = "rtlsdr";
        d.nativeArgs = std::to_string(i);
        d.serial = trimmed(serial, sizeof serial);
        std::string label = trimmed(product, sizeof product);
        const RtlModel model = rtlModel(i);
        if (model == kDxPatrol) label = "DXpatrol SDR (RTL2832U)";
        else if (isBlogV4Lite(trimmed(vendor, sizeof vendor), label)) label = "RTL-SDR Blog V4 Lite";
        else if (label.empty()) { const char* nm = rtl().get_device_name(i); label = nm ? nm : "RTL-SDR"; }
        d.name = label + (d.serial.empty() ? "" : " " + d.serial) + " (native, experimental)";
        d.maxRateHz = kDxpMaxRate; d.minRateHz = 0.9e6;
        d.rateRanges = {{0.225001e6, 0.3e6}, {0.900001e6, kDxpMaxRate}};   // librtlsdr refuses 0.3 to 0.9 Msps (and above 3.2); the dongles (NESDR SMArt v5 ...) are sold for up to 3.2 Msps, some drop samples above 2.56 (the automatic rate stays at or below 2.56)
        d.gainMinDb = 0; d.gainMaxDb = 49.6;
        d.gainNote = atten::note(atten::Radio::RtlSdr);   // the slider stops at the tuner's lowest gain
        int tuner = -1;
        const std::string key = d.nativeArgs + "/" + label + "/" + d.serial;
        {
            std::lock_guard<std::mutex> lk(gTunerMu);
            auto it = gTuner.find(key);
            if (it != gTuner.end()) tuner = it->second;
        }
        if (tuner < 0 && rtl().get_tuner_type) {
            RtlApi::rtlsdr_dev_t* dev = nullptr;
            if (rtl().open(&dev, i) == 0 && dev) {
                tuner = rtl().get_tuner_type(dev);
                rtl().close(dev);
                std::lock_guard<std::mutex> lk(gTunerMu);
                gTuner[key] = tuner;
            }
        }
        tunerRange(tuner, model, d.minFreqHz, d.maxFreqHz);
        d.hasBiasTee = rtl().set_bias_tee != nullptr;
        d.settings = rtlSettings(tuner, model);
        out.push_back(d);
    }
    // two dongles with the same product and serial would be one entry by name (the choice is saved and matched by name): number them (#328)
    for (size_t a = first; a < out.size(); a++) {
        bool dup = false;
        for (size_t b = first; b < out.size(); b++) dup |= b != a && out[b].name == out[a].name;
        if (!dup) continue;
        const size_t at = out[a].name.rfind(" (native");
        out[a].name.insert(at == std::string::npos ? out[a].name.size() : at, " #" + out[a].nativeArgs);
    }
}

std::unique_ptr<IqSource> makeRtl(const DeviceInfo& d) {
    return std::make_unique<RtlSource>((uint32_t)strtoul(d.nativeArgs.c_str(), nullptr, 10), d.serial);
}

} // namespace native

// ---- Kraken / Kerberos hub plumbing (dect2/df/rtl_group.h): the dongles as plain synchronous links
} // namespace dect2
#include "dect2/df/rtl_group.h"
namespace dect2 {
namespace df {
namespace {
struct NativeLink : RtlLink {
    native::RtlApi::rtlsdr_dev_t* d = nullptr;
    ~NativeLink() override { if (d) native::rtl().close(d); }
    bool configure(double f, double r, int g) override {
        auto& a = native::rtl();
        if (a.set_sample_rate(d, (uint32_t)r) < 0 || a.set_center_freq(d, (uint32_t)f) < 0) { DIAG_DEBUG(124621, "The RTL-SDR probe link could not set %.0f Hz at %.0f samples per second, so this setting is skipped.", f, r); return false; }
        if (g < 0) a.set_tuner_gain_mode(d, 0);
        else { a.set_tuner_gain_mode(d, 1); a.set_tuner_gain(d, g); }
        return a.reset_buffer(d) >= 0;
    }
    int readSync(uint8_t* b, int n) override {
        auto& a = native::rtl(); int got = 0;
        if (!a.read_sync || a.read_sync(d, b, n, &got) < 0) return -1;
        return got;
    }
    bool setGpio0(bool on) override { auto& a = native::rtl(); return a.set_bias_tee && a.set_bias_tee(d, on ? 1 : 0) >= 0; }
};
}
std::vector<RtlInfo> listNativeRtl() {
    std::vector<RtlInfo> v;
    auto& a = native::rtl();
    if (!a.ok) return v;
    uint32_t n = a.get_device_count();
    for (uint32_t i = 0; i < n && i < 16; i++) {
        char vendor[256] = {0}, product[256] = {0}, serial[256] = {0};
        if (a.get_device_usb_strings(i, vendor, product, serial) != 0) continue;
        v.push_back({(int)i, serial, product});
    }
    return v;
}
std::unique_ptr<RtlLink> makeNativeRtlLink(int index) {
    auto& a = native::rtl();
    if (!a.ok) return nullptr;
    auto l = std::make_unique<NativeLink>();
    if (a.open(&l->d, (uint32_t)index) != 0) return nullptr;
    return l;
}
}   // namespace df
} // namespace dect2

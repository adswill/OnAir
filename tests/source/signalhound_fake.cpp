// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// A fake of Signal Hound's device APIs (bb_api, sp_api, sm_api and vsg_api) for tests/source/test_signalhound.cpp: the functions
// source_signalhound.cpp loads, with the same names and the declarations of core/src/source/signalhound_api_min.h, all in this one
// library (the test copies it under their names). Each family lists its devices (a BB60D and a BB60C, two SP145, an SM200B and an
// SM435B), keeps what was set, and plays a tone in float I/Q blocks (an eighth of a turn per sample: +rate/8, at half the reference
// level, in the APIs' scale where I*I + Q*Q is mW). It behaves as the API manuals say: the list has the devices this program has not
// opened; a setting only counts at the next configure, which ends the stream that runs; a read waits for its samples; a reset closes
// the device, which is then away for a moment.
// fake_sh_num / fake_sh_set let the test look at the state and steer it; the keys start with "bb.", "sp." or "sm.".
#include "../../core/src/source/signalhound_api_min.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <map>
#include <mutex>
#include <string>
#include <thread>

#ifdef _WIN32
#define FAKE_EXPORT extern "C" __declspec(dllexport)
#else
#define FAKE_EXPORT extern "C" __attribute__((visibility("default")))
#endif

using namespace dect2::sighound;

namespace {

constexpr Status kErrGeneric = -4, kErrNotOpen = -3, kErrNotFound = -2, kWarnClamped = 1;
std::recursive_mutex mu;
std::map<std::string, double> num;   // counters and settings

double get(const std::string& k, double def = 0) { auto it = num.find(k); return it == num.end() ? def : it->second; }
void bump(const std::string& k) { num[k] = get(k) + 1; }

struct Dev {
    bool open = false, streaming = false;
    double centre = 1e9, ref = -20, bw = 0;   // what was set
    int dec = 1, dtype = -1, extRef = 0, filter = 0, presel = 1, gps = 0, lte = 0;
    bool lteRun = false;
    double centreRun = 1e9, refRun = -20;     // what the stream runs with: taken at the configure
    int decRun = 1;
    long long produced = 0;                   // samples of this stream
};
struct Fam {
    std::string p;      // "bb."
    double base;
    int maxDec, serial0;
    Dev d[2];
    int count() const { return (int)get(p + "count", 1); }
    Dev* at(int device) { return device >= 0 && device < 2 && d[device].open ? &d[device] : nullptr; }
};
Fam bb{"bb.", 40e6, 8192, 23000001, {}}, sp{"sp.", 61.44e6, 8192, 24000001, {}}, sm{"sm.", 50e6, 4096, 22000001, {}};
double rateOf(const Fam& f, const Dev& d) { return (d.lteRun ? 61.44e6 : f.base) / d.decRun; }

// the serials of the devices that are not open, as the APIs list them
int listOf(Fam& f, int* serials, int* index, int room) {
    bump(f.p + "list");
    int n = 0;
    for (int i = 0; i < f.count() && i < 2; i++) {
        if (f.d[i].streaming) bump(f.p + "list_while_streaming");
        if (f.d[i].open || n >= room) continue;
        if (index) index[n] = i;
        serials[n++] = f.serial0 + i;
    }
    return n;
}
Status openOf(Fam& f, int* device, int serial) {
    const int i = serial - f.serial0;
    if (!device || i < 0 || i >= f.count() || i >= 2 || get(f.p + "busy") > 0) return kErrNotFound;
    if (get(f.p + "booting") > 0) { num[f.p + "booting"] = get(f.p + "booting") - 1; bump(f.p + "open_while_booting"); return kErrNotFound; }   // after a reset
    if (f.d[i].open) { bump(f.p + "open_twice"); return kErrNotFound; }
    f.d[i] = Dev{};
    f.d[i].open = true;
    *device = i;
    bump(f.p + "open");
    return kNoError;
}
Status closeOf(Fam& f, int device) {
    Dev* d = f.at(device);
    if (!d) return kErrNotOpen;
    d->open = d->streaming = false;
    bump(f.p + "close");
    return kNoError;
}
// a full reset: the device is closed (the BB API leaves that to the program) and is not there for the next two tries to open it
Status presetOf(Fam& f, int device, bool closes) {
    Dev* d = f.at(device);
    if (!d) return kErrNotOpen;
    d->streaming = false;
    if (closes) { d->open = false; bump(f.p + "close"); }
    num[f.p + "booting"] = 2;
    bump(f.p + "preset");
    return kNoError;
}
// a setting that the device only takes while it is idle
Status idleSet(Fam& f, int device, int Dev::*field, int value) {
    Dev* d = f.at(device);
    if (!d) return kErrNotOpen;
    if (d->streaming) { bump(f.p + "io_while_streaming"); return kErrGeneric; }
    d->*field = value;
    return kNoError;
}
Status abortOf(Fam& f, int device) {
    Dev* d = f.at(device);
    if (!d) return kErrNotOpen;
    d->streaming = false;
    bump(f.p + "abort");
    return kNoError;
}
Status refOf(Fam& f, int device, double dbm) {
    Dev* d = f.at(device);
    if (!d) return kErrNotOpen;
    if (get(f.p + "refuse_ref") > 0) return kErrGeneric;
    Status r = kNoError;
    if (dbm > 20) { dbm = 20; r = kWarnClamped; }
    d->ref = dbm;
    num[f.p + "ref"] = dbm;
    return r;
}
Status centreOf(Fam& f, int device, double hz) {
    Dev* d = f.at(device);
    if (!d) return kErrNotOpen;
    if (hz <= 0 || hz > 45e9) return kErrGeneric;
    d->centre = hz;
    num[f.p + "centre"] = hz;
    return kNoError;
}
Status decOf(Fam& f, int device, int dec) {
    Dev* d = f.at(device);
    if (!d) return kErrNotOpen;
    if (dec < 1 || dec > f.maxDec || (dec & (dec - 1))) return kErrGeneric;
    d->dec = dec;
    return kNoError;
}
Status startOf(Fam& f, int device) {
    Dev* d = f.at(device);
    if (!d) return kErrNotOpen;
    d->streaming = false;   // (a configure ends what ran)
    if (get(f.p + "fail_start") > 0) return kErrGeneric;
    d->centreRun = d->centre;
    d->refRun = d->ref;
    d->decRun = d->dec;
    d->lteRun = d->lte != 0;
    d->produced = 0;
    d->streaming = true;
    num[f.p + "centre_run"] = d->centreRun;
    num[f.p + "ref_run"] = d->refRun;
    num[f.p + "dec_run"] = d->decRun;
    num[f.p + "bw_run"] = d->bw;
    num[f.p + "dtype_run"] = d->dtype;
    num[f.p + "ext_ref_run"] = d->extRef;
    num[f.p + "filter_run"] = d->filter;
    num[f.p + "presel_run"] = d->presel;
    num[f.p + "gps_run"] = d->gps;
    num[f.p + "lte_run"] = d->lte;
    bump(f.p + "start");
    return kNoError;
}
Status paramsOf(Fam& f, int device, double* rate, double* bw) {
    Dev* d = f.at(device);
    if (!d || !d->streaming) return kErrNotOpen;
    if (rate) *rate = rateOf(f, *d);
    if (bw) *bw = d->bw;
    return kNoError;
}
// one block of the tone; `lost`: the sample loss flag of the call
Status readOf(Fam& f, int device, void* iq, int pairs, int* lost) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));   // (the real call waits for its samples; 100 blocks a second here, whatever the rate)
    std::lock_guard<std::recursive_mutex> l(mu);
    Dev* d = f.at(device);
    if (!d || !d->streaming || !iq || pairs <= 0) return kErrNotOpen;
    if (get(f.p + "fail_after") > 0 && get(f.p + "blocks") >= get(f.p + "fail_after")) {   // unplugged
        num[f.p + "fail_after"] = 0;
        d->streaming = false;
        bump(f.p + "failed_stream");
        return kErrGeneric;
    }
    static const double c8[8] = {1, 0.70710678118654752, 0, -0.70710678118654752, -1, -0.70710678118654752, 0, 0.70710678118654752};
    const double amp = 0.5 * std::pow(10.0, d->refRun / 20.0);
    float* out = static_cast<float*>(iq);
    for (int k = 0; k < pairs; k++) {
        const int ph = int((d->produced + k) & 7);
        out[2 * k] = float(amp * c8[ph]);
        out[2 * k + 1] = float(amp * c8[(ph + 6) & 7]);   // the sine: the cosine a quarter of a turn earlier
    }
    d->produced += pairs;
    if (lost) *lost = get(f.p + "loss") > 0 ? 1 : 0;
    bump(f.p + "blocks");
    num[f.p + "pairs"] = pairs;
    num[f.p + "run_rate"] = rateOf(f, *d);
    return (Status)get(f.p + "status");
}

} // namespace

#define LOCK std::lock_guard<std::recursive_mutex> l(mu)

FAKE_EXPORT double fake_sh_num(const char* k) { LOCK; return get(k); }
FAKE_EXPORT void fake_sh_set(const char* k, double v) { LOCK; num[k] = v; }

// ------------------------------------------------------------------ bb_api
FAKE_EXPORT const char* bbGetErrorString(Status s) { return s == kNoError ? "No error" : "Fake BB error"; }
FAKE_EXPORT const char* bbGetAPIVersion(void) { return "0.0.fake"; }
FAKE_EXPORT Status bbGetSerialNumberList2(int serials[kBbMaxDevices], int types[kBbMaxDevices], int* count) {
    LOCK;
    int index[2] = {};
    const int n = listOf(bb, serials, index, kBbMaxDevices);
    for (int i = 0; i < n; i++) types[i] = index[i] == 0 ? kBbTypeBb60d : kBbTypeBb60c;
    if (count) *count = n;
    return kNoError;
}
FAKE_EXPORT Status bbOpenDeviceBySerialNumber(int* device, int serial) { LOCK; return openOf(bb, device, serial); }
FAKE_EXPORT Status bbCloseDevice(int device) { LOCK; return closeOf(bb, device); }
FAKE_EXPORT Status bbAbort(int device) { LOCK; return abortOf(bb, device); }
FAKE_EXPORT Status bbPreset(int device) { LOCK; return presetOf(bb, device, false); }
FAKE_EXPORT Status bbConfigureGainAtten(int device, int gain, int atten) {
    LOCK;
    if (!bb.at(device)) return kErrNotOpen;
    num["bb.gain"] = gain;
    num["bb.atten"] = atten;
    return kNoError;
}
FAKE_EXPORT Status bbConfigureRefLevel(int device, double dbm) { LOCK; return refOf(bb, device, dbm); }
FAKE_EXPORT Status bbConfigureIQCenter(int device, double hz) { LOCK; return centreOf(bb, device, hz); }
FAKE_EXPORT Status bbConfigureIQ(int device, int dec, double bw) {
    LOCK;
    const Status s = decOf(bb, device, dec);
    if (s < 0) return s;
    bb.d[device].bw = bw;
    return kNoError;
}
FAKE_EXPORT Status bbConfigureIQDataType(int device, int type) { LOCK; Dev* d = bb.at(device); if (!d) return kErrNotOpen; d->dtype = type; return kNoError; }
FAKE_EXPORT Status bbConfigureIO(int device, uint32_t port1, uint32_t port2) {
    LOCK;
    Dev* d = bb.at(device);
    if (!d) return kErrNotOpen;
    if (d->streaming) { bump("bb.io_while_streaming"); return kErrGeneric; }   // (the device must be idle)
    d->extRef = (int)port1;
    num["bb.port2"] = port2;
    bump("bb.set_io");
    return kNoError;
}
FAKE_EXPORT Status bbInitiate(int device, uint32_t mode, uint32_t flag) {
    LOCK;
    if (mode != kBbStreaming || flag != kBbStreamIq) return kErrGeneric;
    return startOf(bb, device);
}
FAKE_EXPORT Status bbQueryIQParameters(int device, double* rate, double* bw) { LOCK; return paramsOf(bb, device, rate, bw); }
FAKE_EXPORT Status bbGetIQUnpacked(int device, void* iq, int pairs, int* triggers, int triggerCount, int purge, int* remaining, int* loss, int* sec, int* nano) {
    (void)triggers; (void)triggerCount; (void)purge;
    if (remaining) *remaining = 0;
    if (sec) *sec = 0;
    if (nano) *nano = 0;
    return readOf(bb, device, iq, pairs, loss);
}

// ------------------------------------------------------------------ sp_api and sm_api: the same shape
#define SP_SM_COMMON(pre, fam)                                                                                                             \
    FAKE_EXPORT const char* pre##GetErrorString(Status s) { return s == kNoError ? "No error" : "Fake " #pre " error"; }                   \
    FAKE_EXPORT const char* pre##GetAPIVersion(void) { return "0.0.fake"; }                                                                \
    FAKE_EXPORT Status pre##OpenDeviceBySerial(int* device, int serial) { LOCK; return openOf(fam, device, serial); }                      \
    FAKE_EXPORT Status pre##CloseDevice(int device) { LOCK; return closeOf(fam, device); }                                                 \
    FAKE_EXPORT Status pre##Abort(int device) { LOCK; return abortOf(fam, device); }                                                       \
    FAKE_EXPORT Status pre##SetAttenuator(int device, int atten) { LOCK; if (!fam.at(device)) return kErrNotOpen; num[fam.p + "atten"] = atten; return kNoError; } \
    FAKE_EXPORT Status pre##SetRefLevel(int device, double dbm) { LOCK; return refOf(fam, device, dbm); }                                  \
    FAKE_EXPORT Status pre##SetIQCenterFreq(int device, double hz) { LOCK; return centreOf(fam, device, hz); }                             \
    FAKE_EXPORT Status pre##SetIQSampleRate(int device, int dec) { LOCK; return decOf(fam, device, dec); }                                 \
    FAKE_EXPORT Status pre##SetIQDataType(int device, int type) { LOCK; Dev* d = fam.at(device); if (!d) return kErrNotOpen; d->dtype = type; return kNoError; } \
    FAKE_EXPORT Status pre##SetReference(int device, int ref) {                                                                            \
        LOCK;                                                                                                                              \
        Dev* d = fam.at(device);                                                                                                           \
        if (!d) return kErrNotOpen;                                                                                                        \
        if (d->streaming) { bump(fam.p + "io_while_streaming"); return kErrGeneric; }                                                      \
        d->extRef = ref;                                                                                                                   \
        return kNoError;                                                                                                                   \
    }                                                                                                                                      \
    FAKE_EXPORT Status pre##SetPreselector(int device, int on) { LOCK; return idleSet(fam, device, &Dev::presel, on); }                    \
    FAKE_EXPORT Status pre##SetGPSTimebaseUpdate(int device, int on) { LOCK; return idleSet(fam, device, &Dev::gps, on); }                 \
    FAKE_EXPORT Status pre##Configure(int device, int mode) { LOCK; return mode == 3 ? startOf(fam, device) : kErrGeneric; }               \
    FAKE_EXPORT Status pre##GetIQParameters(int device, double* rate, double* bw) { LOCK; return paramsOf(fam, device, rate, bw); }        \
    FAKE_EXPORT Status pre##GetIQ(int device, void* iq, int pairs, double* triggers, int triggerCount, int64_t* ns, int purge, int* loss, int* remaining) { \
        (void)triggers; (void)triggerCount; (void)purge;                                                                                   \
        if (ns) *ns = 0;                                                                                                                   \
        if (remaining) *remaining = 0;                                                                                                     \
        return readOf(fam, device, iq, pairs, loss);                                                                                       \
    }

SP_SM_COMMON(sp, sp)
SP_SM_COMMON(sm, sm)

FAKE_EXPORT Status spGetDeviceList(int* serials, int* count) {
    LOCK;
    if (!serials || !count) return kErrGeneric;
    *count = listOf(sp, serials, nullptr, *count);   // (the size of the array on the way in)
    return kNoError;
}
FAKE_EXPORT Status spPresetDevice(int device) { LOCK; return presetOf(sp, device, true); }
FAKE_EXPORT Status smPreset(int device) { LOCK; return presetOf(sm, device, true); }
FAKE_EXPORT Status spSetIQSoftwareFilter(int device, int on) { LOCK; Dev* d = sp.at(device); if (!d) return kErrNotOpen; d->filter = on; return kNoError; }
FAKE_EXPORT Status spSetIQBandwidth(int device, double bw) { LOCK; Dev* d = sp.at(device); if (!d) return kErrNotOpen; d->bw = bw; return kNoError; }

FAKE_EXPORT Status smGetDeviceList2(int* serials, int* types, int* count) {
    LOCK;
    int index[2] = {};
    const int n = listOf(sm, serials, index, kSmMaxDevices);
    for (int i = 0; i < n; i++) types[i] = index[i] == 0 ? kSmTypeSm200b : kSmTypeSm435b;
    if (count) *count = n;
    return kNoError;
}
FAKE_EXPORT Status smSetIQBaseSampleRate(int device, int base) { LOCK; Dev* d = sm.at(device); if (!d) return kErrNotOpen; d->lte = base; num["sm.base"] = base; return kNoError; }
FAKE_EXPORT Status smSetIQBandwidth(int device, int filter, double bw) {
    LOCK;
    Dev* d = sm.at(device);
    if (!d) return kErrNotOpen;
    d->filter = filter;
    d->bw = bw;
    return kNoError;
}

// ------------------------------------------------------------------ vsg_api: one VSG60A (and a VSG200 with "vsg.count" 2)
namespace {
struct Gen {
    bool open = false, rf = true;
    double freq = 1e9, level = -10, rate = 1e6;
    int timebase = 0;
    double t0 = 0;            // when the first sample of this run was submitted
    long long sent = 0;       // samples of this run
} gen[2];
constexpr int kGenSerial0 = 25000001;
double nowSec() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
Gen* genAt(int h) { return h >= 0 && h < 2 && gen[h].open ? &gen[h] : nullptr; }
} // namespace

FAKE_EXPORT const char* vsgGetErrorString(Status s) { return s == kNoError ? "No error" : "Fake VSG error"; }
FAKE_EXPORT const char* vsgGetAPIVersion(void) { return "0.0.fake"; }
FAKE_EXPORT Status vsgGetDeviceList2(int* serials, int* types, int* count) {
    LOCK;
    if (!serials || !types || !count) return kErrGeneric;
    bump("vsg.list");
    int n = 0;
    for (int i = 0; i < (int)get("vsg.count", 1) && i < 2 && n < *count; i++) {
        if (gen[i].open) continue;
        serials[n] = kGenSerial0 + i;
        types[n++] = i == 0 ? kVsgType60 : kVsgType200;
    }
    *count = n;
    return kNoError;
}
FAKE_EXPORT Status vsgOpenDeviceBySerial(int* handle, int serial) {
    LOCK;
    const int i = serial - kGenSerial0;
    if (!handle || i < 0 || i >= (int)get("vsg.count", 1) || i >= 2 || get("vsg.busy") > 0 || gen[i].open) return kErrNotFound;
    gen[i] = Gen{};
    gen[i].open = true;
    *handle = i;
    bump("vsg.open");
    return kNoError;
}
FAKE_EXPORT Status vsgCloseDevice(int h) { LOCK; Gen* g = genAt(h); if (!g) return kErrNotOpen; g->open = false; bump("vsg.close"); return kNoError; }
FAKE_EXPORT Status vsgAbort(int h) { LOCK; Gen* g = genAt(h); if (!g) return kErrNotOpen; g->sent = 0; bump("vsg.abort"); return kNoError; }
FAKE_EXPORT Status vsgSetRFOutputState(int h, int on) {
    LOCK;
    Gen* g = genAt(h);
    if (!g) return kErrNotOpen;
    g->rf = on != 0;
    num["vsg.rf"] = on;
    if (!on) num["vsg.sent_at_off"] = get("vsg.samples");
    return kNoError;
}
FAKE_EXPORT Status vsgSetTimebase(int h, int state) { LOCK; Gen* g = genAt(h); if (!g) return kErrNotOpen; g->timebase = state; num["vsg.timebase"] = state; return kNoError; }
FAKE_EXPORT Status vsgSetFrequency(int h, double hz) {
    LOCK;
    Gen* g = genAt(h);
    if (!g) return kErrNotOpen;
    if (hz <= 0) return kErrGeneric;
    g->freq = hz;
    num["vsg.freq"] = hz;
    bump("vsg.set_freq");
    return kNoError;
}
FAKE_EXPORT Status vsgSetLevel(int h, double dbm) {
    LOCK;
    Gen* g = genAt(h);
    if (!g) return kErrNotOpen;
    Status r = kNoError;
    if (dbm > kVsgMaxLevelDbm) { dbm = kVsgMaxLevelDbm; r = kVsgSettingClamped; }
    if (dbm < kVsgMinLevelDbm) { dbm = kVsgMinLevelDbm; r = kVsgSettingClamped; }
    g->level = dbm;
    num["vsg.level"] = dbm;
    return r;
}
FAKE_EXPORT Status vsgSetSampleRate(int h, double rate) {
    LOCK;
    Gen* g = genAt(h);
    if (!g) return kErrNotOpen;
    if (rate < kVsgMinRateHz || rate > kVsgMaxRateHz) return kErrGeneric;
    if (g->sent > 0) bump("vsg.rate_while_sending");
    g->rate = rate;
    num["vsg.rate"] = rate;
    return kNoError;
}
FAKE_EXPORT Status vsgGetSampleRate(int h, double* rate) { LOCK; Gen* g = genAt(h); if (!g || !rate) return kErrNotOpen; *rate = g->rate; return kNoError; }
// The queue holds a fifth of a second: the call waits until the samples fit, as the generator's does
FAKE_EXPORT Status vsgSubmitIQ(int h, float* iq, int pairs) {
    double wait = 0;
    {
        LOCK;
        Gen* g = genAt(h);
        if (!g || !iq || pairs <= 0) return kErrNotOpen;
        if (get("vsg.fail_after") > 0 && get("vsg.samples") >= get("vsg.fail_after")) { num["vsg.fail_after"] = 0; bump("vsg.failed"); return kErrGeneric; }
        if (!g->rf) bump("vsg.submit_while_off");
        if (g->sent == 0) g->t0 = nowSec();
        double peak = get("vsg.peak");
        for (int k = 0; k < 2 * pairs; k++) peak = std::max(peak, (double)std::fabs(iq[k]));
        num["vsg.peak"] = peak;
        num["vsg.first_i"] = get("vsg.samples") == 0 ? iq[0] : get("vsg.first_i");
        g->sent += pairs;
        num["vsg.samples"] = get("vsg.samples") + pairs;
        bump("vsg.submits");
        wait = double(g->sent) / g->rate - 0.2 - (nowSec() - g->t0);   // how far the queue is beyond its fifth of a second
    }
    if (wait > 0) std::this_thread::sleep_for(std::chrono::duration<double>(wait));
    return kNoError;
}
FAKE_EXPORT Status vsgFlushAndWait(int h) {
    double wait = 0;
    {
        LOCK;
        Gen* g = genAt(h);
        if (!g) return kErrNotOpen;
        if (g->sent > 0) wait = double(g->sent) / g->rate - (nowSec() - g->t0);   // until the last sample has left
        g->sent = 0;
        bump("vsg.flush");
    }
    if (wait > 0) std::this_thread::sleep_for(std::chrono::duration<double>(wait));
    return kNoError;
}

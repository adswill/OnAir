// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Native drivers for three more WiNRADiO receivers, next to the G33DDC (source_g33ddc.cpp): the G39DDCe (G39DDCAPI.dll), the G69DDCe (G69DDCAPI.dll;
// USB and network) and the G305e (WRG305API.DLL). Each loads the maker's own library at run time when it is installed (Windows; see native_common.h).
// Written from WiNRADiO's published API documents (winradio.com/home/g39ddc_sdk-doc.htm, g69ddc_sdk-doc.htm, g305_sdk-doc.htm) WITHOUT a radio and
// without the header files: NOT TESTED on real hardware. Details taken from the documents only in outline are marked "assumed".
//
// G39DDCe / G69DDCe: the wide DDC1 I/Q stream (16 or 32 bits), the DDC type with the smallest sample rate that is at least the rate asked for, the front end
// set to a multiple of its step and the DDC1 offset carrying the rest. The G305e has no I/Q: its IF codec stream (real 16-bit samples at the second IF,
// CodecStart/CodecRead) is mixed to baseband here, at an assumed 48 kHz.
// The APIs are not thread-safe ("one receiver from a single thread"): every call for one radio goes through one thread (DevThread).
#include "dect2/common/diag.h"
#include "dect2/common/thread_name.h"
#include "native_common.h"
#include "winradio_convert.h"
#include <condition_variable>
#include <deque>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <future>
#include <functional>

namespace dect2 {
namespace native {

#if defined(_WIN32)
#define WR_CALL __stdcall
#else
#define WR_CALL
#endif

namespace {

typedef int32_t WrBool;
enum class Fam { G39, G69, G305 };

// the DDC1 callbacks: the G39 passes a channel, the G69 a DDC1 channel id; both then buffer, count, bits, user
typedef void(WR_CALL* WrDdc1Cb)(uint32_t channel, const void* buf, uint32_t n, uint32_t bits, uintptr_t user);
#pragma pack(push, 1)
// G39DDC_CALLBACKS / G69DDC_CALLBACKS in the documented order; only the DDC1 stream is used. The first member is the IF callback (G39) or the ADC snapshot (G69).
struct WrCallbacks {
    void* first = nullptr;
    WrDdc1Cb ddc1 = nullptr;
    void* rest[6] = {nullptr, nullptr, nullptr, nullptr, nullptr, nullptr};
};
struct WrDdcInfo { uint32_t SampleRate, Bandwidth, BitsPerSample; };
// the start of G39DDC_DEVICE_INFO and G69DDC_DEVICE_INFO: the same first members in both
struct WrInfoHead { char devicePath[260]; uint8_t interfaceType; char serial[9]; };
#pragma pack(pop)
constexpr size_t kSerialOff = offsetof(WrInfoHead, serial);
constexpr uint32_t kBufSamples = 16384;   // I/Q sample sets per buffer: a multiple of 1024 (the G69 wants that above 5 MHz)

// ---------------------------------------------------------------- the G39DDC and G69DDC libraries (same names, different signatures: one struct each)
struct G39Api {
    WrBool(WR_CALL* GetDeviceList)(void*, uint32_t, uint32_t*, uint32_t*) = nullptr;
    int32_t(WR_CALL* OpenDevice)(const char*) = nullptr;
    WrBool(WR_CALL* CloseDevice)(int32_t) = nullptr;
    WrBool(WR_CALL* IsDeviceConnected)(int32_t) = nullptr;
    WrBool(WR_CALL* SetPower)(int32_t, WrBool) = nullptr;
    WrBool(WR_CALL* SetFrontEndFrequency)(int32_t, uint64_t) = nullptr;
    WrBool(WR_CALL* SetAttenuator)(int32_t, uint32_t) = nullptr;
    WrBool(WR_CALL* SetPreamplifier)(int32_t, WrBool) = nullptr;
    WrBool(WR_CALL* GetDDCInfo)(uint32_t, WrDdcInfo*) = nullptr;
    WrBool(WR_CALL* GetDDC1Count)(int32_t, uint32_t, uint32_t*) = nullptr;
    WrBool(WR_CALL* SetDDC1)(int32_t, uint32_t, uint32_t) = nullptr;
    WrBool(WR_CALL* SetDDC1Frequency)(int32_t, uint32_t, int32_t) = nullptr;
    WrBool(WR_CALL* StartDDC1)(int32_t, uint32_t, uint32_t) = nullptr;
    WrBool(WR_CALL* StopDDC1)(int32_t, uint32_t) = nullptr;
    WrBool(WR_CALL* SetCallbacks)(int32_t, const WrCallbacks*, uintptr_t) = nullptr;
    bool ok = false;
    DynLib lib;
    G39Api() {
        if (nativeDisabled() || !lib.open(libNames("g39ddcapi", {}, {"G39DDCAPI.dll"}))) return;
        ok = lib.get(GetDeviceList, "GetDeviceList") && lib.get(OpenDevice, "OpenDevice") && lib.get(CloseDevice, "CloseDevice") &&
             lib.get(SetPower, "SetPower") && lib.get(SetFrontEndFrequency, "SetFrontEndFrequency") && lib.get(SetAttenuator, "SetAttenuator") &&
             lib.get(SetPreamplifier, "SetPreamplifier") && lib.get(GetDDCInfo, "GetDDCInfo") && lib.get(GetDDC1Count, "GetDDC1Count") &&
             lib.get(SetDDC1, "SetDDC1") && lib.get(SetDDC1Frequency, "SetDDC1Frequency") && lib.get(StartDDC1, "StartDDC1") &&
             lib.get(StopDDC1, "StopDDC1") && lib.get(SetCallbacks, "SetCallbacks");
        lib.opt(IsDeviceConnected, "IsDeviceConnected");
    }
};
struct G69Api {
    WrBool(WR_CALL* GetDeviceList)(void**, uint32_t*) = nullptr;
    void(WR_CALL* FreeDeviceList)(void*) = nullptr;
    WrBool(WR_CALL* SearchNetworkDevices)(WrBool(WR_CALL*)(uint32_t, uint16_t, const char*, uint32_t, uintptr_t), uintptr_t, uint32_t) = nullptr;
    int32_t(WR_CALL* OpenDevice)(const char*) = nullptr;
    WrBool(WR_CALL* CloseDevice)(int32_t) = nullptr;
    WrBool(WR_CALL* IsDeviceConnected)(int32_t, WrBool*) = nullptr;
    WrBool(WR_CALL* SetPower)(int32_t, WrBool) = nullptr;
    WrBool(WR_CALL* SetFrontEndFrequency)(int32_t, uint64_t) = nullptr;
    WrBool(WR_CALL* SetAttenuator)(int32_t, uint32_t) = nullptr;
    WrBool(WR_CALL* SetPreamplifier)(int32_t, WrBool) = nullptr;
    WrBool(WR_CALL* GetDDCInfo)(int32_t, uint32_t, WrDdcInfo*) = nullptr;
    WrBool(WR_CALL* CreateDDC1)(int32_t, uint32_t*) = nullptr;
    WrBool(WR_CALL* DeleteDDC)(int32_t, uint32_t) = nullptr;
    WrBool(WR_CALL* GetDDCCount)(int32_t, uint32_t, uint32_t*) = nullptr;
    WrBool(WR_CALL* SetDDC)(int32_t, uint32_t, uint32_t) = nullptr;
    WrBool(WR_CALL* SetDDCFrequency)(int32_t, uint32_t, int32_t) = nullptr;
    WrBool(WR_CALL* StartDDC)(int32_t, uint32_t, uint32_t) = nullptr;
    WrBool(WR_CALL* StopDDC)(int32_t, uint32_t) = nullptr;
    WrBool(WR_CALL* SetCallbacks)(int32_t, const WrCallbacks*, uintptr_t) = nullptr;
    bool ok = false;
    DynLib lib;
    G69Api() {
        if (nativeDisabled() || !lib.open(libNames("g69ddcapi", {}, {"G69DDCAPI.dll"}))) return;
        ok = lib.get(GetDeviceList, "GetDeviceList") && lib.get(OpenDevice, "OpenDevice") && lib.get(CloseDevice, "CloseDevice") &&
             lib.get(SetPower, "SetPower") && lib.get(SetFrontEndFrequency, "SetFrontEndFrequency") && lib.get(SetAttenuator, "SetAttenuator") &&
             lib.get(SetPreamplifier, "SetPreamplifier") && lib.get(GetDDCInfo, "GetDDCInfo") && lib.get(CreateDDC1, "CreateDDC1") &&
             lib.get(GetDDCCount, "GetDDCCount") && lib.get(SetDDC, "SetDDC") && lib.get(SetDDCFrequency, "SetDDCFrequency") &&
             lib.get(StartDDC, "StartDDC") && lib.get(StopDDC, "StopDDC") && lib.get(SetCallbacks, "SetCallbacks");
        lib.opt(FreeDeviceList, "FreeDeviceList"); lib.opt(SearchNetworkDevices, "SearchNetworkDevices"); lib.opt(IsDeviceConnected, "IsDeviceConnected");
        lib.opt(DeleteDDC, "DeleteDDC");
    }
};
struct G305Api {
    int32_t(WR_CALL* OpenRadioDevice)(int32_t) = nullptr;
    WrBool(WR_CALL* CloseRadioDevice)(int32_t) = nullptr;
    WrBool(WR_CALL* IsDeviceConnected)(int32_t) = nullptr;
    WrBool(WR_CALL* SetPower)(int32_t, WrBool) = nullptr;
    WrBool(WR_CALL* SetFrequency)(int32_t, uint32_t) = nullptr;
    int32_t(WR_CALL* GetIF2Frequency)(int32_t) = nullptr;
    WrBool(WR_CALL* SetAtten)(int32_t, WrBool) = nullptr;
    WrBool(WR_CALL* SetRFAmp)(int32_t, WrBool) = nullptr;
    WrBool(WR_CALL* SetAGC)(int32_t, int32_t) = nullptr;
    WrBool(WR_CALL* SetIFGain)(int32_t, int32_t) = nullptr;
    WrBool(WR_CALL* CodecStart)(int32_t, void(WR_CALL*)(void*), void*) = nullptr;
    WrBool(WR_CALL* CodecStop)(int32_t) = nullptr;
    size_t(WR_CALL* CodecRead)(int32_t, void*, size_t) = nullptr;
    bool ok = false;
    DynLib lib;
    G305Api() {
        if (nativeDisabled() || !lib.open(libNames("wrg305api", {}, {"WRG305API.DLL", "WRG305API.dll"}))) return;
        ok = lib.get(OpenRadioDevice, "OpenRadioDevice") && lib.get(CloseRadioDevice, "CloseRadioDevice") && lib.get(SetPower, "SetPower") &&
             lib.get(SetFrequency, "SetFrequency") && lib.get(SetAtten, "SetAtten") && lib.get(SetRFAmp, "SetRFAmp") && lib.get(SetAGC, "SetAGC") &&
             lib.get(SetIFGain, "SetIFGain") && lib.get(CodecStart, "CodecStart") && lib.get(CodecStop, "CodecStop") && lib.get(CodecRead, "CodecRead");
        lib.opt(IsDeviceConnected, "IsDeviceConnected"); lib.opt(GetIF2Frequency, "GetIF2Frequency");
    }
};
G39Api& g39() { static G39Api a; return a; }
G69Api& g69() { static G69Api a; return a; }
G305Api& g305() { static G305Api a; return a; }

// The thread that owns one radio: every call of the API for it runs there, and the caller waits for the result.
class DevThread {
public:
    DevThread() : th_([this] { loop(); }) {}
    ~DevThread() {
        { std::lock_guard<std::mutex> lk(mu_); quit_ = true; }
        cv_.notify_all();
        if (th_.joinable()) th_.join();
    }
    template <class F> auto call(F&& f) -> decltype(f()) {
        using R = decltype(f());
        std::packaged_task<R()> t(std::forward<F>(f));
        auto fut = t.get_future();
        { std::lock_guard<std::mutex> lk(mu_); q_.emplace_back([&t] { t(); }); }
        cv_.notify_all();
        return fut.get();
    }
private:
    void loop() {
        dect2::setThreadName("onair-winradio");
        for (;;) {
            std::function<void()> job;
            {
                std::unique_lock<std::mutex> lk(mu_);
                cv_.wait(lk, [this] { return quit_ || !q_.empty(); });
                if (q_.empty()) return;
                job = std::move(q_.front());
                q_.pop_front();
            }
            job();
        }
    }
    std::mutex mu_;
    std::condition_variable cv_;
    std::deque<std::function<void()>> q_;
    bool quit_ = false;
    std::thread th_;
};

std::mutex gMu;
int gOpen = 0;

struct RadioFacts {
    std::string serial, open;      // the serial number, and the string OpenDevice gets (the serial, or "udp:address:port")
    std::vector<uint32_t> rates;   // the DDC types' sample rates by index (0: unusable)
    double minHz = 9e3, maxHz = 0;
    uint64_t hfMax = 0;
    uint32_t step = 1;
};

const char* famName(Fam f) { return f == Fam::G39 ? "G39DDCe" : f == Fam::G69 ? "G69DDCe" : "G305e"; }
const char* famLib(Fam f) { return f == Fam::G39 ? "G39DDCAPI.dll" : f == Fam::G69 ? "G69DDCAPI.dll" : "WRG305API.DLL"; }
const char* famBoard(Fam f) { return f == Fam::G39 ? "g39ddc" : f == Fam::G69 ? "g69ddc" : "g305"; }
bool famOk(Fam f) { return f == Fam::G39 ? g39().ok : f == Fam::G69 ? g69().ok : g305().ok; }

std::vector<RadioSetting> wrSettings(Fam f) {
    std::vector<RadioSetting> v{ppmSetting(0.01)};
    if (f == Fam::G305)
        v.push_back(choiceSetting("agc", "AGC", "The radio's automatic gain control: off, slow, medium or fast. Medium is the usual choice.",
                                  {"off", "slow", "medium", "fast"}, {"Off", "Slow", "Medium", "Fast"}, "medium"));
    v.push_back(choiceSetting("preamp", "Preamplifier", "The input preamplifier. Off for strong signals; on for weak ones on the high bands.", {"off", "on"}, {"Off", "On"}, "off"));
    if (f == Fam::G305)
        v.push_back(choiceSetting("atten", "Attenuator", "The input attenuator, a switch. On protects against overload from strong signals.", {"off", "on"}, {"Off", "On"}, "off"));
    return v;
}

// (on the radio's thread) the DDC types' rates
std::vector<uint32_t> ddcRates(Fam f, int32_t h, uint32_t id) {
    std::vector<uint32_t> v;
    uint32_t n = 0;
    if (f == Fam::G39) { if (!g39().GetDDC1Count(h, 0, &n)) return v; }
    else if (!g69().GetDDCCount(h, id, &n)) return v;   // the count of types for the DDC1 channel
    if (n == 0 || n > 64) return v;
    for (uint32_t i = 0; i < n; i++) {
        WrDdcInfo in{};
        const bool ok = f == Fam::G39 ? g39().GetDDCInfo(i, &in) != 0 : g69().GetDDCInfo(h, i, &in) != 0;
        v.push_back(ok ? in.SampleRate : 0);
    }
    return v;
}

// the first radio of the family ("" serial when there is none). The layout of the device records is read as documented (serial at its offset; the front
// end limits after the fixed members), see the top of the file.
RadioFacts firstRadio(Fam f) {
    RadioFacts r;
    std::vector<uint8_t> copy;
    if (f == Fam::G39) {
        uint32_t count = 0, item = 0;
        if (!g39().GetDeviceList(nullptr, 0, &count, &item) || count == 0 || count > 16 || item < kSerialOff + 9 || item > 4096) return r;
        copy.assign((size_t)count * item, 0);
        if (!g39().GetDeviceList(copy.data(), (uint32_t)copy.size(), &count, &item)) return r;
    } else {
        void* list = nullptr;
        uint32_t count = 0;
        if (!g69().GetDeviceList(&list, &count) || !list || count == 0) { if (list && g69().FreeDeviceList) g69().FreeDeviceList(list); return r; }
        copy.assign(512, 0);
        std::memcpy(copy.data(), list, 333);   // the first record (333 bytes, packed)
        if (g69().FreeDeviceList) g69().FreeDeviceList(list);
    }
    r.serial = trimmed(reinterpret_cast<const char*>(copy.data()) + kSerialOff, 9);
    r.open = r.serial;
    auto u64 = [&](size_t o) { uint64_t v; std::memcpy(&v, copy.data() + o, 8); return v; };
    auto u32 = [&](size_t o) { uint32_t v; std::memcpy(&v, copy.data() + o, 4); return v; };
    if (f == Fam::G39) {   // ChannelCount at 279, then FrontEndMin, FrontEndMax, FrontEndMaxHF, step, window
        r.minHz = (double)u64(283); r.maxHz = (double)u64(291); r.hfMax = u64(299); r.step = u32(307);
    } else {               // Range1.Bandwidth at 283, Range2: Min (u32), Max (u64), Step (u32)
        r.minHz = (double)u32(287); r.maxHz = (double)u64(291); r.step = u32(299); r.hfMax = (uint64_t)r.minHz > 0 ? (uint64_t)r.minHz - 1 : 0;
    }
    if (r.maxHz <= r.minHz || r.maxHz > 20e9) { r.minHz = 9e3; r.maxHz = f == Fam::G39 ? 1e9 : 6e9; }   // not as documented: a wide range, the radio refuses what it cannot do
    if (r.step == 0 || r.step > 1000000000u) r.step = 1;
    if (r.hfMax == 0) r.hfMax = 60000000;
    r.minHz = std::min(r.minHz, 9e3);
    return r;
}

} // namespace

class WrSource : public NativeSource {
public:
    WrSource(Fam f, std::string open, uint64_t hfMax, uint32_t step, double maxHz)
        : f_(f), open_(std::move(open)), hfMax_(hfMax), step_(step), maxHz_(maxHz) {}
    ~WrSource() override { stop(); }

protected:
    bool openDevice(const TuneSettings& s, std::string& err) override {
        if (!famOk(f_)) {
            DIAG_ERROR(731921, "The WiNRADiO %s library (%s) could not be loaded, so the radio cannot be opened.", famName(f_), famLib(f_));
            err = std::string("WiNRADiO ") + famName(f_) + ": the radio's library (" + famLib(f_) + ") is missing. Install WiNRADiO's application for it, or copy the library next to OnAir SDR (DEVICES.md).";
            openFailure_ = OpenFailure::Final;
            return false;
        }
        std::lock_guard<std::mutex> g(gMu);
        if (h_ >= 0) return true;
        thread_ = std::make_unique<DevThread>();
        const std::string o = open_;
        const Fam f = f_;
        h_ = thread_->call([f, o]() -> int32_t {
            if (f == Fam::G39) return g39().OpenDevice(o.c_str());
            if (f == Fam::G69) return g69().OpenDevice(o.c_str());
            return g305().OpenRadioDevice(std::atoi(o.c_str()));
        });
        if (h_ <= 0 && f_ == Fam::G305) h_ = -1;   // a G305 handle is a positive number
        if (h_ < 0) {
            h_ = -1;
            thread_.reset();
            DIAG_ERROR(284631, "Opening the WiNRADiO %s %s failed, so the radio stays closed.", famName(f_), o.c_str());
            err = std::string("WiNRADiO ") + famName(f_) + ": cannot open the radio (in use by another program, or not connected)";
            return false;
        }
        gOpen++;
        const int32_t h = h_;
        const bool up = thread_->call([=]() -> bool {
            if (f == Fam::G39) { if (!g39().SetPower(h, 1)) return false; rates_ = ddcRates(f, h, 0); return !rates_.empty(); }
            if (f == Fam::G69) {
                if (!g69().SetPower(h, 1) || !g69().CreateDDC1(h, &ddcId_)) return false;
                rates_ = ddcRates(f, h, ddcId_);
                return !rates_.empty();
            }
            return g305().SetPower(h, 1) != 0;
        });
        if (!up) {
            DIAG_ERROR(590251, "The WiNRADiO %s could not be switched on or reports no DDC types, so the radio is closed.", famName(f_));
            err = std::string("WiNRADiO ") + famName(f_) + ": the radio did not start (power on or the list of DDC types failed)";
            closeDevice();
            return false;
        }
        fprintf(stderr, "WiNRADiO %s: opened %s\n", famName(f_), o.c_str());
        fflush(stderr);
        type_ = -1; att_ = pre_ = agc_ = -1;
        return apply(s, err, false);
    }
    bool configure(const TuneSettings& s, std::string& err, bool live) override {
        std::lock_guard<std::mutex> lk(api_);
        return apply(s, err, live);
    }
    void closeDevice() override {
        std::lock_guard<std::mutex> g(gMu);
        std::lock_guard<std::mutex> lk(api_);
        if (h_ < 0) { thread_.reset(); return; }
        const int32_t h = h_;
        const Fam f = f_;
        const uint32_t id = ddcId_;
        thread_->call([=]() -> bool {
            if (f == Fam::G39) { g39().StopDDC1(h, 0); g39().SetCallbacks(h, nullptr, 0); g39().SetPower(h, 0); return g39().CloseDevice(h) != 0; }
            if (f == Fam::G69) {
                g69().StopDDC(h, id); g69().SetCallbacks(h, nullptr, 0);
                if (g69().DeleteDDC) g69().DeleteDDC(h, id);
                g69().SetPower(h, 0);
                return g69().CloseDevice(h) != 0;
            }
            g305().CodecStop(h); g305().SetPower(h, 0);
            return g305().CloseRadioDevice(h) != 0;
        });
        h_ = -1;
        thread_.reset();
        gOpen--;
    }
    void streamLoop() override {
        const int32_t h = h_;
        if (h < 0 || !run_) return;
        const Fam f = f_;
        const uint32_t id = ddcId_;
        WrCallbacks cb;
        cb.ddc1 = &WrSource::callback;
        const bool started = thread_->call([&]() -> bool {
            if (f == Fam::G39) return g39().SetCallbacks(h, &cb, reinterpret_cast<uintptr_t>(this)) && g39().StartDDC1(h, 0, kBufSamples);
            if (f == Fam::G69) return g69().SetCallbacks(h, &cb, reinterpret_cast<uintptr_t>(this)) && g69().StartDDC(h, id, kBufSamples);
            return g305().CodecStart(h, nullptr, nullptr) != 0;
        });
        if (started) { hist_ = {}; stream_ = 1; }
        if (!started) { stream_ = 2; DIAG(417071, "The WiNRADiO %s refused to start the stream, so the source stops.", famName(f)); fprintf(stderr, "WiNRADiO %s: the stream did not start\n", famName(f)); fflush(stderr); return; }
        int idle = 0;
        std::vector<uint8_t> raw(8192 * 2 + 2), carry;
        std::vector<int16_t> pcm;
        while (run_) {
            if (f == Fam::G305) {   // the IF codec has no callback to use here: it is read ten times a second at least
                const size_t got = thread_->call([&]() -> size_t { return g305().CodecRead(h, raw.data(), 8192 * 2); });
                if (got) {
                    carry.insert(carry.end(), raw.begin(), raw.begin() + (long)got);
                    const size_t n = carry.size() / 2;
                    pcm.resize(n);
                    std::memcpy(pcm.data(), carry.data(), n * 2);
                    carry.erase(carry.begin(), carry.begin() + (long)(n * 2));
                    winradio::ifToIq(pcm.data(), n, ifHz_, kIfRate, phase_, hist_, conv_);
                    push(conv_.data(), conv_.size());
                } else std::this_thread::sleep_for(std::chrono::milliseconds(10));
            } else std::this_thread::sleep_for(std::chrono::milliseconds(50));
            if (++idle >= (f == Fam::G305 ? 100 : 20)) {   // about once a second: is the radio still there
                idle = 0;
                const bool alive = thread_->call([=]() -> bool {
                    if (f == Fam::G39) return !g39().IsDeviceConnected || g39().IsDeviceConnected(h) != 0;
                    if (f == Fam::G69) { WrBool c = 1; return !g69().IsDeviceConnected || !g69().IsDeviceConnected(h, &c) || c != 0; }
                    return !g305().IsDeviceConnected || g305().IsDeviceConnected(h) != 0;
                });
                if (!alive) { DIAG(863147, "The WiNRADiO %s is no longer connected, so the sample stream ends.", famName(f)); break; }
            }
        }
        thread_->call([=]() -> bool {
            if (f == Fam::G39) { g39().StopDDC1(h, 0); g39().SetCallbacks(h, nullptr, 0); }
            else if (f == Fam::G69) { g69().StopDDC(h, id); g69().SetCallbacks(h, nullptr, 0); }
            else g305().CodecStop(h);
            return true;
        });
        stream_ = 0;
    }
    // startStream() only launches the stream thread: wait until it has called the radio's start, so a restart for a new rate is complete when retune() returns
    bool waitForStreamStart(std::string& err) override {
        for (int i = 0; i < 500 && stream_ == 0 && run_; i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        if (stream_ == 2) { err = std::string("WiNRADiO ") + famName(f_) + ": the stream did not start"; return false; }
        return true;
    }

private:
    static constexpr double kIfRate = 48000.0;   // assumed: the G305's IF codec rate is not in the documents
    bool apply(const TuneSettings& s, std::string& err, bool live) {
        if (h_ < 0) return false;
        const int32_t h = h_;
        const Fam f = f_;
        const uint32_t id = ddcId_;
        const double fHz = std::clamp(ppmCorrectedHz(std::max(s.centerHz, 0.0), radioPpm(s)), 0.0, maxHz_);
        const int pre = radioOption(s, "preamp", "off") == "on" ? 1 : 0;
        if (f == Fam::G305) {
            if (!live) { stream_ = 0; rate_ = kIfRate; requested_ = s.sampleRate; checkRate(s.sampleRate, err); }
            const int atten = radioOption(s, "atten", "off") == "on" ? 1 : 0;
            const std::string a = radioOption(s, "agc", "medium");
            const int agc = a == "off" ? 0 : a == "slow" ? 1 : a == "fast" ? 3 : 2;
            const int gain = (int)std::clamp(std::lround(s.gainDb), 0L, 100L);
            const bool setIf = ifHz_ == 0;
            const bool ok = thread_->call([=]() -> bool {
                auto& a2 = g305();
                const bool r = a2.SetFrequency(h, (uint32_t)std::llround(fHz)) != 0;
                a2.SetAtten(h, atten); a2.SetRFAmp(h, pre); a2.SetAGC(h, agc); a2.SetIFGain(h, gain);
                if (setIf && a2.GetIF2Frequency) ifHz_ = a2.GetIF2Frequency(h);
                return r;
            });
            if (ifHz_ == 0) ifHz_ = 12000;   // assumed when the library cannot say
            if (!ok) { DIAG_ERROR(906251, "The WiNRADiO G305e refused a frequency of %.0f Hz, so the tune fails.", fHz); err = "WiNRADiO G305e: the radio refused " + std::to_string((long long)fHz) + " Hz"; return false; }
            return true;
        }
        if (!live) {
            stream_ = 0;
            const int pick = winradio::pickRate(rates_, s.sampleRate > 0 ? s.sampleRate : 0);
            if (pick < 0) { err = std::string("WiNRADiO ") + famName(f) + ": no DDC type to use"; return false; }
            if (pick != type_) {
                const bool ok = thread_->call([=]() -> bool {
                    return f == Fam::G39 ? g39().SetDDC1(h, 0, (uint32_t)pick) != 0 : g69().SetDDC(h, id, (uint32_t)pick) != 0;
                });
                if (!ok) { DIAG_ERROR(512931, "The WiNRADiO %s refused DDC type %d, so the radio is not started.", famName(f), pick); err = std::string("WiNRADiO ") + famName(f) + ": the DDC type for " + std::to_string(rates_[(size_t)pick]) + " samples/s was refused"; return false; }
                type_ = pick;
            }
            rate_ = rates_[(size_t)type_];
            requested_ = s.sampleRate;
            checkRate(s.sampleRate, err);
        }
        uint64_t fe = 0;
        int32_t ddc = 0;
        winradio::splitFrequency(fHz, hfMax_, step_, fe, ddc);
        const double maxAtt = f == Fam::G39 ? 18.0 : 21.0;
        const uint32_t att = winradio::attenuatorDb(s.gainDb, maxAtt, f == Fam::G39 ? 6.0 : 3.0);   // gain at the top of the slider: no attenuation
        const bool setAtt = (int)att != att_, setPre = pre != pre_;
        const bool ok = thread_->call([=]() -> bool {
            bool r;
            if (f == Fam::G39) {
                r = g39().SetFrontEndFrequency(h, fe) != 0 && g39().SetDDC1Frequency(h, 0, ddc) != 0;
                if (setAtt) g39().SetAttenuator(h, att);
                if (setPre) g39().SetPreamplifier(h, pre);
            } else {
                r = g69().SetFrontEndFrequency(h, fe) != 0 && g69().SetDDCFrequency(h, id, ddc) != 0;
                if (setAtt) g69().SetAttenuator(h, att);
                if (setPre) g69().SetPreamplifier(h, pre);
            }
            return r;
        });
        if (!ok) { DIAG_ERROR(906259, "The WiNRADiO %s refused a centre frequency of %.0f Hz, so the tune fails.", famName(f), fHz); err = std::string("WiNRADiO ") + famName(f) + ": the radio refused " + std::to_string((long long)fHz) + " Hz"; return false; }
        att_ = (int)att; pre_ = pre;
        return true;
    }
    static void WR_CALL callback(uint32_t, const void* buf, uint32_t n, uint32_t bits, uintptr_t user) {
        auto* self = reinterpret_cast<WrSource*>(user);
        if (!self || !self->run_ || !n) return;
        if (!winradio::convertIq(buf, n, bits, self->conv_)) return;   // other widths are not documented
        self->push(self->conv_.data(), self->conv_.size());
    }

    Fam f_;
    std::string open_;
    uint64_t hfMax_;
    uint32_t step_;
    double maxHz_;
    int32_t h_ = -1;
    uint32_t ddcId_ = 0;
    std::unique_ptr<DevThread> thread_;
    std::mutex api_;
    std::vector<uint32_t> rates_;
    int type_ = -1, att_ = -1, pre_ = -1, agc_ = -1;
    double ifHz_ = 0, phase_ = 0;
    winradio::IfHist hist_{};
    std::atomic<int> stream_{0};   // 0 not yet, 1 running, 2 refused to start (read by waitForStreamStart)
    std::vector<cf32> conv_;
};

namespace {
void listDdcFamily(Fam f, std::vector<DeviceInfo>& out) {
    if (!famOk(f)) return;
    std::lock_guard<std::mutex> g(gMu);
    static std::vector<DeviceInfo> known[2];
    auto& kn = known[f == Fam::G39 ? 0 : 1];
    if (gOpen > 0 && !kn.empty()) { for (const auto& d : kn) out.push_back(d); return; }
    kn.clear();
    DevThread t;
    RadioFacts r = t.call([f]() -> RadioFacts { return firstRadio(f); });
    if (r.serial.empty()) return;
    t.call([&]() -> bool {
        const int32_t h = f == Fam::G39 ? g39().OpenDevice(r.open.c_str()) : g69().OpenDevice(r.open.c_str());
        if (h < 0) return false;
        if (f == Fam::G39) { r.rates = ddcRates(f, h, 0); g39().CloseDevice(h); }
        else {
            uint32_t id = 0;
            if (g69().CreateDDC1(h, &id)) { r.rates = ddcRates(f, h, id); if (g69().DeleteDDC) g69().DeleteDDC(h, id); }
            g69().CloseDevice(h);
        }
        return true;
    });
    DeviceInfo d;
    d.kind = DeviceInfo::Native;
    d.board = famBoard(f);
    d.serial = r.serial;
    d.nativeArgs = r.open + "|" + std::to_string(r.hfMax) + "|" + std::to_string(r.step) + "|" + std::to_string((long long)r.maxHz);
    d.name = std::string("WiNRADiO ") + famName(f) + " " + r.serial + " (experimental, untested)";
    double lo = 0, hi = 0;
    for (uint32_t rt : r.rates) {
        if (!rt) continue;
        lo = lo == 0 ? rt : std::min(lo, (double)rt);
        hi = std::max(hi, (double)rt);
        d.rateRanges.emplace_back((double)rt, (double)rt);
    }
    if (hi == 0) { lo = 48000; hi = 2e6; }
    d.minRateHz = lo; d.maxRateHz = hi;
    d.gainMinDb = 0; d.gainMaxDb = f == Fam::G39 ? 18 : 21;
    d.minFreqHz = r.minHz; d.maxFreqHz = r.maxHz;
    d.settings = wrSettings(f);
    kn.push_back(d);
    out.push_back(d);
}
} // namespace

void listWinradio(std::vector<DeviceInfo>& out) {
    listDdcFamily(Fam::G39, out);
    listDdcFamily(Fam::G69, out);
    if (!g305().ok) return;
    std::lock_guard<std::mutex> g(gMu);
    DevThread t;
    for (int i = 1; i <= 4; i++) {   // the radios by index (OpenRadioDevice 1..255); probed one by one, as the record layout of the radio list is not in the documents
        const bool present = t.call([i]() -> bool {
            const int32_t h = g305().OpenRadioDevice(i);
            if (h <= 0) return false;
            g305().CloseRadioDevice(h);
            return true;
        });
        if (!present) break;
        DeviceInfo d;
        d.kind = DeviceInfo::Native;
        d.board = "g305";
        d.serial = std::to_string(i);
        d.nativeArgs = std::to_string(i) + "|0|1|1800000000";
        d.name = "WiNRADiO G305e radio " + std::to_string(i) + " (experimental, untested)";
        d.minRateHz = d.maxRateHz = 48000; d.rateRanges.emplace_back(48000.0, 48000.0);
        d.gainMinDb = 0; d.gainMaxDb = 100;
        d.minFreqHz = 9e3; d.maxFreqHz = 1.8e9;
        d.settings = wrSettings(Fam::G305);
        out.push_back(d);
    }
}

std::unique_ptr<IqSource> makeWinradio(const DeviceInfo& d) {
    const Fam f = d.board == "g39ddc" ? Fam::G39 : d.board == "g69ddc" ? Fam::G69 : Fam::G305;
    // nativeArgs: open string | hf limit | step | max frequency
    std::vector<std::string> p;
    size_t at = 0;
    for (;;) { const size_t e = d.nativeArgs.find('|', at); p.push_back(d.nativeArgs.substr(at, e == std::string::npos ? e : e - at)); if (e == std::string::npos) break; at = e + 1; }
    while (p.size() < 4) p.push_back("0");
    return std::make_unique<WrSource>(f, p[0], (uint64_t)std::strtoull(p[1].c_str(), nullptr, 10), (uint32_t)std::strtoul(p[2].c_str(), nullptr, 10),
                                      (double)std::strtoll(p[3].c_str(), nullptr, 10));
}

} // namespace native
} // namespace dect2

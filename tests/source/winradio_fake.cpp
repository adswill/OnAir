// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// A fake WiNRADiO API for tests/source/test_winradio.cpp, built three times (WR_FAM = 39, 69 or 305): the functions source_winradio.cpp loads from
// G39DDCAPI.dll, G69DDCAPI.dll and WRG305API.DLL, with the signatures the driver declares. One radio (two for the G305 probe by index is not needed).
// The G39 and G69 play a tone in DDC1 callbacks (+rate/8 per sample, half scale, 16 or 32 bits); the G305 hands out a real tone one kHz above its
// second IF through CodecRead, paced at 48 kHz. fake_wr_num / fake_wr_set let the test look at the calls and steer the fake.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#define FAKE_EXPORT extern "C" __declspec(dllexport)
#define WR_CALL __stdcall
#else
#define FAKE_EXPORT extern "C" __attribute__((visibility("default")))
#define WR_CALL
#endif

#ifndef WR_FAM
#error "WR_FAM must be 39, 69 or 305"
#endif

namespace {
constexpr double kPi = 3.14159265358979323846;
std::mutex mu;
std::map<std::string, double> num;
double get(const std::string& k, double def = 0) { std::lock_guard<std::mutex> g(mu); auto it = num.find(k); return it == num.end() ? def : it->second; }
void put(const std::string& k, double v) { std::lock_guard<std::mutex> g(mu); num[k] = v; }
void bump(const std::string& k) { std::lock_guard<std::mutex> g(mu); num[k] += 1; }

typedef void(WR_CALL* Ddc1Cb)(uint32_t, const void*, uint32_t, uint32_t, uintptr_t);
#pragma pack(push, 1)
struct Callbacks { void* first; Ddc1Cb ddc1; void* rest[6]; };
struct DdcInfo { uint32_t SampleRate, Bandwidth, BitsPerSample; };
#pragma pack(pop)
const uint32_t kRates[] = {96000, 384000, 1536000, 6144000};
constexpr int kRecord = 333;

std::thread th;
std::atomic<bool> running{false};
Ddc1Cb cbFn = nullptr;
uintptr_t cbUser = 0;
double ddcRate = 0;

void stopThread() { running = false; if (th.joinable()) th.join(); }

[[maybe_unused]] void startThread(uint32_t type, uint32_t samples) {
    stopThread();
    ddcRate = kRates[type < 4 ? type : 0];
    const bool b32 = get("bits32") != 0;
    Ddc1Cb fn = cbFn; const uintptr_t user = cbUser;
    running = true;
    th = std::thread([=] {
        std::vector<int16_t> a16(2 * (size_t)samples);
        std::vector<int32_t> a32(2 * (size_t)samples);
        double ph = 0;
        while (running) {
            for (uint32_t i = 0; i < samples; i++) {
                const double c = std::cos(ph) * 0.5, s = std::sin(ph) * 0.5;
                ph += kPi / 4;
                if (ph > 2 * kPi) ph -= 2 * kPi;
                if (b32) { a32[2 * i] = (int32_t)std::lround(c * 2147483647.0); a32[2 * i + 1] = (int32_t)std::lround(s * 2147483647.0); }
                else { a16[2 * i] = (int16_t)std::lround(c * 32767.0); a16[2 * i + 1] = (int16_t)std::lround(s * 32767.0); }
            }
            if (fn) fn(0, b32 ? (const void*)a32.data() : (const void*)a16.data(), samples, b32 ? 32 : 16, user);
            bump("blocks");
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    });
}

[[maybe_unused]] void fillRecord(uint8_t* r) {
    std::memset(r, 0, kRecord);
    std::memcpy(r + 261, "WR012345", 9);
    auto u64 = [&](size_t o, uint64_t v) { std::memcpy(r + o, &v, 8); };
    auto u32 = [&](size_t o, uint32_t v) { std::memcpy(r + o, &v, 4); };
#if WR_FAM == 39
    u64(283, 9000); u64(291, 1000000000ull); u64(299, 60000000ull); u32(307, 250000);
#else
    u32(287, 50000000u); u64(291, 6000000000ull); u32(299, 1000000u);
#endif
}
}  // namespace

FAKE_EXPORT double fake_wr_num(const char* k) { return get(k); }
FAKE_EXPORT void fake_wr_set(const char* k, double v) { put(k, v); }

#if WR_FAM == 39 || WR_FAM == 69
FAKE_EXPORT int32_t WR_CALL OpenDevice(const char* serial) {
    bump("open");
    if (get("fail_open") || !serial || std::string(serial) != "WR012345") return -1;
    return 1;
}
FAKE_EXPORT int32_t WR_CALL CloseDevice(int32_t) { stopThread(); bump("close"); return 1; }
FAKE_EXPORT int32_t WR_CALL IsDeviceConnected(int32_t) { return 1; }
FAKE_EXPORT int32_t WR_CALL SetPower(int32_t, int32_t on) { put("power", on); return 1; }
FAKE_EXPORT int32_t WR_CALL SetFrontEndFrequency(int32_t, uint64_t f) { put("fe", (double)f); return 1; }
FAKE_EXPORT int32_t WR_CALL SetAttenuator(int32_t, uint32_t a) { put("att", a); return 1; }
FAKE_EXPORT int32_t WR_CALL SetPreamplifier(int32_t, int32_t p) { put("pre", p); return 1; }
FAKE_EXPORT int32_t WR_CALL SetCallbacks(int32_t, const Callbacks* c, uintptr_t user) { cbFn = c ? c->ddc1 : nullptr; cbUser = user; return 1; }
#endif

#if WR_FAM == 39
FAKE_EXPORT int32_t WR_CALL GetDeviceList(void* list, uint32_t bytes, uint32_t* count, uint32_t* item) {
    if (get("nodevice")) { *count = 0; *item = kRecord; return 1; }
    *count = 1; *item = kRecord;
    if (list && bytes >= (uint32_t)kRecord) fillRecord(static_cast<uint8_t*>(list));
    return 1;
}
FAKE_EXPORT int32_t WR_CALL GetDDCInfo(uint32_t i, DdcInfo* in) { if (i >= 4) return 0; *in = {kRates[i], kRates[i] * 4 / 5, 16}; return 1; }
FAKE_EXPORT int32_t WR_CALL GetDDC1Count(int32_t, uint32_t, uint32_t* n) { *n = 4; return 1; }
FAKE_EXPORT int32_t WR_CALL SetDDC1(int32_t, uint32_t, uint32_t type) { put("type", type); return 1; }
FAKE_EXPORT int32_t WR_CALL SetDDC1Frequency(int32_t, uint32_t, int32_t f) { put("ddc", f); return 1; }
FAKE_EXPORT int32_t WR_CALL StartDDC1(int32_t, uint32_t, uint32_t samples) { bump("start"); startThread((uint32_t)get("type"), samples); return 1; }
FAKE_EXPORT int32_t WR_CALL StopDDC1(int32_t, uint32_t) { stopThread(); bump("stop"); return 1; }
#elif WR_FAM == 69
FAKE_EXPORT int32_t WR_CALL GetDeviceList(void** list, uint32_t* count) {
    static uint8_t rec[kRecord];
    if (get("nodevice")) { *list = nullptr; *count = 0; return 1; }
    fillRecord(rec);
    *list = rec; *count = 1;
    return 1;
}
FAKE_EXPORT void WR_CALL FreeDeviceList(void*) {}
FAKE_EXPORT int32_t WR_CALL GetDDCInfo(int32_t, uint32_t i, DdcInfo* in) { if (i >= 4) return 0; *in = {kRates[i], kRates[i] * 4 / 5, 16}; return 1; }
FAKE_EXPORT int32_t WR_CALL CreateDDC1(int32_t, uint32_t* id) { *id = 7; bump("createddc"); return 1; }
FAKE_EXPORT int32_t WR_CALL DeleteDDC(int32_t, uint32_t) { bump("deleteddc"); return 1; }
FAKE_EXPORT int32_t WR_CALL GetDDCCount(int32_t, uint32_t, uint32_t* n) { *n = 4; return 1; }
FAKE_EXPORT int32_t WR_CALL SetDDC(int32_t, uint32_t id, uint32_t type) { put("type", type); put("ddcid", id); return 1; }
FAKE_EXPORT int32_t WR_CALL SetDDCFrequency(int32_t, uint32_t, int32_t f) { put("ddc", f); return 1; }
FAKE_EXPORT int32_t WR_CALL StartDDC(int32_t, uint32_t, uint32_t samples) { bump("start"); startThread((uint32_t)get("type"), samples); return 1; }
FAKE_EXPORT int32_t WR_CALL StopDDC(int32_t, uint32_t) { stopThread(); bump("stop"); return 1; }
#else
namespace {
double codecStart = 0, codecProduced = 0, codecPhase = 0;
}
FAKE_EXPORT int32_t WR_CALL OpenRadioDevice(int32_t i) { bump("open"); return (!get("fail_open") && i == 1) ? 100 + i : -1; }
FAKE_EXPORT int32_t WR_CALL CloseRadioDevice(int32_t) { bump("close"); return 1; }
FAKE_EXPORT int32_t WR_CALL IsDeviceConnected(int32_t) { return 1; }
FAKE_EXPORT int32_t WR_CALL SetPower(int32_t, int32_t on) { put("power", on); return 1; }
FAKE_EXPORT int32_t WR_CALL SetFrequency(int32_t, uint32_t f) { put("freq", f); return 1; }
FAKE_EXPORT int32_t WR_CALL GetIF2Frequency(int32_t) { return (int32_t)get("if2", 12000); }
FAKE_EXPORT int32_t WR_CALL SetAtten(int32_t, int32_t v) { put("atten", v); return 1; }
FAKE_EXPORT int32_t WR_CALL SetRFAmp(int32_t, int32_t v) { put("rfamp", v); return 1; }
FAKE_EXPORT int32_t WR_CALL SetAGC(int32_t, int32_t v) { put("agc", v); return 1; }
FAKE_EXPORT int32_t WR_CALL SetIFGain(int32_t, int32_t v) { put("ifgain", v); return 1; }
FAKE_EXPORT int32_t WR_CALL CodecStart(int32_t, void (WR_CALL*)(void*), void*) {
    bump("start");
    codecStart = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    codecProduced = 0; codecPhase = 0;
    return 1;
}
FAKE_EXPORT int32_t WR_CALL CodecStop(int32_t) { bump("stop"); return 1; }
FAKE_EXPORT size_t WR_CALL CodecRead(int32_t, void* buf, size_t bytes) {
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    const double due = (now - codecStart) * 48000.0 - codecProduced;
    size_t n = due > 0 ? (size_t)due : 0;
    n = std::min(n, bytes / 2);
    const double ifHz = get("if2", 12000);
    const double tone = ifHz >= 0 ? ifHz + 1000.0 : -ifHz - 1000.0;   // baseband +1 kHz after the driver's mix
    int16_t* p = static_cast<int16_t*>(buf);
    for (size_t i = 0; i < n; i++) {
        p[i] = (int16_t)std::lround(std::cos(codecPhase) * 0.25 * 32767.0);
        codecPhase += 2 * kPi * tone / 48000.0;
        if (codecPhase > 2 * kPi) codecPhase -= 2 * kPi;
    }
    codecProduced += (double)n;
    return n * 2;
}
#endif

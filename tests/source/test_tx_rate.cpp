// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Generic TX Fs control: automatic selection, manual validation, hardware readback,
// and a complete short session into an in-memory sink. No radio is opened.
#include "dect2/tx/tx.h"
#include "dect2/cquam/cquam_gen.h"
#include "dect2/cquam/cquam_rx.h"
#include "dect2/hfdig/hfdig_rx.h"
#include "dect2/hfdig/hfdig_sstv.h"
#include "dect2/hfdig/hfdig_tel.h"
#include "dect2/hfdig/hfdig_ftx.h"
#include "dect2/engine/mode_tuning.h"
#include <algorithm>
#include <complex>
#include <functional>
#include <string>
#include <vector>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <limits>
#include <memory>
#include <iostream>
#include <thread>
#include "dect2/ham/ham_sstv.h"
using namespace dect2;
static int failures = 0;
#define CHECK(c, message) do { if (!(c)) { std::cerr << "FAIL: " << message << '\n'; ++failures; } } while (0)
struct State {
    std::atomic<int> opens{0}, closes{0};
    std::atomic<uint64_t> samples{0};
    std::atomic<bool> opened{false};
    double requested = 0, actual = 0;
};
class MemorySink final : public TxSink {
    std::shared_ptr<State> s_;
    double actual_;
public:
    explicit MemorySink(std::shared_ptr<State> s, double actual = 0) : s_(std::move(s)), actual_(actual) {}
    bool open(const TxTune& t, std::string&) override {
        ++s_->opens; s_->requested = t.sampleRate;
        s_->actual = actual_ > 0 ? actual_ : t.sampleRate; s_->opened = true; return true;
    }
    bool write(const cf32*, size_t n, std::string&) override { s_->samples += n; return true; }
    void close() override { if (s_->opened.exchange(false)) ++s_->closes; }
    double sampleRate() const override { return s_->actual; }
    bool realtime() const override { return false; }
};
static TxRequest request(double rate);
// a sound card / IQ file / network sink: takes the signal as made, so a narrow mode needs only its own bandwidth as a rate
class BasebandSink final : public TxSink {
    std::shared_ptr<State> s_;
public:
    explicit BasebandSink(std::shared_ptr<State> s) : s_(std::move(s)) {}
    bool open(const TxTune& t, std::string&) override { ++s_->opens; s_->actual = t.sampleRate; s_->opened = true; return true; }
    bool write(const cf32*, size_t n, std::string&) override { s_->samples += n; return true; }
    void close() override { if (s_->opened.exchange(false)) ++s_->closes; }
    double sampleRate() const override { return s_->actual; }
    bool realtime() const override { return false; }
    bool basebandOnly() const override { return true; }
};
static void baseband(const char* id, double rate, bool expectOk) {
    auto s = std::make_shared<State>(); TxSession tx; std::string err;
    TxRequest r = request(rate); r.modeId = id; r.tune.centerHz = 999e3;
    const bool ok = tx.start(std::make_unique<BasebandSink>(s), r, {}, err);
    const bool minimum = err.find("needs at least") != std::string::npos;
    if (expectOk) CHECK(ok && !minimum, id << " at " << rate << " Hz to a baseband sink must start: " << err);
    else CHECK(!ok && minimum, id << " at " << rate << " Hz must still be refused with a minimum rate: " << err);
    tx.stop();
}
static TxRequest request(double rate) {
    TxRequest r; r.modeId = "dab"; r.tune.sampleRate = rate; r.tune.centerHz = 220e6;
    r.loop = false; r.onceSeconds = 0.1; return r;
}
static void rejected(TxRequest r, TxRateLimits lim, const char* text) {
    auto s = std::make_shared<State>(); TxSession tx; std::string err;
    CHECK(!tx.start(std::make_unique<MemorySink>(s), r, lim, err), "invalid TX Fs accepted");
    CHECK(err.find(text) != std::string::npos, "error '" << err << "' lacks '" << text << "'");
    CHECK(s->opens == 0 && s->samples == 0 && !tx.running(), "validation must precede hardware open and samples");
}
static void transmitted(double requested, double readback, double expectedRequest, double expectedRate) {
    auto s = std::make_shared<State>(); TxSession tx; std::string err;
    CHECK(tx.start(std::make_unique<MemorySink>(s, readback), request(requested), {2.1e6, 61.44e6}, err), "start: " << err);
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (tx.running() && std::chrono::steady_clock::now() < until) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    CHECK(!tx.running() && tx.stats().finished && !tx.stats().failed, "short TX session finishes");
    tx.stop();
    CHECK(s->requested == expectedRequest && tx.stats().rateHz == expectedRate, "requested " << s->requested << ", actual " << tx.stats().rateHz);
    CHECK(s->samples > 0 && s->closes == 1, "session sends samples and closes once");
}

// ---- the narrow modes a baseband sink now admits: does the generator really make a correct signal at 48 kHz? ----
static constexpr double kAudioRate = 48000;
static void fft(std::vector<std::complex<double>>& a) {
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; i++) { size_t bit = n >> 1; for (; j & bit; bit >>= 1) j ^= bit; j ^= bit; if (i < j) std::swap(a[i], a[j]); }
    for (size_t len = 2; len <= n; len <<= 1) {
        const double ang = -2 * M_PI / (double)len; const std::complex<double> wl(std::cos(ang), std::sin(ang));
        for (size_t i = 0; i < n; i += len) { std::complex<double> w(1, 0);
            for (size_t k = 0; k < len / 2; k++) { auto u = a[i + k], v = a[i + k + len / 2] * w; a[i + k] = u + v; a[i + k + len / 2] = u - v; w *= wl; } }
    }
}
static TxRequest narrowRequest(const TxModeSpec& m) {
    TxRequest r; r.modeId = m.id; r.loop = true; r.callsign = "K1ABC"; r.grid = "FN42"; r.text = "HELLO"; r.tune.sampleRate = kAudioRate; r.basebandSink = true;
    return r;
}
// every admitted mode: generator exists at 48 kHz, finite samples, where its power sits (the share within 10 % of the band edge is the aliasing warning)
static void admittedModes() {
    int admitted = 0;
    printf("TX modes admitted at 48 kHz (id, bandwidth kHz, tune offset kHz, radio min kHz, baseband min kHz, rms, edge power %%, centre kHz)\n");
    for (const auto& m : txModes()) {
        const TxRequest r = narrowRequest(m);
        const double radio = txMinRateHz(m, r, false), base = txMinRateHz(m, r, true);
        if (!(base <= kAudioRate && radio > kAudioRate)) continue;
        ++admitted;
        const ModeTuning* mt = modeTuning(m.stdMode);
        std::string err;
        auto g = makeTxGenerator(m, r, kAudioRate, err);
        if (!g) { printf("  %-12s NO GENERATOR at 48 kHz: %s\n", m.id, err.c_str()); CHECK(false, m.id << " is admitted at 48 kHz but has no generator: " << err); continue; }
        CHECK(std::fabs(g->sampleRate() - kAudioRate) < 1, m.id << " generator rate " << g->sampleRate());
        const size_t N = 4096, blocks = 24;
        std::vector<double> psd(N, 0.0); double pw = 0; bool bad = false;
        std::vector<cf32> buf(N); std::vector<std::complex<double>> a(N);
        for (size_t b = 0; b < blocks; b++) {
            g->generate(buf.data(), N);
            for (size_t i = 0; i < N; i++) {
                if (!std::isfinite(buf[i].real()) || !std::isfinite(buf[i].imag())) bad = true;
                const double w = 0.5 - 0.5 * std::cos(2 * M_PI * (double)i / (double)N);
                a[i] = std::complex<double>(buf[i].real() * w, buf[i].imag() * w); pw += std::norm(std::complex<double>(buf[i].real(), buf[i].imag()));
            }
            fft(a); for (size_t i = 0; i < N; i++) psd[i] += std::norm(a[i]);
        }
        double tot = 0, edge = 0, cen = 0;
        for (size_t i = 0; i < N; i++) { const double f = (i < N / 2 ? (double)i : (double)i - (double)N) * kAudioRate / (double)N; tot += psd[i]; cen += psd[i] * f; if (std::fabs(f) > 0.9 * kAudioRate / 2) edge += psd[i]; }
        const double rms = std::sqrt(pw / (double)(N * blocks));
        printf("  %-12s bw %7.2f off %7.2f radio %8.1f base %7.2f rms %.3f edge %5.2f%% centre %+8.2f\n", m.id, mt ? mt->bandwidthMhz * 1e3 : -1.0, txModeTuneOffsetHz(m) / 1e3,
               radio / 1e3, base / 1e3, rms, tot > 0 ? 100 * edge / tot : 0.0, tot > 0 ? cen / tot / 1e3 : 0.0);
        CHECK(!bad, m.id << " makes NaN or infinite samples at 48 kHz");
    }
    printf("  %d modes admitted\n", admitted);
    CHECK(admitted > 0, "no mode admitted at 48 kHz");
}
static std::unique_ptr<TxGenerator> narrowGen(const char* id, TxRequest r, std::string& err) {
    const TxModeSpec* m = txModeById(id);
    if (!m) { err = "no such mode"; return nullptr; }
    r.modeId = id; r.loop = false; r.basebandSink = true;
    return makeTxGenerator(*m, r, kAudioRate, err);
}
template <class Rx> static void feedSeconds(TxGenerator& g, Rx& rx, double secs) {
    std::vector<cf32> buf(4800);
    for (uint64_t n = 0, need = (uint64_t)(secs * kAudioRate); n < need;) { const size_t k = std::min(buf.size(), (size_t)(need - n)); g.generate(buf.data(), k); rx.feed(buf.data(), k); n += k; }
}

// The HF digital receiver runs from 250 ksps up (its front end), so what the generator made at 48 kHz reaches it as a sound card's samples
// would after the driver brings them to the receiver's rate: x6 to 288 kHz through a low-pass at 23.5 kHz.
template <class Rx> static void feedUpsampled(TxGenerator& g, Rx& rx, double secs) {
    constexpr int up = 6, taps = 193;
    std::vector<float> h(taps); const double fc = 23500.0 / (kAudioRate * up);
    for (int i = 0; i < taps; i++) { const double x = i - (taps - 1) / 2.0; const double sinc = x == 0 ? 2 * fc : std::sin(2 * M_PI * fc * x) / (M_PI * x);
        h[(size_t)i] = (float)(sinc * (0.54 - 0.46 * std::cos(2 * M_PI * i / (taps - 1))) * up); }
    std::vector<cf32> hist(taps, cf32(0.f, 0.f)), in(4800), out(4800 * up);
    for (uint64_t n = 0, need = (uint64_t)(secs * kAudioRate); n < need;) {
        const size_t k = std::min(in.size(), (size_t)(need - n)); g.generate(in.data(), k);
        for (size_t i = 0; i < k; i++) for (int p = 0; p < up; p++) {
            hist.erase(hist.begin()); hist.push_back(p == 0 ? in[i] : cf32(0.f, 0.f));
            cf32 acc(0.f, 0.f); for (int t = 0; t < taps; t++) acc += hist[(size_t)t] * h[(size_t)(taps - 1 - t)];
            out[i * up + (size_t)p] = acc; }
        rx.feed(out.data(), k * up); n += k;
    }
}
// the HF digital receiver fed with what the generator made at 48 kHz
static void hfdigRoundTrip(const char* id, TxRequest r, double secs, int decoders, const std::function<void(HfdigReceiver&)>& check) {
    std::string err; auto g = narrowGen(id, r, err);
    CHECK(g != nullptr, id << " generator at 48 kHz: " << err); if (!g) return;
    HfdigReceiver rx; rx.configure(kAudioRate * 6); rx.setSignalOffset(-hfdigTuning().tuneOffsetHz); rx.setSilent(true); rx.setDecoders(decoders);
    if (std::string(id) == "ft8") { rx.ftx().setEnabled(0, true); for (int k = 1; k < kFtxModes; k++) rx.ftx().setEnabled(k, false); rx.ftx().setStartTime(0); }
    rx.reset(); feedUpsampled(*g, rx, secs);
    if (std::string(id) == "ft8") rx.ftx().waitIdle();
    check(rx);
}
static void sstvAt48k() {
    int best = -1; double bestT = 1e9;
    for (int k = 0; k < sstvModeCount(); k++) { const SstvModeInfo& mi = sstvModeInfo(k); if (std::string(mi.name).find("B&W") != std::string::npos) continue;
        const double t = mi.lineMs * (mi.width > 320 && mi.height > 300 ? mi.height / 2 : mi.height); if (t < bestT) { bestT = t; best = k; } }
    const SstvModeInfo& mi = sstvModeInfo(best);
    TxRequest r; r.callsign = "K1ABC"; r.variant = best;
    hfdigRoundTrip("sstv", r, bestT / 1000.0 + 8, 2, [&](HfdigReceiver& rx) {
        HfdigTelemetry tel; rx.telemetry(tel, 0);
        // The generator repeats the picture, so by the end of the feed the receiver is some lines into the next copy (telemetry's current image):
        // the picture to judge is the newest finished one in the history.
        const auto im = tel.sstv.history.empty() ? tel.sstv.image : tel.sstv.history.front();
        CHECK(im && im->complete && tel.sstv.picturesDone >= 1, "SSTV " << mi.name << " at 48 kHz: no complete picture (lines " << tel.sstv.lines << ")");
        if (!im) return;
        std::vector<uint8_t> ref; sstvTestPicture(mi.width, mi.height, ref); sstvStampText(mi.width, mi.height, ref, "K1ABC");
        double e = 255; if (im->rgb.size() == ref.size()) { e = 0; for (size_t i = 0; i < ref.size(); i++) e += std::abs((int)im->rgb[i] - (int)ref[i]); e /= (double)ref.size(); }
        printf("SSTV %s at 48 kHz: VIS %d, mean error %.2f\n", mi.name, tel.sstv.visCode, e);
        CHECK(tel.sstv.visCode == mi.vis, "SSTV VIS " << tel.sstv.visCode << " sent " << mi.vis);
        CHECK(e < 12, "SSTV mean error " << e << " at 48 kHz");
    });
}
// SSTV with "loop" off sends one picture (lead, VIS, image, tail) and finishes by itself; with loop on it comes round again.
static void sstvOnePass() {
    int best = -1; double bestT = 1e9;
    for (int k = 0; k < sstvModeCount(); k++) { const SstvModeInfo& mi = sstvModeInfo(k); if (std::string(mi.name).find("B&W") != std::string::npos) continue;
        const double t = mi.lineMs * (mi.width > 320 && mi.height > 300 ? mi.height / 2 : mi.height); if (t < bestT) { bestT = t; best = k; } }
    const double pic = ham::sstvSeconds(best) + 0.4 + 1.5;   // VIS and image, plus the lead and the tail
    TxRequest r; r.callsign = "K1ABC"; r.variant = best;
    std::string err;
    auto once = narrowGen("sstv", r, err);   // loop off
    CHECK(once != nullptr, "sstv one-pass generator: " << err); if (!once) return;
    std::vector<cf32> buf(4800); uint64_t n = 0;
    const uint64_t cap = (uint64_t)(3 * pic * kAudioRate);
    while (!once->finished() && n < cap) { once->generate(buf.data(), buf.size()); n += buf.size(); }
    const double sec = (double)n / kAudioRate;
    printf("SSTV %s one pass: finished after %.1f s (picture %.1f s)\n", sstvModeInfo(best).name, sec, pic);
    CHECK(once->finished(), "SSTV with loop off never finished: the picture repeats");
    CHECK(sec >= pic - 0.5 && sec <= pic * 1.1, "SSTV one pass lasted " << sec << " s, a picture with its tail is " << pic << " s");
    TxRequest rl = r; rl.loop = true; rl.modeId = "sstv"; rl.basebandSink = true;   // narrowGen clears loop: build this one directly
    auto again = makeTxGenerator(*txModeById("sstv"), rl, kAudioRate, err);
    CHECK(again != nullptr, "sstv looping generator: " << err); if (!again) return;
    for (uint64_t k = 0, need = (uint64_t)(2.2 * pic * kAudioRate); k < need; k += buf.size()) again->generate(buf.data(), buf.size());
    CHECK(!again->finished(), "SSTV with loop on must keep repeating the picture");
}
static double tone(const std::vector<float>& a, double hz) {
    double re = 0, im = 0; for (size_t i = 0; i < a.size(); i++) { const double ph = 2 * M_PI * hz * (double)i / kCquamAudioRate; re += a[i] * std::cos(ph); im += a[i] * std::sin(ph); }
    return a.empty() ? 0 : 2 * std::sqrt(re * re + im * im) / (double)a.size();
}
static void cquamAt48k() {
    std::string err; auto g = narrowGen("cquam", TxRequest{}, err);   // the default test signal: left 440 Hz, right 660 Hz
    CHECK(g != nullptr, "cquam generator at 48 kHz: " << err); if (!g) return;
    CquamReceiver rx; rx.configure(kAudioRate); rx.setSignalOffset(-cquamTuning().tuneOffsetHz); rx.setSilent(true);
    std::vector<float> l, rr; const size_t keep = (size_t)(4 * kCquamAudioRate);
    rx.setAudioTap([&](const float* a, const float* b, size_t n) { l.insert(l.end(), a, a + n); rr.insert(rr.end(), b, b + n);
        if (l.size() > keep) { l.erase(l.begin(), l.end() - keep); rr.erase(rr.begin(), rr.end() - keep); } });
    feedSeconds(*g, rx, 8);
    const double l440 = tone(l, 440), l660 = tone(l, 660), r440 = tone(rr, 440), r660 = tone(rr, 660);
    printf("C-QUAM at 48 kHz: L 440 %.3f 660 %.3f  R 440 %.3f 660 %.3f\n", l440, l660, r440, r660);
    CHECK(l440 > 0.2 && r660 > 0.2, "C-QUAM levels " << l440 << " / " << r660);
    CHECK(20 * std::log10((l440 + 1e-9) / (l660 + 1e-9)) > 20 && 20 * std::log10((r660 + 1e-9) / (r440 + 1e-9)) > 20, "C-QUAM L and R tones do not separate at 48 kHz");
}
static void ftxAt48k() {
    TxRequest r; r.callsign = "K1ABC"; r.grid = "FN42"; r.kind = 0; r.toneHz = 1500;
    hfdigRoundTrip("ft8", r, 16, 8, [&](HfdigReceiver& rx) {
        HfdigFtxTelemetry ft; rx.ftx().telemetry(ft); bool found = false;
        for (const auto& d : ft.decodes) if (d.msg.find("K1ABC") != std::string::npos && d.msg.find("FN42") != std::string::npos) found = true;
        printf("FT8 at 48 kHz: %s\n", found ? "decoded" : "not decoded");
        CHECK(found, "FT8 callsign and grid not decoded at 48 kHz");
    });
}
static void rttyAt48k() {
    TxRequest r; r.text = "HELLO TX"; r.baudIdx = 0; r.shiftIdx = 0;
    hfdigRoundTrip("rtty", r, 8, 1, [&](HfdigReceiver& rx) {
        HfdigTelemetry tel; rx.telemetry(tel, 0);
        printf("RTTY at 48 kHz: '%s'\n", tel.rtty.text.c_str());
        CHECK(tel.rtty.text.find("HELLO") != std::string::npos, "RTTY text not decoded at 48 kHz");
    });
}
int main() {
    const auto* dab = txModeById("dab");
    if (!dab) return 2;
    CHECK(txRequestRate(*dab, request(0), {2.1e6, 61.44e6}) == 2.1e6, "automatic rate respects radio minimum");
    CHECK(txRequestRate(*dab, request(4e6), {2.1e6, 3e6}) == 4e6, "manual request is never silently clamped");
    rejected(request(-1), {}, "finite positive");
    rejected(request(std::numeric_limits<double>::quiet_NaN()), {}, "finite positive");
    rejected(request(std::numeric_limits<double>::infinity()), {}, "finite positive");
    rejected(request(2e6), {2.1e6, 61.44e6}, "outside the radio's range");
    rejected(request(8e6), {2.1e6, 4e6}, "outside the radio's range");
    rejected(request(1.9e6), {}, "needs at least");
    TxRequest tv = request(4e6); tv.modeId = "dvbt2"; tv.bandwidthMhz = 8;
    rejected(tv, {}, "needs at least");
    TxRequest isdb = request(6e6); isdb.modeId = "isdbt"; isdb.synth.isdbtBwMhz = 8;
    rejected(isdb, {}, "needs at least");
    transmitted(0, 0, 2.1e6, 2.1e6);
    transmitted(4e6, 0, 4e6, 4e6);
    transmitted(0, 4e6, 2.1e6, 4e6); // automatic may adopt a running RX clock
    transmitted(4e6, 4e6 + 10, 4e6, 4e6 + 10); // normal hardware rounding
    {
        auto s = std::make_shared<State>(); TxSession tx; std::string err;
        CHECK(!tx.start(std::make_unique<MemorySink>(s, 8e6), request(4e6), {2.1e6, 61.44e6}, err), "manual rate may not silently adopt a different clock");
        CHECK(err.find("not the requested TX rate") != std::string::npos && s->closes == 1 && s->samples == 0,
              "different readback closes without sending: " << err);
    }
    sstvOnePass();
    baseband("sstv", 48000, true);
    baseband("cquam", 48000, true);
    baseband("atsc", 48000, false);
    baseband("dvbs", 48000, false);
    for (const char* id : {"dmr", "marine", "packet", "winlinkpkt", "cubesat", "tetrapol"}) baseband(id, 48000, false);   // their generators refuse 48 kHz
    {   // the same narrow mode into a radio sink keeps the radio's rule
        auto s = std::make_shared<State>(); TxSession tx; std::string err;
        TxRequest r = request(48000); r.modeId = "sstv";
        CHECK(!tx.start(std::make_unique<MemorySink>(s), r, {}, err) && err.find("needs at least") != std::string::npos, "sstv at 48 kHz into a radio is still refused: " << err);
    }
    admittedModes();
    sstvAt48k();
    cquamAt48k();
    ftxAt48k();
    rttyAt48k();
    printf("TX rate: %s (%d failures)\n", failures ? "FAILED" : "passed", failures);
    return failures ? 1 : 0;
}

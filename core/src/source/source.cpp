// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include <functional>
#include "dect2/common/diag.h"
#include "dect2/common/thread_name.h"
#include "dect2/dsp/sample_convert.h"
#include "dect2/engine/mode_synth.h"
#include "dect2/common/stable_random.h"
#include "dect2/source/hamlib_rig.h"
#include "dect2/source/source.h"
#include "native_common.h"
#include "fd_path.h"
#ifndef _WIN32
#include <unistd.h>
#endif
#include "dect2/net/netradio.h"
#include "dect2/source/synth_group.h"
#include "dect2/source/synth_media.h"
#include "dect2/dsp/gen_util.h"
#include "dect2/tv/demo_ts.h"
#include "dect2/dvbt/dvbt_gen.h"
#include "dect2/atsc/atsc_gen.h"
#include "dect2/specan/specan_dsp.h"

#include <libhackrf/hackrf.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cerrno>
#include <cstring>
#ifdef _WIN32
#include <windows.h>
#endif
#include <mutex>
#include <random>
#include <thread>
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace dect2 {

// hackrf_usb.cpp
std::unique_ptr<IqSource> makeUsbHackrfSource(const std::string& serial);
#ifdef __EMSCRIPTEN__
std::unique_ptr<IqSource> webUsbWorkerSource(std::unique_ptr<IqSource> inner);   // hackrf_usb.cpp: USB work off the page's main thread
std::unique_ptr<TxSink> webUsbWorkerTxSink(std::unique_ptr<TxSink> inner);
#endif
std::vector<DeviceInfo> listUsbHackrfDevices(std::string& err);
uint32_t hackrfAutoFilterHz(double sampleRate, double channelMhz);
void hackrfBoardRange(int id, double& lo, double& hi);

using Clock = std::chrono::steady_clock;

// ---------------------------------------------------------------- the radios' own settings (source.h)

RadioSetting ppmSetting(double step) {
    RadioSetting r;
    r.type = RadioSetting::Number;
    r.key = "ppm";
    r.label = "Frequency correction";
    r.help = "The radio's clock error in ppm (parts per million): positive when its clock runs fast, so that every signal shows up a little below\n"
             "its real frequency. A dongle without a TCXO is often 20-100 ppm off, a HackRF One up to 20 ppm, a radio with a TCXO about 1 ppm.\n"
             "Find it with a signal of known frequency (a broadcast carrier, a time signal, a GSM/LTE base station). 0 = no correction.";
    r.minV = -200; r.maxV = 200; r.step = step > 0 ? step : 0.1; r.unit = "ppm";
    r.def = "0";
    return r;
}

RadioSetting boolSetting(const std::string& key, const std::string& label, const std::string& help, bool def, bool restart) {
    RadioSetting r;
    r.type = RadioSetting::Bool;
    r.key = key; r.label = label; r.help = help;
    r.def = def ? "1" : "0";
    r.restart = restart;
    return r;
}

RadioSetting choiceSetting(const std::string& key, const std::string& label, const std::string& help, std::vector<std::string> values,
                           std::vector<std::string> names, const std::string& def, bool restart) {
    RadioSetting r;
    r.type = RadioSetting::Choice;
    r.key = key; r.label = label; r.help = help;
    r.values = std::move(values); r.names = std::move(names);
    if (r.names.size() != r.values.size()) r.names = r.values;
    r.def = def;
    r.restart = restart;
    return r;
}

// ---------------------------------------------------------------- HackRF

namespace {

std::mutex g_hackrfInitMutex;
int g_hackrfRefs = 0;

bool hackrfAcquire(std::string& err) {
    std::lock_guard<std::mutex> lk(g_hackrfInitMutex);
    if (g_hackrfRefs == 0) {
        int r = hackrf_init();
        if (r != HACKRF_SUCCESS) {
             DIAG_ERROR(360672, "Starting libhackrf failed (%s), so no HackRF can be opened.", hackrf_error_name((hackrf_error)r));
             err = std::string("hackrf_init: ") + hackrf_error_name((hackrf_error)r);
            return false;
        }
    }
    g_hackrfRefs++;
    return true;
}

void hackrfRelease() {
    std::lock_guard<std::mutex> lk(g_hackrfInitMutex);
    if (--g_hackrfRefs == 0) hackrf_exit();
}

class HackrfSource : public IqSource {
public:
    explicit HackrfSource(std::string serial) : serial_(std::move(serial)) {}
    ~HackrfSource() override { stop(); }

    bool start(const TuneSettings& s, IqRing& ring, std::string& err) override {
        if (!hackrfAcquire(err)) return false;
        ring_ = &ring;
        int r = serial_.empty() ? hackrf_open(&dev_) : hackrf_open_by_serial(serial_.c_str(), &dev_);
        if (r != HACKRF_SUCCESS) {
             DIAG_ERROR(477403, "Opening the HackRF through libhackrf failed (%s), so the radio stays closed.", hackrf_error_name((hackrf_error)r));
             err = std::string("open: ") + hackrf_error_name((hackrf_error)r);
            hackrfRelease();
            return false;
        }
        bias_ = false;
        {   // only the One (board id 2, or 4 from hardware r9 on) and the Pro (5) have antenna power
            uint8_t id = 0xFF;
            hasBias_ = hackrf_board_id_read(dev_, &id) == HACKRF_SUCCESS && (id == 2 || id == 4 || id == 5);
        }
        if (!apply(s, err)) {
            hackrf_close(dev_);
            dev_ = nullptr;
            hackrfRelease();
            return false;
        }
        rate_ = s.sampleRate;
        sweep_ = false;
        const std::string sw = radioOption(s, "specan_sweep");
        if (!sw.empty()) {   // the spectrum analyser: libhackrf's sweep, as hackrf_sweep runs it (20 MHz steps, interleaved, LO 7.5 MHz over the tag)
            double lo = 1, hi = 6000;
            sscanf(sw.c_str(), "%lf:%lf", &lo, &hi);
            uint16_t f[2];
            f[0] = (uint16_t)std::max(0.0, std::floor(lo));
            const double span = std::max(20.0, std::ceil((hi - f[0]) / 20.0) * 20.0);
            f[1] = (uint16_t)std::min(7250.0, f[0] + span);
            r = hackrf_init_sweep(dev_, f, 1, BYTES_PER_BLOCK * 16, 20000000, 7500000, INTERLEAVED);
            if (r == HACKRF_SUCCESS) {
                SaSweepTap::get().setActive(true, s.sampleRate, 7.5e6);
                sweep_ = true;
                r = hackrf_start_rx_sweep(dev_, &HackrfSource::sweepCb, this);
                if (r != HACKRF_SUCCESS) { SaSweepTap::get().setActive(false); sweep_ = false; }
            }
        } else
        r = hackrf_start_rx(dev_, &HackrfSource::rxCb, this);
        if (r != HACKRF_SUCCESS) {
             DIAG_ERROR(745331, "Starting the HackRF receive stream through libhackrf failed (%s), so the radio is closed again.", hackrf_error_name((hackrf_error)r));
             err = std::string("start_rx: ") + hackrf_error_name((hackrf_error)r);
            if (bias_) hackrf_set_antenna_enable(dev_, 0);   // apply() may have switched the antenna power on
            bias_ = false;
            hackrf_close(dev_);
            dev_ = nullptr;
            hackrfRelease();
            return false;
        }
        return true;
    }

    void stop() override {
        if (!dev_) return;
        hackrf_stop_rx(dev_);
        if (sweep_) { SaSweepTap::get().setActive(false); sweep_ = false; }
        if (bias_) hackrf_set_antenna_enable(dev_, 0);   // antenna power never stays on
        bias_ = false;
        hackrf_close(dev_);
        dev_ = nullptr;
        hackrfRelease();
    }

    bool retune(const TuneSettings& s, std::string& err) override { return dev_ ? apply(s, err, true) : false; }
    double sampleRate() const override { return rate_; }
    bool realtimeHardware() const override { return true; }

private:
    double lastLoHz_ = -1;
    bool apply(const TuneSettings& s, std::string& err, bool live = false) {
        auto chk = [&](int r, const char* what) {
            if (r == HACKRF_SUCCESS) return true;
             DIAG_ERROR(945252, "The HackRF refused a setting for %s through libhackrf (%s), so the setting is not applied.", what, hackrf_error_name((hackrf_error)r));
             err = std::string(what) + ": " + hackrf_error_name((hackrf_error)r);
            return false;
        };
        if (!live || s.sampleRate != rate_) {
            if (!chk(hackrf_set_sample_rate(dev_, s.sampleRate), "set_sample_rate")) return false;
            rate_ = s.sampleRate;
        }
        uint32_t bw = hackrfFilterFor(s);   // as hackrf_usb.cpp
        if (!chk(hackrf_set_baseband_filter_bandwidth(dev_, bw), "set_baseband_filter")) return false;
        // the HackRF's library has no frequency correction: the clock error is taken out of the frequency asked for
        // a gain-only retune leaves the PLLs alone: re-setting the same frequency makes the HackRF's LO relock and breaks the decoder's lock on every gain step
        const double loHz = std::max(ppmCorrectedHz(s.centerHz, radioPpm(s)), 0.0);
        if (!sweep_ && (!live || loHz != lastLoHz_)) { if (!chk(hackrf_set_freq(dev_, (uint64_t)loHz), "set_freq")) return false; lastLoHz_ = loHz; }
        if (!chk(hackrf_set_lna_gain(dev_, (uint32_t)s.lnaDb), "set_lna_gain")) return false;
        if (!chk(hackrf_set_vga_gain(dev_, (uint32_t)s.vgaDb), "set_vga_gain")) return false;
        if (!chk(hackrf_set_amp_enable(dev_, s.ampOn ? 1 : 0), "set_amp_enable")) return false;
        if (hasBias_ && (!live || s.biasTee != bias_)) {
            if (!chk(hackrf_set_antenna_enable(dev_, s.biasTee ? 1 : 0), "set_antenna_enable")) return false;
            bias_ = s.biasTee;
        }
        return true;
    }

    static int rxCb(hackrf_transfer* t) {
        auto* self = static_cast<HackrfSource*>(t->rx_ctx);
        const int8_t* p = reinterpret_cast<const int8_t*>(t->buffer);
        size_t n = (size_t)t->valid_length / 2;
        constexpr size_t kChunk = 4096;
        cf32 tmp[kChunk];
        size_t i = 0;
        while (i < n) {
            size_t m = std::min(kChunk, n - i);
            for (size_t k = 0; k < m; k++) tmp[k] = cf32(p[2 * (i + k)] * (1.0f / 128), p[2 * (i + k) + 1] * (1.0f / 128));
            self->ring_->write(tmp, m);
            i += m;
        }
        return 0;
    }

    // sweep mode: blocks of 16384 bytes, each 0x7F 0x7F, the tuning as a little-endian uint64 (Hz), then samples; the samples after
    // the first 16 bytes go to the analyser (tagged) and to the ring (level, recording)
    static int sweepCb(hackrf_transfer* t) {
        auto* self = static_cast<HackrfSource*>(t->rx_ctx);
        const uint8_t* buf = t->buffer;
        constexpr size_t kSkip = 16, kN = (BYTES_PER_BLOCK - kSkip) / 2;
        cf32 tmp[kN];
        for (int off = 0; off + BYTES_PER_BLOCK <= t->valid_length; off += BYTES_PER_BLOCK) {
            const uint8_t* b = buf + off;
            if (b[0] != 0x7F || b[1] != 0x7F) continue;
            uint64_t f = 0;
            for (int i = 0; i < 8; i++) f |= (uint64_t)b[2 + i] << (8 * i);
            const int8_t* p = reinterpret_cast<const int8_t*>(b + kSkip);
            for (size_t k = 0; k < kN; k++) tmp[k] = cf32(p[2 * k] * (1.0f / 128), p[2 * k + 1] * (1.0f / 128));
            SaSweepTap::get().post((double)f, tmp, kN);
            self->ring_->write(tmp, kN);
        }
        return 0;
    }

    bool sweep_ = false;
    std::string serial_;
    hackrf_device* dev_ = nullptr;
    IqRing* ring_ = nullptr;
    double rate_ = 0;
    bool hasBias_ = false, bias_ = false;
};

// Our own USB driver first (hackrf_usb.cpp); libhackrf when it cannot open the radio (or always, with DECT2_LIBHACKRF=1 in the environment).
class HackrfAuto : public IqSource {
public:
    explicit HackrfAuto(std::string serial) : serial_(std::move(serial)) {}
    ~HackrfAuto() override { stop(); }
    bool start(const TuneSettings& s, IqRing& ring, std::string& err) override {
        stop();
        std::string ownErr;
        if (!getenv("DECT2_LIBHACKRF") && radioOption(s, "specan_sweep").empty()) {   // the sweep needs libhackrf
            auto u = makeUsbHackrfSource(serial_);
            if (u->start(s, ring, ownErr)) { impl_ = std::move(u); if (getenv("DECT2_DEBUG")) fprintf(stderr, "HackRF: own USB driver\n"); return true; }
            if (getenv("DECT2_DEBUG")) fprintf(stderr, "HackRF: own USB driver failed (%s), trying libhackrf\n", ownErr.c_str());
        }
        auto l = std::make_unique<HackrfSource>(serial_);
        std::string libErr;
        if (l->start(s, ring, libErr)) { impl_ = std::move(l); if (getenv("DECT2_DEBUG")) fprintf(stderr, "HackRF: libhackrf\n"); return true; }
        err = ownErr.empty() ? libErr : ownErr;   // the message of the driver that was tried first
        return false;
    }
    void stop() override { if (impl_) { impl_->stop(); impl_.reset(); } }
    bool retune(const TuneSettings& s, std::string& err) override { return impl_ ? impl_->retune(s, err) : false; }
    double sampleRate() const override { return impl_ ? impl_->sampleRate() : 0; }
    bool realtimeHardware() const override { return true; }
    std::string statusNote() const override { return impl_ ? impl_->statusNote() : std::string(); }
private:
    std::string serial_;
    std::unique_ptr<IqSource> impl_;
};

// ---------------------------------------------------------------- paced thread base

class PacedSource : public IqSource {
public:
    ~PacedSource() override { stop(); }
    bool start(const TuneSettings& s, IqRing& ring, std::string& err) override {
        ring_ = &ring;
        rate_ = effectiveRate(s);
        if (!prepare(s, err)) return false;
        run_ = true;
        th_ = dect2::namedThread("onair-src", [this] { loop(); });
        return true;
    }
    void stop() override {
        run_ = false;
        if (th_.joinable()) th_.join();
    }
    bool retune(const TuneSettings&, std::string&) override { return true; }
    double sampleRate() const override { return rate_; }

protected:
    virtual double effectiveRate(const TuneSettings& s) { return s.sampleRate; }
    virtual bool prepare(const TuneSettings&, std::string&) { return true; }
    virtual size_t produce(cf32* dst, size_t maxN) = 0; // return samples produced; 0 = end of data
    virtual double pace() { return 1.0; }               // speed relative to the nominal sample rate

    void loop() {
        std::vector<cf32> buf(1 << 15);
        auto t0 = Clock::now();
        uint64_t sent = 0;
        while (run_) {
            size_t n = produce(buf.data(), buf.size());
            if (n == 0) break;
            // Recordings and the synthetic signal are not live: when the receiver cannot keep up (a slow computer) the source waits for it
            // instead of throwing samples away, so playback just runs slower than real time. (Live radios have to drop.)
            while (run_ && ring_->capacity() - ring_->available() < n) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            if (!run_) break;
            ring_->write(buf.data(), n);
            sent += n;
            if (getenv("DECT2_NOPACE")) {   // benchmarks: play as fast as the receiver takes the samples, never overrun the ring
                while (run_ && ring_->available() > (1u << 21)) std::this_thread::sleep_for(std::chrono::milliseconds(1));
                continue;
            }
            auto due = t0 + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(sent / (rate_ * pace())));
            std::this_thread::sleep_until(due);
        }
    }

    IqRing* ring_ = nullptr;
    double rate_ = 0;
    std::atomic<bool> run_{false};
    std::thread th_;
};

// ---------------------------------------------------------------- file

class FileSource : public PacedSource {
public:
    FileSource(std::string path, FileFormat fmt, double rate, bool loop, uint64_t off, uint64_t end, bool be)
        : path_(std::move(path)), fmt_(fmt), fileRate_(rate), loop_(loop), off_(off), end_(end), be_(be) {}
    ~FileSource() override { stop(); if (f_) fclose(f_); }

protected:
    double effectiveRate(const TuneSettings&) override { return fileRate_; }
    bool prepare(const TuneSettings&, std::string& err) override {
#ifdef _WIN32
        {   // the path is UTF-8 (file dialog): fopen would read it in the ANSI code page and fail on names outside it
            const int n = MultiByteToWideChar(CP_UTF8, 0, path_.c_str(), -1, nullptr, 0);
            std::wstring w(n > 0 ? (size_t)n : 1, L'\0');
            if (n > 0) MultiByteToWideChar(CP_UTF8, 0, path_.c_str(), -1, &w[0], n);
            f_ = n > 0 ? _wfopen(w.c_str(), L"rb") : nullptr;
        }
#else
        const int fdNum = parseFdPath(path_);
        if (fdNum >= 0) {   // a descriptor the host already opened: use a copy of it, never reopen the path (permission denied on Android, #546)
            const int d = dup(fdNum);
            if (d >= 0) { f_ = fdopen(d, "rb"); if (!f_) close(d); else fseek(f_, 0, SEEK_SET); }
        }
        if (!f_) f_ = fopen(path_.c_str(), "rb");
#endif
        if (!f_) { DIAG_ERROR(759483, "The IQ file %s could not be opened (%s), so the file source stays closed.", path_.c_str(), strerror(errno)); err = "cannot open " + path_ + ": " + strerror(errno); return false; }
        if (off_ && fseek(f_, (long)off_, SEEK_SET) != 0) { DIAG_ERROR(859954, "The IQ file %s could not be positioned at its start offset, so the file source stays closed.", path_.c_str()); err = "cannot seek in " + path_; return false; }
        pos_ = off_;
        return true;
    }
    size_t produce(cf32* dst, size_t maxN) override {
        const size_t bps = fmt_ == FileFormat::CF32 ? 8 : (fmt_ == FileFormat::CI16 || fmt_ == FileFormat::CU16) ? 4 : 2;
        raw_.resize(maxN * bps);
        auto rd = [&]() -> size_t {
            size_t want = maxN;
            if (end_) want = (size_t)std::min<uint64_t>(want, pos_ < end_ ? (end_ - pos_) / bps : 0);
            const size_t g = want ? fread(raw_.data(), bps, want, f_) : 0;
            pos_ += (uint64_t)g * bps;
            return g;
        };
        size_t got = rd();
        if (got == 0 && loop_) { fseek(f_, (long)off_, SEEK_SET); pos_ = off_; got = rd(); }
        // one loop per format (the format switch per sample kept the loops from vectorising); the same arithmetic as before: x / 128 and
        // x / 32768 are exact as multiplications, the cu8 / cu16 divisions are kept as divisions
        const uint8_t* r = raw_.data();
        switch (fmt_) {
        case FileFormat::CS8: convertCs8(reinterpret_cast<const int8_t*>(r), got, dst); break;
        case FileFormat::CU8: convertCu8(r, got, dst, 127.5f, 127.5f); break;
        case FileFormat::CF32:
            if (!be_) { memcpy(dst, r, got * 8); break; }
            for (size_t i = 0; i < got; i++) {
                uint32_t u[2]; memcpy(u, &r[8 * i], 8);
                for (auto& x : u) x = ((x >> 24) | ((x >> 8) & 0xFF00u) | ((x << 8) & 0xFF0000u) | (x << 24));
                float v[2]; memcpy(v, u, 8); dst[i] = cf32(v[0], v[1]);
            }
            break;
        case FileFormat::CI16: case FileFormat::CU16:
            if (fmt_ == FileFormat::CI16 && !be_) {
                std::vector<int16_t>& s = s16_;
                s.resize(got * 2);
                memcpy(s.data(), r, got * 4);
                convertCs16(s.data(), got, dst, 1.0f / 32768);
                break;
            }
            for (size_t i = 0; i < got; i++) {
                uint16_t u[2]; memcpy(u, &r[4 * i], 4);
                if (be_) for (auto& x : u) x = (uint16_t)((x >> 8) | (x << 8));
                if (fmt_ == FileFormat::CI16) dst[i] = cf32((int16_t)u[0] / 32768.0f, (int16_t)u[1] / 32768.0f);
                else dst[i] = cf32((u[0] - 32767.5f) / 32767.5f, (u[1] - 32767.5f) / 32767.5f);
            }
            break;
        }
        return got;
    }

private:
    std::string path_;
    FileFormat fmt_;
    double fileRate_;
    bool loop_;
    uint64_t off_ = 0, end_ = 0, pos_ = 0;
    bool be_ = false;
    FILE* f_ = nullptr;
    std::vector<uint8_t> raw_;
    std::vector<int16_t> s16_;   // ci16 samples, aligned for the conversion
};

// ---------------------------------------------------------------- synthetic DVB-T2-like signal (and the test signals of the other modes, see mode_synth.h)

class SyntheticSource : public PacedSource {
public:
    ~SyntheticSource() override { stop(); }

    bool retune(const TuneSettings& s, std::string&) override {
        std::lock_guard<std::mutex> lk(mu_);
        cfg_ = s.synth;
        gainDb_ = s.lnaDb + s.vgaDb + (s.ampOn ? 14 : 0);
        regen_ = true;
        return true;
    }

protected:
    double pace() override { std::lock_guard<std::mutex> lk(mu_); return cfg_.pace > 0.01 ? cfg_.pace : 1.0; }
    double effectiveRate(const TuneSettings& s) override { if (s.synth.mode >= 4) return s.sampleRate > 0 ? s.sampleRate : 2e6; return s.synth.atsc ? (s.sampleRate > 0 && s.sampleRate < 12e6 ? s.sampleRate : 8e6) : nativeRateHz(s.signalBwMhz()); }   // (the test signal of DVB-T2 / DVB-T is made at the channel's native rate; a custom capture width is the radio's)
    bool prepare(const TuneSettings& s, std::string&) override {
        cfg_ = s.synth;
        gainDb_ = s.lnaDb + s.vgaDb + (s.ampOn ? 14 : 0);
        regen_ = true;
        return true;
    }

    size_t produceMode(cf32* dst, size_t maxN) {   // the test signal of a mode added after FM
        if (regen_ || !ms_ || msMode_ != cfg_.mode) {
            SynthMediaScope media(cfg_);   // Synthetic content: the picture and sound of the user's files (synth_media.h), built-in when none
            ms_ = makeModeSynth(cfg_.mode, cfg_, rate_);
            msMode_ = cfg_.mode;
            regen_ = false;
            if (!ms_) log_("no built-in test signal for this mode yet: the source sends silence");
        }
        if (!ms_) { std::fill(dst, dst + maxN, cf32(0.f, 0.f)); return maxN; }
        ms_->generate(dst, maxN);
        const float g = cfg_.gainModel ? (float)std::pow(10.0, (gainDb_ - 62) / 20.0) : 1.f;
        auto q = [](float x) { return std::round(std::min(127.f, std::max(-128.f, x * 128.f))) / 128.f; };
        for (size_t i = 0; i < maxN; i++) dst[i] = cf32(q(dst[i].real() * g), q(dst[i].imag() * g));
        return maxN;
    }
    static void log_(const char* m) { if (getenv("DECT2_DEBUG")) fprintf(stderr, "%s\n", m); }

    size_t produce(cf32* dst, size_t maxN) override {
        std::lock_guard<std::mutex> lk(mu_);
        if (cfg_.mode >= 4) return produceMode(dst, maxN);
        if (cfg_.atsc) {
            if (regen_ || !agen_) {
                atsc::ChannelConfig cc;
                cc.snrDb = cfg_.snrDb; cc.cfoHz = cfg_.cfoHz; cc.sroPpm = cfg_.sroPpm;
                if (cfg_.echoDb > 0) cc.echoes.push_back({cfg_.echoDelay / rate_ * 1e6, -cfg_.echoDb, 0});
                SynthMediaScope media(cfg_);
                agen_ = std::make_unique<atsc::Generator>(cfg_.demoTv || SynthMediaScope::current() ? demoTsSource(19.39e6) : dvbt::testTsSource(), cc, rate_);
                regen_ = false;
            }
            atmp_.clear();
            agen_->generate(maxN, atmp_);
            const float g = 0.22f / 6.7f * (cfg_.gainModel ? (float)std::pow(10.0, (gainDb_ - 62) / 20.0) : 1.f);   // the 8-VSB signal has an rms of about 6.7 units
            auto q = [](float x) { return std::round(std::min(127.f, std::max(-128.f, x * 128.f))) / 128.f; };
            for (size_t i = 0; i < maxN; i++) dst[i] = cf32(q(atmp_[i].real() * g), q(atmp_[i].imag() * g));
            return maxN;
        }
        if (regen_) {
            SynthMediaScope media(cfg_);
            const bool withMedia = SynthMediaScope::current() != nullptr;
            if (cfg_.dvbt) {
                dvbt::Params tp;
                tp.mode = cfg_.dvbtMode; tp.guard = cfg_.dvbtGuard; tp.mod = cfg_.dvbtMod; tp.crHp = tp.crLp = cfg_.dvbtRate;
                tgen_ = std::make_unique<dvbt::Generator>(tp, cfg_.demoTv || withMedia ? demoTsSource(dvbt::netBitrate(tp, 64e6 / 7)) : dvbt::testTsSource());
                gen_.reset();
            } else if (withMedia) {   // DVB-T2: PLP 0 carries the transport stream made from the user's files, as the transmitter's does
                TxParams tp = cfg_.tx;
                tp.payload = true;
                auto ts = std::make_shared<std::function<void(uint8_t*)>>();   // the padding needs the bit rate, which the generator knows once built
                tp.tsSource = [ts](uint8_t* pk) { (*ts)(pk); };
                gen_ = std::make_unique<T2Generator>(tp);
                const double br = gen_->tsBitrate(rate_);
                *ts = demoTsSource(br > 1e6 ? br : 20e6);
                tgen_.reset();
            } else { gen_ = std::make_unique<T2Generator>(cfg_.tx); tgen_.reset(); }
            sbuf_.assign(4, cf32(0, 0));
            pos_ = 1;
            regen_ = false;
            delay_.assign(8192, cf32(0, 0));
            dpos_ = 0;
        }
        const double step = 1.0 + cfg_.sroPpm * 1e-6;
        const double nsig = std::pow(10.0, -cfg_.snrDb / 20.0) / std::sqrt(2.0);
        const float ea = cfg_.echoDb > 0 ? (float)std::pow(10.0, -cfg_.echoDb / 20.0) : 0.f;
        const int ed = std::min<int>(std::max(1, cfg_.echoDelay), (int)delay_.size() - 1);
        const double dph = 2 * M_PI * cfg_.cfoHz / rate_;
        // noise from a table and the carrier offset as an oscillator recurrence: dect2::normal_distribution and sin/cos per sample cost more than the generator
        nz_.assign(maxN, cf32(0, 0));
        noise_.add(nz_.data(), maxN, (float)nsig);
        cf32 osc = cf32((float)std::cos(phase_), (float)std::sin(phase_));
        const cf32 oscStep = cf32((float)std::cos(dph), (float)std::sin(dph));
        const float gain = 0.25f * (cfg_.gainModel ? (float)std::pow(10.0, (gainDb_ - 62) / 20.0) : 1.f); // leave ADC headroom: OFDM peak/rms is ~12 dB
        for (size_t i = 0; i < maxN; i++) {
            size_t i0 = (size_t)pos_;
            while (sbuf_.size() < i0 + 4) {
                if (tgen_) tgen_->nextSymbol(frame_); else gen_->nextFrame(frame_);
                sbuf_.insert(sbuf_.end(), frame_.begin(), frame_.end());
            }
            cf32 v;
            if (cfg_.sroPpm == 0) v = sbuf_[i0];
            else { // 4-point Lagrange interpolation
                float f = (float)(pos_ - i0);
                cf32 a = sbuf_[i0 - 1], b = sbuf_[i0], c = sbuf_[i0 + 1], d = sbuf_[i0 + 2];
                float w0 = -f * (f - 1) * (f - 2) / 6, w1 = (f + 1) * (f - 1) * (f - 2) / 2,
                      w2 = -(f + 1) * f * (f - 2) / 2, w3 = (f + 1) * f * (f - 1) / 6;
                v = a * w0 + b * w1 + c * w2 + d * w3;
            }
            pos_ += step;
            delay_[dpos_ & 8191] = v;
            if (ea > 0) v += ea * delay_[(dpos_ - ed) & 8191];
            dpos_++;
            phase_ += dph;
            if (phase_ > M_PI) phase_ -= 2 * M_PI;
            if (phase_ < -M_PI) phase_ += 2 * M_PI;
            if ((i & 255) == 255) osc = cf32((float)std::cos(phase_), (float)std::sin(phase_));   // back on the exact phase
            else osc *= oscStep;
            v *= osc;
            v += nz_[i];
            v *= gain;
            // 8-bit ADC, like the HackRF
            auto q = [](float x) { return std::round(std::min(127.f, std::max(-128.f, x * 128.f))) / 128.f; };
            dst[i] = cf32(q(v.real()), q(v.imag()));
        }
        size_t drop = (size_t)pos_ - 2;
        if (drop > 0 && drop < sbuf_.size()) {
            sbuf_.erase(sbuf_.begin(), sbuf_.begin() + drop);
            pos_ -= drop;
        }
        return maxN;
    }

private:
    std::unique_ptr<atsc::Generator> agen_;
    std::unique_ptr<ModeSynth> ms_;
    int msMode_ = 0;
    std::vector<cf32> atmp_;
    std::mutex mu_;
    SynthConfig cfg_;
    bool regen_ = true;
    std::unique_ptr<T2Generator> gen_;
    std::unique_ptr<dvbt::Generator> tgen_;
    std::vector<cf32> sbuf_, frame_, delay_;
    double pos_ = 1, phase_ = 0;
    size_t dpos_ = 0;
    genutil::NoiseSource noise_{99};
    std::vector<cf32> nz_;
    int gainDb_ = 62;
};

} // namespace

// ---------------------------------------------------------------- public API

std::vector<DeviceInfo> listHackrfDevices(std::string& err) {
    std::vector<DeviceInfo> out;
    if (!getenv("DECT2_LIBHACKRF")) {
        out = listUsbHackrfDevices(err);
        if (!out.empty()) return out;
    }
    if (!hackrfAcquire(err)) return out;
    hackrf_device_list_t* l = hackrf_device_list();
    if (l) {
        for (int i = 0; i < l->devicecount; i++) {
            DeviceInfo d;
            d.kind = DeviceInfo::HackRF;
            d.serial = l->serial_numbers[i] ? l->serial_numbers[i] : "";
            d.board = hackrf_usb_board_id_name(l->usb_board_ids[i]);
            // the USB product id does not distinguish a HackRF Pro from a One: ask the board itself
            {
                hackrf_device* dev = nullptr;
                if (hackrf_open_by_serial(d.serial.c_str(), &dev) == HACKRF_SUCCESS) {
                    uint8_t id = 0xFF;   // undetected (older libhackrf headers have no name for it)
                    if (hackrf_board_id_read(dev, &id) == HACKRF_SUCCESS) {
                        d.board = hackrf_board_id_name((hackrf_board_id)id); d.hasBiasTee = id == 2 || id == 4 || id == 5;
                        hackrfBoardRange(id, d.minFreqHz, d.maxFreqHz);
                    }
                    hackrf_close(dev);
                }
            }
            std::string tail = d.serial.size() > 8 ? d.serial.substr(d.serial.size() - 8) : d.serial;
            d.name = d.board + " (" + tail + ")";
            d.settings = {ppmSetting(0.1), hackrfFilterSetting()};
            out.push_back(d);
        }
        hackrf_device_list_free(l);
    }
    hackrfRelease();
    return out;
}

#ifdef DECT2_HAVE_SOAPY
std::unique_ptr<IqSource> makeSoapySource(const DeviceInfo& d);
#else
bool soapySupported() { return false; }
std::vector<DeviceInfo> listSoapyDevices(std::string&) { return {}; }
bool soapyLearnRanges(DeviceInfo&) { return false; }
bool probeSoapyRanges(const DeviceInfo&) { return false; }
#endif

static std::atomic<bool> gNetDiscovery{false};
void setNetworkDiscovery(bool on) { gNetDiscovery = on; }
bool networkDiscovery() { return gNetDiscovery.load(); }

std::string soapyLocalEnumerateArgs(const std::string& module) {
    // modules whose find() contacts the network: SoapyRemote (SSDP / mDNS server search, then every server's radios), SoapyPlutoSDR (libiio's
    // "ip" scan and ip:pluto.local; the native PlutoSDR driver lists the USB boards), SoapyRedPitaya (connects to its default address),
    // SoapyHPSDR and SoapyNetSDR (UDP discovery broadcasts), SoapyIris (network discovery)
    static const char* const kNet[] = {"remote", "plutosdr", "redpitaya", "hpsdr", "netsdr", "iris"};
    for (const char* n : kNet) if (module == n) return "";
    if (module == "uhd") return "driver=uhd,type=b200";   // UHD broadcasts for network USRPs unless the hint names the USB family
    return "driver=" + module;
}

static std::mutex gHiddenMu;
static std::vector<std::string> gHidden;
void setHiddenRadios(const std::vector<std::string>& names) { std::lock_guard<std::mutex> lk(gHiddenMu); gHidden = names; }
std::vector<std::string> hiddenRadios() { std::lock_guard<std::mutex> lk(gHiddenMu); return gHidden; }

std::vector<DeviceInfo> listRadios(std::string& err) {
    std::vector<DeviceInfo> out = listHackrfDevices(err);
    std::string e2;
    const std::vector<DeviceInfo> native = listNativeDevices(e2);
    for (auto& d : native) out.push_back(d);
    if (err.empty()) err = e2;
    // the SoapySDR driver names of the radios that are also available natively (rtlsdr, airspy, bladerf and sdrplay keep their names;
    // "sdrplay" is the SoapySDRPlay3 module that Linux systems may have next to the SDRplay API)
    auto lowerS = [](std::string v) { for (auto& c : v) c = (char)tolower((unsigned char)c); return v; };
    auto soapyName = [&](const std::string& b0) { const std::string b = lowerS(b0); return b == "pluto" ? std::string("plutosdr") : b == "usrp" ? std::string("uhd") : b == "lime" ? std::string("lime") : b; };
    for (auto& d : listSoapyDevices(e2)) {
        bool dup = false;
        // the same driver, or the same serial on the same vendor (SDRplay lists "SDRplay Dev0 RSP1B" next to the native entry)
        for (auto& n : native) if (soapyName(n.board) == lowerS(d.board) || (!n.serial.empty() && n.serial == d.serial && lowerS(d.name).rfind(lowerS(n.board), 0) == 0)) dup = true;
        if (!dup && lowerS(d.board) == "plutosdr") {   // a network Pluto from the Soapy scan: opened by the native driver, like the one added by hand (#316)
            DeviceInfo nd;
            if (native::plutoFromSoapy(d.soapyArgs, d.name, nd)) {
                bool have = false;
                for (const auto& o : out) if (o.board == "pluto" && o.nativeArgs == nd.nativeArgs) have = true;
                if (!have) out.push_back(nd);
                continue;
            }
        }
        if (!dup) out.push_back(d);
    }
    if (err.empty()) err = e2;
    // the radios on the network the user added (netradio.h), unless the scan found the same one
    for (auto& d : netRadioDevices(networkRadios())) {
        bool dup = false;
        for (const auto& o : out) if (o.kind == d.kind && o.board == d.board && o.nativeArgs == d.nativeArgs && o.soapyArgs == d.soapyArgs) dup = true;
        if (!dup) out.push_back(d);
    }
    for (auto& d : onAirTxDevices()) {   // OnAir's own transmitter over the network: one click on the receiver, nothing to type
        bool dup = false;
        for (const auto& o : out) if (o.kind == d.kind && o.board == d.board && o.nativeArgs == d.nativeArgs) dup = true;
        if (!dup) out.push_back(d);
    }
    for (auto& d : hamlibRigDevices(hamlibRigs())) out.push_back(d);
    for (auto& d : synthGroupDevices(out)) out.push_back(d);   // the radio groups the user saved whose members are here (synth_group.h)
    const std::vector<std::string> hid = hiddenRadios();
    if (!hid.empty()) out.erase(std::remove_if(out.begin(), out.end(), [&](const DeviceInfo& d) { return std::find(hid.begin(), hid.end(), d.name) != hid.end(); }), out.end());
    return out;
}

static std::function<std::unique_ptr<IqSource>(const DeviceInfo&)> g_testSourceFactory;
void setTestSourceFactory(std::function<std::unique_ptr<IqSource>(const DeviceInfo&)> f) { g_testSourceFactory = std::move(f); }

std::unique_ptr<IqSource> makeSource(const DeviceInfo& d) {
    if (g_testSourceFactory) if (auto t = g_testSourceFactory(d)) return t;   // tests: a fake radio that records what it is asked for
    switch (d.kind) {
    case DeviceInfo::HackRF: return std::make_unique<HackrfAuto>(d.serial);
#ifdef DECT2_HAVE_SOAPY
    case DeviceInfo::Soapy: return makeSoapySource(d);
#endif
#ifdef __EMSCRIPTEN__
    case DeviceInfo::Native: return webUsbWorkerSource(makeNativeSource(d));   // the browser: libusb only off the main thread
#else
    case DeviceInfo::Native: return makeNativeSource(d);
#endif
    case DeviceInfo::Synthetic: return std::make_unique<SyntheticSource>();
    case DeviceInfo::Audio: return makeAudioSource(d);
    case DeviceInfo::Hamlib: return makeHamlibSource(d);
    case DeviceInfo::Group: return makeSynthGroupSource(d);
    default: return nullptr;
    }
}

// The transmit path of a radio: HackRF (OnAir's own USB driver), the PlutoSDR (libiio) and SoapySDR radios with a transmit channel;
// nullptr for every other radio, files and the test signal.
#ifdef DECT2_HAVE_SOAPY
std::unique_ptr<TxSink> makeSoapyTxSink(const DeviceInfo& d);
#endif
std::unique_ptr<TxSink> makeTxSink(const DeviceInfo& d) {
    if (!d.canTransmit) return nullptr;
    switch (d.kind) {
    case DeviceInfo::HackRF: return makeUsbHackrfTxSink(d.serial);
#ifdef __EMSCRIPTEN__
    case DeviceInfo::Native: return webUsbWorkerTxSink(makeNativeTxSink(d));
#else
    case DeviceInfo::Native: return makeNativeTxSink(d);
#endif
#ifdef DECT2_HAVE_SOAPY
    case DeviceInfo::Soapy: return makeSoapyTxSink(d);
#endif
    case DeviceInfo::Hamlib: return makeHamlibTxSink(d);
    default: return nullptr;
    }
}

// "iqdatIQ.bin": the file AOR's Linux recorder (ariq_rcv) writes for the AR5700D / AR2300 / AR5001D / AR6000 I/Q output: float32 I/Q pairs at 1.125 Msps
static bool isAorIqName(const std::string& path) {
    std::string n = path.substr(path.find_last_of("/\\") == std::string::npos ? 0 : path.find_last_of("/\\") + 1);
    for (auto& c : n) c = (char)tolower((unsigned char)c);
    return n.rfind("iqdatiq", 0) == 0 && n.size() > 4 && n.compare(n.size() - 4, 4, ".bin") == 0;
}

FileFormat guessFormat(const std::string& path) {
    auto ends = [&](const char* e) { size_t n = strlen(e); return path.size() >= n && path.compare(path.size() - n, n, e) == 0; };
    if (ends(".cu8") || ends(".u8")) return FileFormat::CU8;
    if (ends(".cs16") || ends(".ci16") || ends(".s16")) return FileFormat::CI16;
    if (ends(".cf32") || ends(".fc32") || ends(".cfile")) return FileFormat::CF32;
    if (isAorIqName(path)) return FileFormat::CF32;   // AOR's ariq_rcv writes float32 I/Q
    return FileFormat::CS8;
}

double guessSampleRate(const std::string& path) {
    if (isAorIqName(path)) return 1.125e6;
    std::string n = path;
    for (auto& c : n) c = (char)tolower((unsigned char)c);
    size_t p = n.find("msps");
    if (p == std::string::npos || p == 0) return 0;
    size_t b = p;
    while (b > 0 && (isdigit((unsigned char)n[b - 1]) || n[b - 1] == '.')) b--;
    if (b == p) return 0;
    const double v = atof(n.substr(b, p - b).c_str());
    return v >= 0.5 && v <= 100 ? v * 1e6 : 0;
}

std::unique_ptr<IqSource> makeFileSource(const std::string& path, FileFormat fmt, double sampleRate, bool loop, uint64_t off, uint64_t end, bool be) {
    return std::make_unique<FileSource>(path, fmt, sampleRate, loop, off, end, be);
}

} // namespace dect2

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// HackRF driver of our own: talks to the radio over USB (libusb) without libhackrf.
//
// The protocol is small. Everything except the samples goes through vendor control requests on endpoint 0 (tuning, gains, sample rate,
// filter, amplifier, receive on/off); the samples come on bulk endpoint 0x81 as signed 8-bit I/Q pairs. The requests are the ones of the
// open-source HackRF firmware (firmware/common/usb_request.h, host/libhackrf).
//
// Why our own: the sample stream is the part of the receiver where lost data is most expensive, and this lets the reader run at the highest
// priority, use large transfers, and write converted samples straight into the receiver's ring buffer, with one conversion and no other copy.
#ifdef __EMSCRIPTEN__
#include <emscripten/threading.h>
#endif
#include "dect2/tx/tx_control.h"
#include "dect2/common/diag.h"
#include "dect2/common/thread_name.h"
#include "dect2/source/source.h"
#include "dect2/common/platform.h"
#include "native_common.h"   // the plain-words USB error texts
#include "dect2/source/usb_fd.h"   // Android: radios handed over as descriptors
#include <libusb.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>
#include "dect2/common/endian.h"

// Android (usb_fd.h): libusb is built without bus scanning (LIBUSB_OPTION_NO_DEVICE_DISCOVERY, libusb 1.0.24 and later) and every radio is the
// descriptor the app opened, wrapped with libusb_wrap_sys_device (1.0.23 and later). Older libusb headers: the descriptor path is left out.
#if defined(LIBUSB_API_VERSION) && LIBUSB_API_VERSION >= 0x01000108
#define DECT2_HACKRF_FD 1
#endif

namespace dect2 {

namespace {

constexpr uint16_t kVid = 0x1d50;
constexpr uint16_t kPids[] = {0x6089 /* One and Pro */, 0x604b /* Jawbreaker */, 0xcc15 /* rad1o */};

enum Request : uint8_t {
    kSetTransceiverMode = 1,
    kSampleRateSet = 6,
    kBasebandFilterSet = 7,
    kBoardIdRead = 14,
    kVersionStringRead = 15,
    kSetFreq = 16,
    kAmpEnable = 17,
    kSetLnaGain = 19,
    kSetVgaGain = 20,
    kAntennaEnable = 23,
    kSetTxvgaGain = 21,   // transmit: the TX VGA, 0..47 dB in 1 dB steps (index = gain, one byte comes back)
};
constexpr uint8_t kTxEndpoint = 0x02;   // transmit: samples go out on bulk endpoint 0x02 as signed 8-bit I/Q pairs
constexpr uint8_t kOut = LIBUSB_REQUEST_TYPE_VENDOR | LIBUSB_RECIPIENT_DEVICE | LIBUSB_ENDPOINT_OUT;
constexpr uint8_t kIn = LIBUSB_REQUEST_TYPE_VENDOR | LIBUSB_RECIPIENT_DEVICE | LIBUSB_ENDPOINT_IN;
constexpr uint8_t kRxEndpoint = 0x81;
constexpr int kControlTimeoutMs = 1000;
constexpr int kTransferCount = 8;
constexpr int kTransferBytes = 262144;   // 8 x 256 KiB = 0.1 s of samples at 10 Msps in flight

// the filter widths of the radio's baseband filter (MAX2837)
const uint32_t kFilterHz[] = {1750000, 2500000, 3500000, 5000000, 5500000, 6000000, 7000000, 8000000,
                              9000000, 10000000, 12000000, 14000000, 15000000, 20000000, 24000000, 28000000};

// the largest filter width at or below the wish, as hackrf_compute_baseband_filter_bw() in the radio's own library rounds. Not strictly
// below (its _round_down_lt variant): at 10 Msps the wish is exactly 5 MHz, and stepping down to 3.5 MHz cut the outer carriers of a
// 7 or 8 MHz channel by 20 dB.
uint32_t filterBelow(uint32_t wishHz) {
    size_t i = 0;
    while (i < sizeof kFilterHz / sizeof *kFilterHz && kFilterHz[i] < wishHz) i++;
    if (i == sizeof kFilterHz / sizeof *kFilterHz) i--;
    else if (i > 0 && kFilterHz[i] > wishHz) i--;
    return kFilterHz[i];
}

// the smallest filter width at or above the wish (the widest when none is)
uint32_t filterAbove(double wishHz) {
    for (uint32_t f : kFilterHz) if (f >= wishHz) return f;
    return kFilterHz[sizeof kFilterHz / sizeof *kFilterHz - 1];
}

} // namespace

// The automatic baseband filter: the largest width at or below half the sample rate (5 MHz at 10 Msps, which passes a real 8 MHz DVB-T2 mux
// well), but never narrower than 0.6 x the channel width rounded up to a filter (at 8 Msps half the rate gives 3.5 MHz, which cut the edges of
// a 6 MHz channel: the ATSC pilot, ISDB-T, ATSC 3.0, DVB-T2 6 MHz get 5 MHz), and never wider than 0.75 x the sample rate (libhackrf's own
// limit for its default). Nothing changes where the channel is 7-8 MHz at 10 Msps or narrow (FM, DAB and the newer modes ask for a width).
uint32_t hackrfAutoFilterHz(double sampleRate, double channelMhz) {
    uint32_t bw = filterBelow((uint32_t)(sampleRate * 0.5));
    if (channelMhz > 0) {
        const uint32_t want = filterAbove(0.6 * channelMhz * 1e6);
        if (want > bw && want <= 0.75 * sampleRate) bw = want;
    }
    return bw;
}

RadioSetting hackrfFilterSetting() {
    std::vector<std::string> v{"auto"}, n{"Auto (follows the sample rate)"};
    for (uint32_t f : kFilterHz) { v.push_back(std::to_string(f)); char b[24]; std::snprintf(b, sizeof b, "%g MHz", f / 1e6); n.push_back(b); }
    return choiceSetting("bbfilter", "Baseband filter",
        "The HackRF's analogue low-pass filter before the converter. Auto picks the width from the sample rate (half of it, 5 MHz at 10 Msps, wider for\n"
        "a wide channel) and from the mode. Choose a width to override it: as wide as the sample rate allows to see the whole capture, narrower to\n"
        "reject a strong signal outside the channel. Takes effect at once.", v, n, "auto");
}

// An explicit choice wins over the mode's filter and the automatic one; otherwise the mode's filter (basebandFilterHz), else Auto.
uint32_t hackrfFilterFor(const TuneSettings& s) {
    const std::string o = radioOption(s, "bbfilter", "auto");
    if (o != "auto" && !o.empty()) { const long v = std::strtol(o.c_str(), nullptr, 10); if (v > 0) return (uint32_t)v; }
    return s.basebandFilterHz > 0 ? (uint32_t)s.basebandFilterHz : hackrfAutoFilterHz(s.sampleRate, s.bandwidthMhz);
}

// The tuning range of each board (libhackrf's board list: Jawbreaker 10-6000 MHz, One 1-6000 MHz, rad1o 50-4000 MHz; the HackRF Pro
// 100 kHz - 6 GHz, hackrf.readthedocs.io); 0 = not known
void hackrfBoardRange(int id, double& lo, double& hi) {
    switch (id) {
    case 1: lo = 10e6; hi = 6e9; break;
    case 2: case 4: lo = 1e6; hi = 6e9; break;
    case 3: lo = 50e6; hi = 4e9; break;
    case 5: lo = 0.1e6; hi = 6e9; break;
    default: lo = hi = 0;
    }
}

namespace {

// one libusb context for the whole program, created at the first use
std::mutex gCtxMu;
libusb_context* gCtx = nullptr;
int gCtxRefs = 0;

libusb_context* acquireContext(std::string& err) {
    std::lock_guard<std::mutex> lk(gCtxMu);
    if (gCtxRefs == 0) {
#ifdef DECT2_HACKRF_FD
        // no scan of /dev/bus/usb (not readable without root on Android): the options of the NULL context apply to contexts made after it
        if (usbFdPlatform()) libusb_set_option(nullptr, LIBUSB_OPTION_NO_DEVICE_DISCOVERY);
#endif
        const int r = libusb_init(&gCtx);
        if (r != 0) { DIAG_ERROR(892981, "Starting libusb for the HackRF failed (%s), so no HackRF can be opened.", libusb_error_name(r)); err = std::string("libusb_init: ") + libusb_error_name(r); gCtx = nullptr; return nullptr; }
    }
    gCtxRefs++;
    return gCtx;
}
void releaseContext() {
    std::lock_guard<std::mutex> lk(gCtxMu);
    if (--gCtxRefs == 0) { libusb_exit(gCtx); gCtx = nullptr; }
}

std::string boardName(int id) {
    switch (id) {
    case 0: return "HackRF Jellybean";
    case 1: return "HackRF Jawbreaker";
    case 2: return "HackRF One";
    case 3: return "rad1o";
    case 4: return "HackRF One";   // BOARD_ID_HACKRF1_R9: the One from hardware revision r9 on (libhackrf hackrf.h)
    case 5: return "HackRF Pro";
    default: return "HackRF";
    }
}

bool isHackrf(const libusb_device_descriptor& d) {
    if (d.idVendor != kVid) return false;
    for (uint16_t p : kPids) if (d.idProduct == p) return true;
    return false;
}

struct Handle {
    libusb_device_handle* h = nullptr;
    bool claimed = false;
    bool open(libusb_device* dev, std::string& err) {
        int r = libusb_open(dev, &h);
        if (r != 0) { DIAG_ERROR(215872, "Opening the HackRF USB device failed (%s), so the radio stays closed.", native::usbErrorText(r).c_str()); err = "open: " + native::usbErrorText(r); h = nullptr; return false; }
#ifdef __linux__
        if (libusb_kernel_driver_active(h, 0) == 1) libusb_detach_kernel_driver(h, 0);
#endif
        r = libusb_claim_interface(h, 0);
        if (r != 0) { DIAG_ERROR(282609, "Claiming the HackRF USB interface failed (%s), so the radio stays closed.", native::usbErrorText(r).c_str()); err = "claim interface: " + native::usbErrorText(r); libusb_close(h); h = nullptr; return false; }
        claimed = true;
        return true;
    }
    // a handle libusb_wrap_sys_device made from the app's descriptor (Android): no kernel driver to detach, only the interface to claim
    bool adopt(libusb_device_handle* wrapped, std::string& err) {
        h = wrapped;
        const int r = libusb_claim_interface(h, 0);
        if (r != 0) { DIAG_ERROR(275078, "The system handed over a HackRF that libusb could not use (%s), so the radio stays closed.", usbFdErrorText(r).c_str()); err = usbFdErrorText(r); libusb_close(h); h = nullptr; return false; }
        claimed = true;
        return true;
    }
    void close() {
        if (!h) return;
        if (claimed) libusb_release_interface(h, 0);
        libusb_close(h);
        h = nullptr; claimed = false;
    }
    ~Handle() { close(); }

    int out(uint8_t req, uint16_t value, uint16_t index, const void* data = nullptr, uint16_t len = 0) {
        return libusb_control_transfer(h, kOut, req, value, index, const_cast<unsigned char*>(static_cast<const unsigned char*>(data)), len, kControlTimeoutMs);
    }
    int in(uint8_t req, uint16_t value, uint16_t index, void* data, uint16_t len) {
        return libusb_control_transfer(h, kIn, req, value, index, static_cast<unsigned char*>(data), len, kControlTimeoutMs);
    }
};

// The boards with the antenna-power circuit: HackRF One (2 before r9, 4 from r9 on) and HackRF Pro (5). The Jawbreaker, rad1o and Jellybean have none.
bool boardHasBiasTee(int id) { return id == 2 || id == 4 || id == 5; }

std::string serialOf(libusb_device_handle* h, const libusb_device_descriptor& d) {
    unsigned char buf[96] = {0};
    if (d.iSerialNumber && libusb_get_string_descriptor_ascii(h, d.iSerialNumber, buf, sizeof buf - 1) > 0) return reinterpret_cast<char*>(buf);
    return {};
}

void le32(uint8_t* p, uint32_t v) { dect2::endian::storeLe32(p, v); }

// Android: the HackRF the app handed over (usb_fd.h), its descriptor wrapped into a libusb handle. libusb_close() on that handle leaves
// the descriptor open (the app's UsbDeviceConnection owns it).
bool openHackrfFromFd(libusb_context* ctx, const std::string& serial, Handle& dev, std::string& err) {
#ifdef DECT2_HACKRF_FD
    libusb_device_handle* h = nullptr;
    const int rc = usbFdOpen("hackrf", serial, [&](int fd) { return libusb_wrap_sys_device(ctx, (intptr_t)fd, &h); }, nullptr, err);
    if (rc == LIBUSB_ERROR_NOT_SUPPORTED) { DIAG_ERROR(428151, "This build of OnAir SDR has no USB library for the HackRF, so the radio cannot be opened."); err = "HackRF: this build of OnAir SDR has no USB library for the HackRF (android/docs/USB.md: LIBUSB_SRC)"; return false; }
    if (rc != 0 || !h) { err = "HackRF: " + (err.empty() ? usbFdErrorText(rc) : err); return false; }
    if (!dev.adopt(h, err)) { err = "HackRF: " + err; return false; }
    return true;
#else
    (void)ctx; (void)serial; (void)dev;
     DIAG_ERROR(728662, "The USB library of this build is too old to open a HackRF the system handed over, so the radio stays closed (libusb 1.0.24 or later is needed).");
     err = "HackRF: this build's USB library is too old to open a radio the system handed over (libusb 1.0.24 or later is needed)";
    return false;
#endif
}

class UsbHackrf : public IqSource {
public:
    explicit UsbHackrf(std::string serial) : serial_(std::move(serial)) {}
    ~UsbHackrf() override { stop(); }

    bool start(const TuneSettings& s, IqRing& ring, std::string& err) override {
        stop();
        ctx_ = acquireContext(err);
        if (!ctx_) return false;
        if (!openDevice(err)) { releaseContext(); ctx_ = nullptr; return false; }
        ring_ = &ring;
        bias_ = false;
        hasBiasTee_ = boardHasBiasTee(boardId());
        if (!apply(s, err, false)) { dev_.close(); releaseContext(); ctx_ = nullptr; return false; }
        rate_ = s.sampleRate;

        stopping_ = false; draining_ = false; inflight_ = 0; lost_ = false;
        xfers_.assign(kTransferCount, nullptr);
        bufs_.assign(kTransferCount, std::vector<uint8_t>(kTransferBytes));
        if (dev_.out(kSetTransceiverMode, 1, 0) < 0) { DIAG_ERROR(679718, "The HackRF did not accept the command to start receiving, so the radio is closed again."); err = "cannot start receiving"; finish(); return false; }   // finish(): the antenna power goes off again
        for (int i = 0; i < kTransferCount; i++) {
            xfers_[i] = libusb_alloc_transfer(0);
            libusb_fill_bulk_transfer(xfers_[i], dev_.h, kRxEndpoint, bufs_[i].data(), kTransferBytes, &UsbHackrf::onTransfer, this, 0);
            const int r = libusb_submit_transfer(xfers_[i]);
            if (r != 0) {
                 DIAG_ERROR(481238, "The HackRF receive transfer could not be submitted (%s), so the radio is closed again.", libusb_error_name(r));
                 err = std::string("submit transfer: ") + libusb_error_name(r);
                finish();
                return false;
            }
            inflight_++;
        }
        events_ = dect2::namedThread("onair-hrf-evt", [this] { eventLoop(); });
        return true;
    }

    void stop() override {
        if (!dev_.h && !events_.joinable()) return;
        finish();
    }

    bool retune(const TuneSettings& s, std::string& err) override { return dev_.h ? apply(s, err, true) : false; }
    double sampleRate() const override { return rate_; }
    bool realtimeHardware() const override { return true; }

private:
    int boardId() {
        uint8_t id = 0xff;
        return dev_.in(kBoardIdRead, 0, 0, &id, 1) == 1 ? id : -1;
    }
    bool openDevice(std::string& err) {
        if (usbFdPlatform()) return openHackrfFromFd(ctx_, serial_, dev_, err);
        libusb_device** list = nullptr;
        const ssize_t n = libusb_get_device_list(ctx_, &list);
        if (n < 0) { err = std::string("device list: ") + libusb_error_name((int)n); return false; }
        bool found = false;
        std::string lastErr = "no HackRF found";
        for (ssize_t i = 0; i < n && !found; i++) {
            libusb_device_descriptor d{};
            if (libusb_get_device_descriptor(list[i], &d) != 0 || !isHackrf(d)) continue;
            if (!serial_.empty()) {   // match the whole serial number or its end, as the radio's own tools do
                libusb_device_handle* probe = nullptr;
                const int r = libusb_open(list[i], &probe);
                if (r != 0) { lastErr = "open: " + native::usbErrorText(r); continue; }
                const std::string sn = serialOf(probe, d);
                libusb_close(probe);
                if (sn.size() < serial_.size() || sn.compare(sn.size() - serial_.size(), serial_.size(), serial_) != 0) continue;
            }
            std::string e;
            if (dev_.open(list[i], e)) found = true; else lastErr = e;
        }
        libusb_free_device_list(list, 1);
        if (!found) err = lastErr;
        return found;
    }

    bool apply(const TuneSettings& s, std::string& err, bool live) {
        auto fail = [&](const char* what, int r) { DIAG_ERROR(276444, "The HackRF refused a setting for %s (%s), so the setting is not applied.", what, r < 0 ? libusb_error_name(r) : "refused by the radio"); err = std::string(what) + ": " + (r < 0 ? libusb_error_name(r) : "the radio refused it"); return false; };
        if (!live || s.sampleRate != rate_) {
            // a sample rate is a frequency and a divider; whole rates need no divider
            double f = s.sampleRate;
            uint32_t div = 1, hz = (uint32_t)std::llround(f);
            for (uint32_t i = 1; i < 32; i++) {
                const double v = f * i;
                if (std::fabs(v - std::round(v)) < 1e-6) { div = i; hz = (uint32_t)std::llround(v); break; }
            }
            uint8_t d[8]; le32(d, hz); le32(d + 4, div);
            int r = dev_.out(kSampleRateSet, 0, 0, d, sizeof d);
            if (r < 0) return fail("set sample rate", r);
            rate_ = s.sampleRate;
        }
        const uint32_t bw = hackrfFilterFor(s);
        const uint32_t bwHz = bw;   // a width given in the settings is used as given
        {
            int r = dev_.out(kBasebandFilterSet, (uint16_t)(bwHz & 0xffff), (uint16_t)(bwHz >> 16));
            if (r < 0) return fail("set baseband filter", r);
        }
        {   // the HackRF has no frequency correction of its own: the clock error (TuneSettings "ppm") is taken out of the frequency asked for
            const uint64_t f = (uint64_t)std::max(ppmCorrectedHz(s.centerHz, radioPpm(s)), 0.0);   // (a negative frequency cannot be sent)
            uint8_t d[8]; le32(d, (uint32_t)(f / 1000000)); le32(d + 4, (uint32_t)(f % 1000000));
            int r = dev_.out(kSetFreq, 0, 0, d, sizeof d);
            if (r < 0) return fail("set frequency", r);
        }
        {
            const uint16_t lna = (uint16_t)(std::min(40, std::max(0, (int)s.lnaDb)) & ~7);
            uint8_t ok = 0;
            int r = dev_.in(kSetLnaGain, 0, lna, &ok, 1);
            if (r < 0 || !ok) return fail("set LNA gain", r);
        }
        {
            const uint16_t vga = (uint16_t)(std::min(62, std::max(0, (int)s.vgaDb)) & ~1);
            uint8_t ok = 0;
            int r = dev_.in(kSetVgaGain, 0, vga, &ok, 1);
            if (r < 0 || !ok) return fail("set VGA gain", r);
        }
        {
            int r = dev_.out(kAmpEnable, s.ampOn ? 1 : 0, 0);
            if (r < 0) return fail("set amplifier", r);
        }
        // antenna power: the same request as hackrf_set_antenna_enable() sends (value 1 = on); only the One and Pro have the circuit
        if (hasBiasTee_ && (!live || s.biasTee != bias_)) {
            const int r = dev_.out(kAntennaEnable, s.biasTee ? 1 : 0, 0);
            if (r < 0) return fail("set antenna power", r);
            bias_ = s.biasTee;
        }
        return true;
    }

    // one finished transfer: convert the samples into the ring and hand the buffer back to the USB controller
    static void LIBUSB_CALL onTransfer(libusb_transfer* t) {
        auto* self = static_cast<UsbHackrf*>(t->user_data);
        const bool ok = t->status == LIBUSB_TRANSFER_COMPLETED;
        if (ok && t->actual_length > 0 && !self->stopping_ && !self->draining_) {   // stopping: the ring may already belong to the next start
            const int8_t* p = reinterpret_cast<const int8_t*>(t->buffer);
            const size_t n = (size_t)t->actual_length / 2;
            constexpr size_t kChunk = 4096;
            cf32 tmp[kChunk];
            size_t i = 0;
            while (i < n) {
                const size_t m = std::min(kChunk, n - i);
                for (size_t k = 0; k < m; k++) tmp[k] = cf32(p[2 * (i + k)] * (1.0f / 128), p[2 * (i + k) + 1] * (1.0f / 128));
                self->ring_->write(tmp, m);
                i += m;
            }
        }
        if (t->status == LIBUSB_TRANSFER_NO_DEVICE) self->lost_ = true;
        if (self->stopping_ || self->draining_ || self->lost_ || t->status == LIBUSB_TRANSFER_CANCELLED) { self->inflight_--; return; }
        if (!ok) self->errors_++;
        if (libusb_submit_transfer(t) != 0) { self->inflight_--; self->lost_ = true; }
    }

    void eventLoop() {
        setThreadPriority(ThreadPriority::Realtime);   // the radio's buffers are only 0.1 s deep: this thread must not wait for anything else
        timeval tv{0, 100000};
        while (!stopping_ && !lost_ && inflight_ > 0) libusb_handle_events_timeout_completed(ctx_, &tv, nullptr);
    }

    void finish() {
        bool flying = false;
#ifdef __EMSCRIPTEN__
        // WebUSB cannot cancel a transfer that waits for data: the radio keeps sending until every transfer has come back (onTransfer
        // no longer resubmits), and only then is it stopped. Freeing a transfer still in flight broke the next open (stop, then start).
        draining_ = true;
        for (int i = 0; i < 300 && inflight_ > 0 && !lost_ && events_.joinable(); i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        flying = inflight_ > 0 && !lost_;
#endif
        stopping_ = true;
        if (dev_.h) dev_.out(kSetTransceiverMode, 0, 0);   // stop sending samples
        if (dev_.h && bias_) dev_.out(kAntennaEnable, 0, 0);   // antenna power never stays on after OnAir stops using the radio
        bias_ = false;
        for (auto* t : xfers_) if (t) libusb_cancel_transfer(t);   // fails harmlessly for transfers that already ended
        if (events_.joinable()) events_.join();
        // transfers that were cancelled still need their completion events
        timeval tv{0, 50000};
        for (int i = 0; i < 100 && inflight_ > 0 && ctx_; i++) libusb_handle_events_timeout_completed(ctx_, &tv, nullptr);
        if (flying) {   // (browser) a transfer still waits for the radio: its memory is left alone rather than freed under it
            DIAG(530771, "%d HackRF transfers had not come back when the radio was stopped, so their buffers are kept until OnAir SDR is closed.", inflight_.load());
            new std::vector<std::vector<uint8_t>>(std::move(bufs_));   // and the device stays open: closing it walks the transfers in flight
            xfers_.clear(); bufs_.clear();
            dev_.h = nullptr;
        } else {
        for (auto*& t : xfers_) if (t) { libusb_free_transfer(t); t = nullptr; }
        xfers_.clear(); bufs_.clear();
        dev_.close();
        }
        if (ctx_) { releaseContext(); ctx_ = nullptr; }
    }

    std::string serial_;
    libusb_context* ctx_ = nullptr;
    Handle dev_;
    IqRing* ring_ = nullptr;
    double rate_ = 0;
    std::vector<libusb_transfer*> xfers_;
    std::vector<std::vector<uint8_t>> bufs_;
    std::thread events_;
    std::atomic<bool> stopping_{false};
    std::atomic<bool> draining_{false};   // (browser) stopping: the transfers in flight come back, none is sent again
    std::atomic<bool> lost_{false};
    std::atomic<int> inflight_{0};
    std::atomic<uint64_t> errors_{0};
    bool hasBiasTee_ = false, bias_ = false;   // the board has antenna power; it is on
};

} // namespace

// ---- transmit -----------------------------------------------------------------------------------------------------------------------
// The HackRF transmits through the same USB protocol: transceiver mode 2, the TX VGA gain, and the samples on bulk endpoint 0x02 (the host side
// of the open-source firmware, as libhackrf's hackrf_start_tx() drives it). NOT tested on a radio: the loopback tests use a recording sink and
// the conversion below; this class has only been built, never run against a HackRF.

// float samples (full scale 1.0) to the signed 8-bit pairs the HackRF's DAC takes; beyond full scale is clipped. Exposed for the test.
void hackrfTxPack(const cf32* x, size_t n, int8_t* out) {
    auto q = [](float v) { if (!(v == v)) return (int8_t)0; const float r = std::nearbyint(v * 127.f); return (int8_t)(r > 127.f ? 127 : r < -127.f ? -127 : r); };
    for (size_t i = 0; i < n; i++) { out[2 * i] = q(x[i].real()); out[2 * i + 1] = q(x[i].imag()); }
}

namespace {

class UsbHackrfTx : public TxSink {
public:
    explicit UsbHackrfTx(std::string serial) : serial_(std::move(serial)) {}
    ~UsbHackrfTx() override { close(); }

    bool open(const TxTune& t, std::string& err) override {
        close();
        if (t.channel != 0) { DIAG_ERROR(751248, "The HackRF has one transmit output, so a different output is refused."); err = "this HackRF has one transmit output (TX1)"; return false; }
        ctx_ = acquireContext(err);
        if (!ctx_) return false;
        if (!openDevice(err)) { releaseContext(); ctx_ = nullptr; return false; }
        if (!apply(t, err)) { shut(); return false; }
        rate_ = t.sampleRate;
        if (dev_.out(kSetTransceiverMode, 2, 0) < 0) { DIAG_ERROR(217296, "The HackRF did not accept the command to start transmitting, so the transmitter is closed again."); err = "the HackRF would not switch to transmit"; shut(); return false; }
        transmitting_ = true;
        return true;
    }

    bool write(const cf32* x, size_t n, std::string& err) override {
        if (!transmitting_) { DIAG_ERROR(933359, "The HackRF was asked to send samples while it is not transmitting, so nothing is sent."); err = "the HackRF is not transmitting"; return false; }
        std::vector<int8_t> buf;
        size_t i = 0;
        while (i < n) {
            const size_t m = std::min(n - i, (size_t)kTransferBytes / 2);
            buf.resize(m * 2);
            hackrfTxPack(x + i, m, buf.data());
            size_t sent = 0;
            while (sent < buf.size()) {
                int got = 0;
                const int r = libusb_bulk_transfer(dev_.h, kTxEndpoint, reinterpret_cast<unsigned char*>(buf.data()) + sent, (int)(buf.size() - sent), &got, 1000);
                if (r == LIBUSB_ERROR_NO_DEVICE) { DIAG_ERROR(656212, "The HackRF was unplugged during transmit, so sending stops."); err = "the HackRF was unplugged"; return false; }
                if (r != 0 && r != LIBUSB_ERROR_TIMEOUT) { DIAG_ERROR(225184, "Sending samples to the HackRF failed (%s), so sending stops.", native::usbErrorText(r).c_str()); err = std::string("sending samples to the HackRF failed: ") + native::usbErrorText(r); return false; }
                if (r == LIBUSB_ERROR_TIMEOUT && got == 0 && ++stalls_ > 5) { DIAG_ERROR(602774, "The HackRF took no transmit samples for several tries in a row, so sending stops."); err = "the HackRF stopped taking samples"; return false; }
                if (got > 0) stalls_ = 0;
                sent += (size_t)got;
            }
            i += m;
        }
        return true;
    }

    bool retune(const TxTune& t, std::string& err) override { return dev_.h ? apply(t, err) : false; }

    void close() override { if (dev_.h || ctx_) shut(); }
    double sampleRate() const override { return rate_; }
    std::string name() const override { return "HackRF"; }

private:
    bool openDevice(std::string& err) {
        if (usbFdPlatform()) return openHackrfFromFd(ctx_, serial_, dev_, err);
        libusb_device** list = nullptr;
        const ssize_t n = libusb_get_device_list(ctx_, &list);
        if (n < 0) { err = std::string("device list: ") + libusb_error_name((int)n); return false; }
        bool found = false;
        std::string lastErr = "no HackRF found";
        for (ssize_t i = 0; i < n && !found; i++) {
            libusb_device_descriptor d{};
            if (libusb_get_device_descriptor(list[i], &d) != 0 || !isHackrf(d)) continue;
            if (!serial_.empty()) {
                libusb_device_handle* probe = nullptr;
                const int r = libusb_open(list[i], &probe);
                if (r != 0) { lastErr = "open: " + native::usbErrorText(r); continue; }
                const std::string sn = serialOf(probe, d);
                libusb_close(probe);
                if (sn.size() < serial_.size() || sn.compare(sn.size() - serial_.size(), serial_.size(), serial_) != 0) continue;
            }
            std::string e;
            if (dev_.open(list[i], e)) found = true; else lastErr = e;
        }
        libusb_free_device_list(list, 1);
        if (!found) err = lastErr;
        return found;
    }

    // Sample rate, filter, frequency, gains for transmitting, as hackrfTxPlan (tx_control.h) works them out. The frequency goes to the radio as asked:
    // when its firmware refuses it (the stall comes back as LIBUSB_ERROR_PIPE) that is what the message says.
    struct Ops : TxHwOps {
        Handle& dev; const TxTune& t;
        Ops(Handle& d, const TxTune& tt) : dev(d), t(tt) {}
        bool setRate(const TxHwPlan& p, std::string& err) override {
            uint8_t d[8]; le32(d, p.rateNum); le32(d + 4, p.rateDiv);
            const int r = dev.out(kSampleRateSet, 0, 0, d, sizeof d);
            if (r < 0) { err = "the HackRF refused the sample rate " + std::to_string(p.rateHz / 1e6) + " Msps (" + libusb_error_name(r) + ")"; return false; }
            return true;
        }
        bool setFilter(double hz, std::string& err) override {
            const uint32_t bw = (uint32_t)hz;
            const int r = dev.out(kBasebandFilterSet, (uint16_t)(bw & 0xffff), (uint16_t)(bw >> 16));
            if (r < 0) { err = std::string("the HackRF refused the filter width (") + libusb_error_name(r) + ")"; return false; }
            return true;
        }
        bool setFrequency(double hz, std::string& err) override {
            const uint64_t f = (uint64_t)hz;
            uint8_t d[8]; le32(d, (uint32_t)(f / 1000000)); le32(d + 4, (uint32_t)(f % 1000000));
            const int r = dev.out(kSetFreq, 0, 0, d, sizeof d);
            if (r < 0) {
                char b[200];
                snprintf(b, sizeof b, "the HackRF refused the frequency %.6g MHz (%s): its firmware tunes only what the radio's synthesiser can make", txRadioHz(t) / 1e6, r == LIBUSB_ERROR_PIPE ? "the radio answered with an error" : libusb_error_name(r));
                err = b;
                return false;
            }
            return true;
        }
        bool setGain(const std::string&, double db, std::string& err) override {
            uint8_t ok = 0;
            const int r = dev.in(kSetTxvgaGain, 0, (uint16_t)db, &ok, 1);
            if (r < 0 || !ok) { err = "the HackRF refused the TX gain"; return false; }
            return true;
        }
        bool setAmp(bool on, std::string& err) override {
            const int r = dev.out(kAmpEnable, on ? 1 : 0, 0);
            if (r < 0) { err = "the HackRF refused the amplifier setting"; return false; }
            return true;
        }
    };
    bool apply(const TxTune& t, std::string& err) {
        Ops ops(dev_, t);
        return txHwApply(hackrfTxPlan(t), ops, true, err);
    }

    void shut() {
        if (dev_.h) {
            dev_.out(kSetTransceiverMode, 0, 0);   // transmitter off, whatever else happens
            dev_.out(kAmpEnable, 0, 0);            // and the amplifier back off
        }
        transmitting_ = false;
        dev_.close();
        if (ctx_) { releaseContext(); ctx_ = nullptr; }
    }

    std::string serial_;
    libusb_context* ctx_ = nullptr;
    Handle dev_;
    double rate_ = 0;
    bool transmitting_ = false;
    int stalls_ = 0;
};

} // namespace



#ifdef __EMSCRIPTEN__
// Browser build: libusb's WebUSB back end answers only on a worker thread (each call is passed to the page's main thread and
// waits there for a JavaScript promise), so the main thread may neither call libusb nor wait for a thread that does: the page
// would hang. Every USB step of the HackRF (open, settings, close) therefore runs, in order, on one worker of its own, and
// start / retune / stop only queue the step and return. A start that fails is reported through statusNote(). The same wrapper
// serves every USB radio of the browser build (webUsbWorkerSource: the RTL-SDR and the other native drivers, source.cpp).
namespace {
class UsbWorker {
public:
    static UsbWorker& get() { static UsbWorker* w = new UsbWorker(); return *w; }   // never destroyed: the page just closes
    void post(std::function<void()> f) {
        { std::lock_guard<std::mutex> lk(mu_); q_.push_back(std::move(f)); }
        cv_.notify_one();
    }
private:
    UsbWorker() { std::thread([this] { run(); }).detach(); }
    void run() {
        for (;;) {
            std::function<void()> f;
            { std::unique_lock<std::mutex> lk(mu_); cv_.wait(lk, [this] { return !q_.empty(); }); f = std::move(q_.front()); q_.erase(q_.begin()); }
            f();
        }
    }
    std::mutex mu_;
    std::condition_variable cv_;
    std::vector<std::function<void()>> q_;
};

class WebUsbSource : public IqSource {
public:
    explicit WebUsbSource(std::shared_ptr<IqSource> inner) : inner_(std::move(inner)), st_(std::make_shared<State>()) {}
    ~WebUsbSource() override { stop(); }
    bool start(const TuneSettings& s, IqRing& ring, std::string& err) override {
        (void)err;
        rate_ = s.sampleRate;
        { std::lock_guard<std::mutex> lk(st_->mu); st_->note = "opening the radio..."; }
        auto in = inner_; auto st = st_; IqRing* r = &ring;
        UsbWorker::get().post([in, st, s, r] {
            std::string e;
            const bool ok = in->start(s, *r, e);
            std::lock_guard<std::mutex> lk(st->mu);
            st->note = ok ? std::string() : "the radio did not start: " + (e.empty() ? std::string("no reason given") : e);
        });
        return true;   // the result comes later (statusNote)
    }
    void stop() override {
        auto in = inner_;
        UsbWorker::get().post([in] { in->stop(); });   // the worker keeps the driver alive until it is closed
    }
    bool retune(const TuneSettings& s, std::string& err) override {
        (void)err;
        rate_ = s.sampleRate;
        auto in = inner_; auto st = st_;
        UsbWorker::get().post([in, st, s] {
            std::string e;
            if (!in->retune(s, e) && !e.empty()) { std::lock_guard<std::mutex> lk(st->mu); st->note = "radio: " + e; }
        });
        return true;
    }
    double sampleRate() const override { return rate_; }
    bool realtimeHardware() const override { return true; }
    std::string statusNote() const override {
        { std::lock_guard<std::mutex> lk(st_->mu); if (!st_->note.empty()) return st_->note; }
        return inner_->statusNote();
    }
private:
    struct State { mutable std::mutex mu; std::string note; };
    std::shared_ptr<IqSource> inner_;
    std::shared_ptr<State> st_;
    double rate_ = 0;
};
}  // namespace
std::unique_ptr<IqSource> webUsbWorkerSource(std::unique_ptr<IqSource> inner) {
    if (!inner) return nullptr;
    return std::make_unique<WebUsbSource>(std::shared_ptr<IqSource>(std::move(inner)));
}
std::unique_ptr<IqSource> makeUsbHackrfSource(const std::string& serial) { return webUsbWorkerSource(std::make_unique<UsbHackrf>(serial)); }
#else
std::unique_ptr<IqSource> makeUsbHackrfSource(const std::string& serial) { return std::make_unique<UsbHackrf>(serial); }
#endif

#ifdef __EMSCRIPTEN__
// Browser: the transmit side of the USB worker (see WebUsbSource). open() and close() come from the page's main thread, which may neither
// call libusb nor wait for it: they are queued on the worker and return. The samples are written by the transmit thread itself (libusb works
// on any worker): it waits until the radio is open, and a failed open is its error.
namespace {
class WebTxSink : public TxSink {
public:
    explicit WebTxSink(std::shared_ptr<TxSink> in) : in_(std::move(in)), st_(std::make_shared<St>()) {}
    ~WebTxSink() override { close(); }
    bool open(const TxTune& t, std::string& err) override {
        (void)err;
        rate_ = t.sampleRate;
        { std::lock_guard<std::mutex> lk(st_->mu); st_->state = 0; st_->err.clear(); }
        auto in = in_; auto st = st_;
        UsbWorker::get().post([in, st, t] {
            std::string e;
            const bool ok = in->open(t, e);
            { std::lock_guard<std::mutex> lk(st->mu); st->state = ok ? 1 : 2; st->err = e.empty() ? "the radio did not start transmitting" : e; }
            st->cv.notify_all();
        });
        return true;   // the result reaches the first write
    }
    bool write(const cf32* x, size_t n, std::string& err) override {
        if (!ready(err)) return false;
        return in_->write(x, n, err);
    }
    bool retune(const TxTune& t, std::string& err) override {
        if (emscripten_is_main_runtime_thread()) {   // from the page: queued (the answer is not waited for)
            auto in = in_;
            UsbWorker::get().post([in, t] { std::string e; in->retune(t, e); });
            return true;
        }
        if (!ready(err)) return false;
        return in_->retune(t, err);
    }
    void close() override {
        if (!in_) return;
        auto in = in_;
        UsbWorker::get().post([in] { in->close(); });
        std::lock_guard<std::mutex> lk(st_->mu);
        st_->state = 3;
    }
    double sampleRate() const override { const double r = in_->sampleRate(); return r > 0 ? r : rate_; }
    bool realtime() const override { return in_->realtime(); }
    bool fullDuplex() const override { return in_->fullDuplex(); }
    std::string name() const override { return in_->name(); }
    bool takesIq() const override { return in_->takesIq(); }
private:
    struct St { std::mutex mu; std::condition_variable cv; int state = 0; std::string err; };   // 0 opening, 1 open, 2 failed, 3 closed
    bool ready(std::string& err) {
        if (emscripten_is_main_runtime_thread()) { err = "the page cannot wait for the radio"; return false; }
        std::unique_lock<std::mutex> lk(st_->mu);
        st_->cv.wait_for(lk, std::chrono::seconds(15), [this] { return st_->state != 0; });
        if (st_->state == 1) return true;
        err = st_->state == 0 ? "the radio did not answer within 15 s" : st_->state == 3 ? "the transmitter was closed" : st_->err;
        return false;
    }
    std::shared_ptr<TxSink> in_;
    std::shared_ptr<St> st_;
    double rate_ = 0;
};
}  // namespace
std::unique_ptr<TxSink> webUsbWorkerTxSink(std::unique_ptr<TxSink> inner) {
    if (!inner) return nullptr;
    return std::make_unique<WebTxSink>(std::shared_ptr<TxSink>(std::move(inner)));
}
std::unique_ptr<TxSink> makeUsbHackrfTxSink(const std::string& serial) { return webUsbWorkerTxSink(std::make_unique<UsbHackrfTx>(serial)); }
#else
std::unique_ptr<TxSink> makeUsbHackrfTxSink(const std::string& serial) { return std::make_unique<UsbHackrfTx>(serial); }
#endif

// Is a USB device of this vendor plugged in (a radio whose own driver is missing is still on the bus)?
bool usbVendorPresent(uint16_t vid) {
    if (usbFdPlatform()) { for (const auto& r : usbFdList()) if (r.vid == vid) return true; return false; }
    std::string err;
    libusb_context* ctx = acquireContext(err);
    if (!ctx) return false;
    libusb_device** list = nullptr;
    const ssize_t n = libusb_get_device_list(ctx, &list);
    bool found = false;
    for (ssize_t i = 0; i < n && !found; i++) {
        libusb_device_descriptor d{};
        if (libusb_get_device_descriptor(list[i], &d) == 0 && d.idVendor == vid) found = true;
    }
    if (n >= 0) libusb_free_device_list(list, 1);
    return found;
}

// The same for one product (vid and pid): the LimeSDR Mini shares FTDI's vendor id with every serial adapter
bool usbDevicePresent(uint16_t vid, uint16_t pid) {
    if (usbFdPlatform()) { for (const auto& r : usbFdList()) if (r.vid == vid && r.pid == pid) return true; return false; }
    std::string err;
    libusb_context* ctx = acquireContext(err);
    if (!ctx) return false;
    libusb_device** list = nullptr;
    const ssize_t n = libusb_get_device_list(ctx, &list);
    bool found = false;
    for (ssize_t i = 0; i < n && !found; i++) {
        libusb_device_descriptor d{};
        if (libusb_get_device_descriptor(list[i], &d) == 0 && d.idVendor == vid && d.idProduct == pid) found = true;
    }
    if (n >= 0) libusb_free_device_list(list, 1);
    return found;
}

// Every device on the bus in one pass (Help > Hardware, usb_diag.cpp usbRadiosPresent): f(vid, pid, openError). A device tryOpen(vid, pid)
// accepts is opened for a moment and closed: openError is libusb's error, 0 when it opened (Windows: LIBUSB_ERROR_NOT_SUPPORTED means no
// WinUSB driver). Not tried: openError 1.
void usbForEachDevice(const std::function<void(uint16_t, uint16_t, int)>& f, const std::function<bool(uint16_t, uint16_t)>& tryOpen) {
#ifdef __EMSCRIPTEN__
    if (emscripten_is_main_runtime_thread()) return;   // the browser: libusb works from worker threads only (driver hints have no meaning there)
#endif
    if (usbFdPlatform()) { for (const auto& r : usbFdList()) f(r.vid, r.pid, 1); return; }
    std::string err;
    libusb_context* ctx = acquireContext(err);
    if (!ctx) return;
    libusb_device** list = nullptr;
    const ssize_t n = libusb_get_device_list(ctx, &list);
    for (ssize_t i = 0; i < n; i++) {
        libusb_device_descriptor d{};
        if (libusb_get_device_descriptor(list[i], &d) != 0) continue;
        int openError = 1;
        if (tryOpen && tryOpen(d.idVendor, d.idProduct)) {
            libusb_device_handle* h = nullptr;
            openError = libusb_open(list[i], &h);
            if (openError == 0 && h) libusb_close(h);
        }
        f(d.idVendor, d.idProduct, openError);
    }
    if (n >= 0) libusb_free_device_list(list, 1);
}

// Android: the entry of one HackRF the app handed over (h: wrapped for a moment to ask its board; null: named by `why`)
static DeviceInfo hackrfFdEntry(libusb_device_handle* h, const std::string& serial, const std::string& why) {
    DeviceInfo info;
    info.kind = DeviceInfo::HackRF;
    info.board = "HackRF";
    info.serial = serial;
    if (h) {
        uint8_t id = 0xff;
        if (libusb_control_transfer(h, kIn, kBoardIdRead, 0, 0, &id, 1, kControlTimeoutMs) == 1) {
            info.board = boardName(id); info.hasBiasTee = boardHasBiasTee(id);
            hackrfBoardRange(id, info.minFreqHz, info.maxFreqHz);
        }
    } else if (!why.empty()) info.board = "HackRF (" + why + ")";
    const std::string tail = info.serial.size() > 8 ? info.serial.substr(info.serial.size() - 8) : info.serial;
    info.name = info.board + (tail.empty() ? std::string() : " (" + tail + ")");
    info.settings = {ppmSetting(0.1), hackrfFilterSetting()};
    info.minRateHz = 2e6; info.maxRateHz = 20e6;
    return info;
}

std::vector<DeviceInfo> listUsbHackrfDevices(std::string& err) {
    std::vector<DeviceInfo> out;
    libusb_context* ctx = acquireContext(err);
    if (!ctx) return out;
    if (usbFdPlatform()) {
#ifdef DECT2_HACKRF_FD
        for (const UsbFdRadio& r : usbFdList("hackrf")) {
            libusb_device_handle* h = nullptr;
            const int rc = libusb_wrap_sys_device(ctx, (intptr_t)r.fd, &h);
            if (rc != 0) { h = nullptr; if (err.empty()) err = "HackRF: " + usbFdErrorText(rc); }
            out.push_back(hackrfFdEntry(h, r.serial, rc != 0 ? std::string(libusb_error_name(rc)) : std::string()));
            if (h) libusb_close(h);   // the descriptor stays open (the app's)
        }
#else
        for (const UsbFdRadio& r : usbFdList("hackrf")) out.push_back(hackrfFdEntry(nullptr, r.serial, "libusb too old"));
#endif
        releaseContext();
        return out;
    }
    libusb_device** list = nullptr;
    const ssize_t n = libusb_get_device_list(ctx, &list);
    for (ssize_t i = 0; i < n; i++) {
        libusb_device_descriptor d{};
        if (libusb_get_device_descriptor(list[i], &d) != 0 || !isHackrf(d)) continue;
        DeviceInfo info;
        info.kind = DeviceInfo::HackRF;
        info.board = "HackRF";
        libusb_device_handle* h = nullptr;
        const int r = libusb_open(list[i], &h);
        if (r == 0) {
            info.serial = serialOf(h, d);
            uint8_t id = 0xff;
            if (libusb_control_transfer(h, kIn, kBoardIdRead, 0, 0, &id, 1, kControlTimeoutMs) == 1) {
                info.board = boardName(id); info.hasBiasTee = boardHasBiasTee(id);
                hackrfBoardRange(id, info.minFreqHz, info.maxFreqHz);
            }
            libusb_close(h);
        } else {   // listed all the same, named by the cause; the log and the scan error say what to do
            info.board = std::string("HackRF (") + libusb_error_name(r) + ")";
            const std::string why = "HackRF: cannot open it: " + native::usbErrorText(r);
            fprintf(stderr, "%s\n", why.c_str());
            fflush(stderr);
            if (err.empty()) err = why;
        }
        const std::string tail = info.serial.size() > 8 ? info.serial.substr(info.serial.size() - 8) : info.serial;
        info.name = info.board + (tail.empty() ? std::string() : " (" + tail + ")");
        info.settings = {ppmSetting(0.1), hackrfFilterSetting()};   // amplifier and antenna power have their own controls
        info.canTransmit = true;             // OnAir's own USB driver has a transmit path (see UsbHackrfTx); the libhackrf fallback has none
        info.txChannels = 1;                 // one SMA output
        info.txMinRateHz = 2e6; info.txMaxRateHz = 20e6;
        info.txGainMinDb = 0; info.txGainMaxDb = 47;
        info.txGainNote = "TX VGA 0 to 47 dB; the +14 dB amplifier has its own switch";
        out.push_back(info);
    }
    if (n >= 0) libusb_free_device_list(list, 1);
    releaseContext();
    return out;
}

} // namespace dect2

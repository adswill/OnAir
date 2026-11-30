// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Shortwave through the real path: the synthetic HF slice (AM + RTTY + CW + BPSK31, shortwave_gen.h) goes into ShortwaveReceiver exactly as the
// engine feeds it, the buttons are pressed, and the real decoders (HF digital RTTY, CW skimmer, PSK) produce the text.
// Checked: each decoder alone at an offset with a carrier offset and noise, three decoders in parallel on one channel, a lower sideband
// decoder (the capture mirrored), following a retune (a small move keeps decoding; a jump away and back resumes), stopping, Auto, the log,
// the listening side (the general receiver still hears the AM station), and that a narrow capture is reported rather than crashing.
#include "dect2/shortwave/shortwave_rx.h"
#include "dect2/shortwave/shortwave_tel.h"
#include "dect2/shortwave/shortwave_gen.h"
#include "dect2/hfdig/hfdig_rtty.h"
#include "dect2/hfdig/hfdig_gen.h"
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>
using namespace dect2;
using namespace dect2::swr;
#include "../common/test_util.h"

namespace {

constexpr double kRate = 480000;
const double kDialIn = -shortwaveTuning().tuneOffsetHz;      // the dial in the samples
constexpr double kMarker = kSwSynthRttyCentreHz;             // the channel marker, from the dial

struct Rig {
    ShortwaveReceiver rx;
    std::unique_ptr<ModeSynth> syn;
    std::vector<cf32> buf = std::vector<cf32>(32768);
    bool conj = false;
    double t = 0;
    Rig(const SynthConfig& sc, double rate = kRate) {
        rx.setSilent(true);
        rx.configure(rate);
        syn = makeShortwaveSynth(sc, rate);
        rx.setSignalOffset(kDialIn);
        rx.setChannelOffsetHz(kMarker);
        rx.setDemod(GenUsb);
    }
    void run(double sec) {
        const size_t blocks = (size_t)(sec * kRate / buf.size());
        for (size_t b = 0; b < blocks; b++) {
            syn->generate(buf.data(), buf.size());
            if (conj) for (auto& s : buf) s = std::conj(s);
            rx.feed(buf.data(), buf.size());
            t += (double)buf.size() / kRate;
        }
    }
    ShortwaveTelemetry tel() {
        ShortwaveTelemetry out;
        rx.telemetry(out, 0);
        return out;
    }
    SwDecoderStatus dec(Dec d) {
        for (const auto& s : tel().decoders) if (s.id == (int)d) return s;
        return SwDecoderStatus();
    }
};

SynthConfig cfg(int which, double snr = 30, double cfo = 0) {
    SynthConfig sc;
    sc.mode = 214; sc.snrDb = snr; sc.cfoHz = cfo; sc.modeOpt[0] = which;
    return sc;
}
// Weather RTTY as DDK9 sends it (#506): 50 baud, 450 Hz shift, upper sideband; the signal centre is at the marker plus awayHz
std::unique_ptr<ModeSynth> rtty50x450(double snr, double awayHz, bool reverse = false) {
    SynthConfig rc = cfg(0, snr);
    rc.cfoHz = (kSwSynthRttyCentreHz - 1360.0) + awayHz;
    rc.modeOpt[0] = 0;
    return makeHfdigSynthFromAudio(makeRttyTxAudio("", 1, 3, reverse, 1360.0 - 225.0), rc, kRate);
}
bool has(const std::string& s, const std::string& what) { return s.find(what) != std::string::npos; }

}  // namespace

int main() {
    // ---- the mode's tuning is registered
    {
        const ModeTuning mt = shortwaveTuning();
        CHECK(mt.stdMode == 214 && std::string(mt.id) == "shortwave", "tuning");
        CHECK(modeTuning(214) && modeTuningById("shortwave") && modeTuningById("shortwave")->stdMode == 214, "registered");
        CHECK(makeModeSynth(214, cfg(0), kRate) != nullptr, "the engine finds the test signal");
    }

    // ---- RTTY alone, with a carrier offset and noise
    {
        Rig r(cfg(2, 22, 140));   // the whole slice 140 Hz off; the marker (set for the nominal place) is 140 Hz away from the signal centre
        CHECK(r.rx.startDecoder(Dec::Rtty), "start RTTY");
        r.run(26);
        const SwDecoderStatus s = r.dec(Dec::Rtty);
        printf("  RTTY: %s | %.60s\n", s.status.c_str(), s.text.c_str());
        CHECK(has(s.text, "CQ CQ DE ONAIR"), "RTTY text with a 140 Hz offset and noise: '%s'", s.text.c_str());
        CHECK(s.valid && s.chars > 30, "RTTY valid %d chars %llu", s.valid, (unsigned long long)s.chars);
        CHECK(r.dec(Dec::Cw).id == 0 && r.tel().decoders.size() == 1, "only the pressed decoder runs");
    }

    // ---- three decoders at once on the same channel (the CW carrier sits on the marker; RTTY and PSK within the passband)
    {
        Rig r(cfg(0, 28));
        r.rx.startDecoder(Dec::Rtty);
        r.rx.startDecoder(Dec::Cw);
        r.rx.startDecoder(Dec::Psk);
        r.run(30);
        const ShortwaveTelemetry t = r.tel();
        CHECK(t.decoders.size() == 3, "three decoders reported: %zu", t.decoders.size());
        const SwDecoderStatus rt = r.dec(Dec::Rtty), cw = r.dec(Dec::Cw), ps = r.dec(Dec::Psk);
        printf("  parallel: RTTY '%.40s' | CW '%.40s' | PSK '%.40s'\n", rt.text.c_str(), cw.text.c_str(), ps.text.c_str());
        CHECK(has(rt.text, "CQ CQ DE ONAIR"), "parallel RTTY: '%s'", rt.text.c_str());
        CHECK(has(cw.text, "DE ONAIR"), "parallel CW: '%s'", cw.text.c_str());
        CHECK(has(ps.text, "LY2ABC"), "parallel PSK: '%s'", ps.text.c_str());
        // the listening side is untouched: the general receiver tracks its channel (the USB channel sits under the decoder's pitch)
        CHECK(t.general.rate > 0 && t.general.demod == GenUsb, "general receiver reports (rate %.0f demod %d)", t.general.rate, t.general.demod);
        CHECK(std::fabs(t.channelOffsetHz - (kDialIn + kMarker)) < 1e-6, "channel offset %.1f", t.channelOffsetHz);
        // stop one: the others keep their text and keep running
        r.rx.stopDecoder(Dec::Cw);
        const std::string psBefore = r.dec(Dec::Psk).text;
        r.run(3);
        CHECK(r.tel().decoders.size() == 2 && r.dec(Dec::Cw).id == 0, "CW gone from the list");
        CHECK(r.dec(Dec::Psk).text.size() >= psBefore.size(), "PSK keeps running");
        r.rx.stopAllDecoders();
        r.run(0.5);
        CHECK(r.tel().decoders.empty(), "None stops all");
    }

    // ---- PSK alone at its own offset (the marker on the RTTY centre, the PSK signal 1.6 kHz above it)
    {
        Rig r(cfg(4, 28));
        r.rx.startDecoder(Dec::Psk);
        r.run(14);
        const SwDecoderStatus ps = r.dec(Dec::Psk);
        CHECK(has(ps.text, "CQ CQ DE LY2ABC"), "PSK alone: '%s'", ps.text.c_str());
    }

    // ---- CW alone: the skimmer decodes the carrier on the marker
    {
        Rig r(cfg(3, 28));
        r.rx.startDecoder(Dec::Cw);
        r.run(12);
        const SwDecoderStatus cw = r.dec(Dec::Cw);
        CHECK(has(cw.text, "DE ONAIR ONAIR"), "CW alone: '%s'", cw.text.c_str());
    }

    // ---- follow a retune: a small move keeps decoding; a jump away and back resumes
    {
        Rig r(cfg(2, 30));
        r.rx.startDecoder(Dec::Rtty);
        r.run(14);
        const std::string before = r.dec(Dec::Rtty).text;
        CHECK(has(before, "CQ CQ"), "decoding before the retune: '%s'", before.c_str());
        r.rx.setChannelOffsetHz(kMarker + 60);    // 60 Hz: the same signal, the decoder follows without being restarted
        r.run(14);
        const std::string small = r.dec(Dec::Rtty).text;
        CHECK(small.size() > before.size() && has(small, before.substr(0, 12)), "kept the text and kept decoding after +60 Hz (%zu -> %zu)", before.size(), small.size());
        r.rx.setChannelOffsetHz(kMarker + 150000);   // a long way off: nothing there
        r.run(4);
        CHECK(r.rx.decoderActive(Dec::Rtty), "the decoder stays on while tuned away");
        const size_t away = r.dec(Dec::Rtty).chars;
        r.run(6);
        CHECK(r.dec(Dec::Rtty).chars <= away + 3, "nothing new decoded on an empty channel (%llu -> %llu)", (unsigned long long)away, (unsigned long long)r.dec(Dec::Rtty).chars);
        r.rx.setChannelOffsetHz(kMarker);
        r.run(16);
        const size_t back = r.dec(Dec::Rtty).chars;
        CHECK(back > away + 20, "decoding again after tuning back (%llu -> %llu)", (unsigned long long)away, (unsigned long long)back);
    }

    // ---- lower sideband: the capture is mirrored for the decoder (a BPSK carrier is symmetric, so this proves the mirror, the offsets and the dial arithmetic; RTTY finds a reversed polarity by itself)
    {
        auto run = [&](bool lsbOption) {
            Rig r(cfg(4, 28));
            r.conj = true;                                  // an LSB transmission: the whole spectrum mirrored, the dial at +20 kHz
            r.rx.setSignalOffset(-kDialIn);
            r.rx.setChannelOffsetHz(-kSwSynthPskHz);
            Opts o;
            o.sideband = lsbOption ? -1 : 0;
            r.rx.setDecoderOpts(Dec::Psk, o);
            r.rx.startDecoder(Dec::Psk);
            r.run(14);
            return r.dec(Dec::Psk).text;
        };
        const std::string with = run(true);
        CHECK(has(with, "CQ CQ DE LY2ABC"), "LSB PSK31 with the lower sideband option: '%s'", with.c_str());
    }

    // ---- fixed RTTY settings (Advanced) decode too
    {
        Rig r(cfg(2, 30));
        Opts o;
        o.rttyBaud = 0; o.rttyShift = 0;   // 45.45 baud, 170 Hz
        r.rx.setDecoderOpts(Dec::Rtty, o);
        r.rx.startDecoder(Dec::Rtty);
        r.run(22);
        CHECK(has(r.dec(Dec::Rtty).text, "CQ CQ DE ONAIR"), "fixed 45.45/170: '%s'", r.dec(Dec::Rtty).text.c_str());
        Opts wrong;
        wrong.rttyBaud = 2; wrong.rttyShift = 4;   // 75 baud, 850 Hz: wrong for this signal
        Rig w(cfg(2, 30));
        w.rx.setDecoderOpts(Dec::Rtty, wrong);
        w.rx.startDecoder(Dec::Rtty);
        w.run(22);
        CHECK(!has(w.dec(Dec::Rtty).text, "CQ CQ DE ONAIR"), "wrong fixed settings do not decode");
    }

    // ---- 50 baud / 450 Hz RTTY (the weather stations): Auto, fixed settings and fixed settings with the marker off the signal (#506)
    for (int variant = 0; variant < 4; variant++) {
        const bool manual = variant & 1;
        const double away = variant & 2 ? 700 : 0;
        Rig r(cfg(2, 30));
        r.syn = rtty50x450(30, away);
        if (manual) { Opts o; o.rttyBaud = 1; o.rttyShift = 3; r.rx.setDecoderOpts(Dec::Rtty, o); }
        r.rx.startDecoder(Dec::Rtty);
        r.run(manual ? 22 : 40);
        const SwDecoderStatus s = r.dec(Dec::Rtty);
        printf("  RTTY 50/450 %s, signal %.0f Hz from the marker: %s | %.50s\n", manual ? "fixed" : "Auto", away, s.status.c_str(), s.text.c_str());
        CHECK(has(s.text, "CQ CQ DE ONAIR"), "50 baud / 450 Hz %s, %.0f Hz off the marker: '%s' (%s)", manual ? "fixed" : "Auto", away, s.text.c_str(), s.status.c_str());
    }

    // ---- the same weather RTTY with the tones the other way round (#506): Auto finds the polarity, fixed settings need Reverse
    for (int variant = 0; variant < 2; variant++) {
        const bool manual = variant == 1;
        Rig r(cfg(2, 30));
        r.syn = rtty50x450(30, 0, true);
        if (manual) { Opts o; o.rttyBaud = 1; o.rttyShift = 3; o.rttyReverse = true; r.rx.setDecoderOpts(Dec::Rtty, o); }
        r.rx.startDecoder(Dec::Rtty);
        r.run(manual ? 22 : 40);
        const SwDecoderStatus s = r.dec(Dec::Rtty);
        CHECK(has(s.text, "CQ CQ DE ONAIR"), "50 baud / 450 Hz reversed, %s: '%s' (%s)", manual ? "fixed + Reverse" : "Auto", s.text.c_str(), s.status.c_str());
    }

    // ---- 50 baud / 85 Hz RTTY (DWD on 147.3 kHz, #539): chosen by hand, the marker on the signal and 300 Hz off it
    for (int away : {0, 300}) {
        Rig r(cfg(2, 30));
        SynthConfig rc = cfg(0, 30);
        rc.cfoHz = (kSwSynthRttyCentreHz - 1360.0) + away;
        r.syn = makeHfdigSynthFromAudio(makeRttyTxAudio("", 1, 5, false, 1360.0 - 42.5), rc, kRate);
        Opts o; o.rttyBaud = 1; o.rttyShift = 5; r.rx.setDecoderOpts(Dec::Rtty, o);
        r.rx.startDecoder(Dec::Rtty);
        r.run(22);
        const SwDecoderStatus s = r.dec(Dec::Rtty);
        printf("  RTTY 50/85 fixed, signal %d Hz from the marker: %s | %.50s\n", away, s.status.c_str(), s.text.c_str());
        CHECK(has(s.text, "CQ CQ DE ONAIR"), "50 baud / 85 Hz fixed, %d Hz off the marker: '%s' (%s)", away, s.text.c_str(), s.status.c_str());
    }

    // ---- Auto finds the text decoder that works
    {
        Rig r(cfg(2, 30));
        r.rx.setAuto(true);
        r.run(30);
        const ShortwaveTelemetry t = r.tel();
        printf("  Auto: phase %d pick %d after %.1f s\n", t.autoPhase, t.autoPick, t.autoSec);
        CHECK(t.autoPhase == 2 && t.autoPick == (int)Dec::Rtty, "Auto picked RTTY (phase %d pick %d)", t.autoPhase, t.autoPick);
        CHECK(r.rx.decoderActive(Dec::Rtty), "the pick keeps running");
        CHECK(!r.rx.decoderActive(Dec::Psk) && !r.rx.decoderActive(Dec::Olivia) && !r.rx.decoderActive(Dec::Ale), "the others were stopped");
    }

    // ---- the text log and the saved text
    {
        const std::string dir = (std::filesystem::temp_directory_path() / "onair_sw_log_test").string();
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        std::filesystem::create_directories(dir);
        {   // the receiver is gone (its worker joined, the log closed) before the directory is deleted: Windows refuses to delete a file that is still open
        Rig r(cfg(2, 30));
        r.rx.startDecoder(Dec::Rtty);
        r.rx.setDecoderLog(Dec::Rtty, true, dir);
        r.run(20);
        const std::string path = r.rx.decoderLogPath(Dec::Rtty);
        CHECK(!path.empty() && std::filesystem::exists(path), "log file made: '%s'", path.c_str());
        std::stringstream ss;
        { std::ifstream f(path); ss << f.rdbuf(); }   // closed again at once: Windows will not delete a file that is still open
        CHECK(has(ss.str(), "CQ CQ DE ONAIR"), "the log holds the text: '%.80s'", ss.str().c_str());
        const std::string out = dir + "/saved.txt";
        std::string err;
        CHECK(r.rx.saveDecoderText(Dec::Rtty, out, &err) && std::filesystem::exists(out), "save text: %s", err.c_str());
        CHECK(!r.rx.saveDecoderText(Dec::Cw, dir + "/none.txt", &err), "nothing to save for a decoder that is not running");
        r.rx.clearDecoder(Dec::Rtty);
        r.run(0.5);
        CHECK(r.dec(Dec::Rtty).text.size() < 40, "clear empties the pane");
        }
        std::filesystem::remove_all(dir, ec);
    }

    // ---- the listening side: the AM station is heard by the general receiver while decoders run
    {
        Rig r(cfg(0, 30));
        r.rx.setDemod(GenAm);
        r.rx.setChannelOffsetHz(kSwSynthAmHz);
        r.rx.startDecoder(Dec::Rtty);   // started on the AM channel: nothing to decode there, listening is not disturbed
        r.run(6);
        const ShortwaveTelemetry t = r.tel();
        CHECK(t.general.demod == GenAm && t.general.squelchOpen && t.general.snrDb > 15, "AM station heard: demod %d open %d snr %.1f", t.general.demod, t.general.squelchOpen, t.general.snrDb);
        CHECK(std::fabs(t.general.chanOffsetHz - kSwSynthAmHz) < 1.0, "AM stays on its channel (no audio shift in AM): %.1f", t.general.chanOffsetHz);
        // switch to USB: the listening channel moves under the decoder's pitch
        r.rx.setDemod(GenUsb);
        r.rx.setChannelOffsetHz(kMarker);
        r.run(1);
        CHECK(std::fabs(r.tel().general.chanOffsetHz - (kMarker - 1500)) < 1.0, "USB listening follows the decoder pitch: %.1f", r.tel().general.chanOffsetHz);
    }

    // ---- a capture that is too narrow for a decoder is reported, not crashed on
    {
        ShortwaveReceiver rx;
        rx.setSilent(true);
        rx.configure(16000);
        rx.setSignalOffset(0);
        rx.startDecoder(Dec::Rtty);
        std::vector<cf32> z(16000, cf32(0.f, 0.f));
        for (int i = 0; i < 4; i++) rx.feed(z.data(), z.size());
        ShortwaveTelemetry t;
        CHECK(rx.telemetry(t, 0), "telemetry at 16 ksps");
        bool noted = false;
        for (const auto& s : t.decoders) if (s.id == (int)Dec::Rtty && !s.note.empty()) noted = true;
        CHECK(noted, "the too-narrow capture is reported in the decoder's note");
    }
    return testSummary("shortwave_path");
}

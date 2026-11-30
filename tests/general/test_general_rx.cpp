// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// General receiver: a tone through each demodulator comes out at the right audio frequency and level; the squelch closes on noise
// (auto and level), opens on a station; a channel off the dial is found by its offset; de-emphasis; WAV recording. No sound.
#include "dect2/general/general_gen.h"
#include "dect2/general/general_rx.h"
#include "dect2/general/general_tel.h"
#include "dect2/source/source.h"
#include <cmath>
#include <complex>
#include <cstring>
#include <cstdio>
#include <string>
#include <vector>
#include "dect2/common/mathconst.h"
using namespace dect2;
#include "../common/test_util.h"

using dect2::math::kPi;
constexpr double kRate = 2000000;

struct Run {
    std::vector<float> aud;
    GeneralTelemetry tel;
};

// demodulator d on a synthetic station modulated with modulation m (the receiver's channel at chanOff from the dial)
static Run run(int d, int m, double secs, double snr, bool quiet, double sigFromDial = 0, double chanOff = 0, double deemph = 0,
               bool sqAuto = true, bool sqOn = true, float sqDb = -60, double tone = 1000, double width = 0) {
    SynthConfig sc;
    sc.mode = 57; sc.snrDb = snr; sc.modeOpt[0] = m; sc.modeOpt[1] = quiet ? 1 : 0; sc.modeVal[0] = sigFromDial; sc.modeVal[1] = tone;
    auto syn = makeGeneralSynth(sc, kRate);
    GeneralReceiver r;
    r.configure(kRate);
    r.setSignalOffset(-generalTuning().tuneOffsetHz);
    r.setSilent(true);
    r.setDemod(d);
    r.setWidthHz(width > 0 ? width : generalDefaultWidth(d));
    r.setChannelOffsetHz(chanOff);
    r.setDeemphUs(deemph);
    r.setSquelch(sqOn, sqAuto, sqDb);
    Run out;
    r.setAudioTap([&](const float* x, size_t n) { out.aud.insert(out.aud.end(), x, x + n); });
    std::vector<cf32> buf(20000);
    uint64_t seq = 0;
    for (double t = 0; t < secs; t += buf.size() / kRate) {
        syn->generate(buf.data(), buf.size());
        r.feed(buf.data(), buf.size());
        GeneralTelemetry g;
        if (r.telemetry(g, seq)) { seq = g.seq; out.tel = g; }
    }
    return out;
}

// amplitude of the tone at f in the last half of the audio (correlation), and the strongest of a few candidates
static double toneAmp(const std::vector<float>& a, double f) {
    const size_t s = a.size() / 2;
    double re = 0, im = 0;
    for (size_t i = s; i < a.size(); i++) { const double w = 2 * kPi * f * (double)i / kGeneralAudioRate; re += a[i] * std::cos(w); im += a[i] * std::sin(w); }
    return 2 * std::sqrt(re * re + im * im) / (double)(a.size() - s);
}
static double rms(const std::vector<float>& a) {
    const size_t s = a.size() / 2;
    double p = 0;
    for (size_t i = s; i < a.size(); i++) p += (double)a[i] * a[i];
    return a.size() > s ? std::sqrt(p / (double)(a.size() - s)) : 0;
}

int main() {
    // edges and presets
    double lo, hi;
    generalFilterEdges(GenUsb, 2700, lo, hi); CHECK(lo == 300 && hi == 3000, "usb edges %g %g", lo, hi);
    generalFilterEdges(GenLsb, 2700, lo, hi); CHECK(lo == -3000 && hi == -300, "lsb edges %g %g", lo, hi);
    generalFilterEdges(GenNfm, 12500, lo, hi); CHECK(lo == -6250 && hi == 6250, "nfm edges");
    CHECK(generalClampWidth(GenCw, 1e6) == 704000 && generalClampWidth(GenUsb, 1e6) == 351700 && generalClampWidth(GenUsb, 10000) == 10000, "clamp");
    CHECK(generalDefaultWidth(GenUsb) == 2700 && generalDefaultWidth(GenCw) == 500, "defaults unchanged");
    CHECK(generalTuning().stdMode == 57 && std::fabs(generalTuning().defMhz - 145.5) < 1e-9, "tuning");

    struct Case { int d; double tone, amp; const char* name; };
    // the expected peaks: half scale at full deviation / depth, and the synth uses half of it (0.25); SSB and CW sit at 0.5 under the AGC
    const Case cases[] = {{GenNfm, 1000, 0.25, "NFM"}, {GenWfm, 1000, 0.25, "WFM"}, {GenAm, 1000, 0.25, "AM"},
                          {GenUsb, 1000, 0.5, "USB"}, {GenLsb, 1000, 0.5, "LSB"}, {GenCw, 700, 0.5, "CW"},
                          {GenDsb, 1000, 0.5, "DSB"}, {GenCwl, 700, 0.5, "CW-L"}};
    for (const Case& c : cases) {
        const Run r = run(c.d, c.d, 1.5, 30, false);
        const double a = toneAmp(r.aud, c.tone), aOff = toneAmp(r.aud, c.tone * 1.37), tot = rms(r.aud) * std::sqrt(2.0);
        printf("  %s: %zu samples, tone %.3f (want %.3f), off-tone %.4f, peak from rms %.3f, %s\n", c.name, r.aud.size(), a, c.amp, aOff, tot, generalSummary(r.tel).c_str());
        CHECK(r.aud.size() > 60000, "%s audio %zu", c.name, r.aud.size());
        CHECK(std::fabs(20 * std::log10(a / c.amp)) < 1.0, "%s level %.3f want %.3f", c.name, a, c.amp);
        CHECK(aOff < 0.1 * a, "%s off-tone %.4f", c.name, aOff);
        CHECK(tot < 1.3 * a, "%s distortion: rms peak %.3f vs tone %.3f", c.name, tot, a);
        CHECK(r.tel.squelchOpen && r.tel.dataValid && r.tel.snrDb > 15, "%s squelch %d snr %.1f", c.name, r.tel.squelchOpen, r.tel.snrDb);
    }

    // 4.4: a 10 kHz USB / LSB filter passes a 9 kHz tone, the default 2.7 kHz one does not
    for (int d : {GenUsb, GenLsb}) {
        const Run wide = run(d, d, 1.5, 30, false, 0, 0, 0, true, true, -60, 9000, 10000);
        const Run nar = run(d, d, 1.5, 30, false, 0, 0, 0, true, true, -60, 9000, 0);
        const double aW = toneAmp(wide.aud, 9000), aN = toneAmp(nar.aud, 9000);
        printf("  %s 9 kHz tone: 10 kHz filter %.3f, default filter %.4f\n", d == GenUsb ? "USB" : "LSB", aW, aN);
        CHECK(aW > 0.3 && aN < 0.1 * aW, "%s wide filter %.3f narrow %.4f", d == GenUsb ? "USB" : "LSB", aW, aN);
    }

    // 4.4: the channel rate follows the width (48 kHz up to a 22 kHz filter edge, then doubling), never above the input rate
    {
        for (int d = 0; d < GenDemodCount; d++) {
            double wlo, whi; generalWidthRange(d, wlo, whi);
            CHECK(generalChannelRate(d, generalDefaultWidth(d)) == (d == GenWfm ? 240000.0 : 48000.0), "default channel rate %d", d);
            for (double w : {wlo, generalDefaultWidth(d)}) CHECK(generalChannelRate(d, w, kRate) == (d == GenWfm ? 240000.0 : 48000.0), "narrow channel rate %d", d);
        }
        CHECK(generalChannelRate(GenUsb, 20000) == 48000 && generalChannelRate(GenUsb, 30000) == 96000 && generalChannelRate(GenUsb, 100000) == 384000, "usb ladder");
        CHECK(generalChannelRate(GenRaw, 44000) == 48000 && generalChannelRate(GenRaw, 60000) == 96000 && generalChannelRate(GenAm, 90000) == 192000, "raw / am ladder");
        CHECK(generalChannelRate(GenUsb, 300000, 200000) == 192000 && generalChannelRate(GenUsb, 300000, 30000) == 48000 && generalChannelRate(GenUsb, 1e9) == 768000, "caps");
        double h1, h2, l; generalWidthRange(GenUsb, l, h1, 100000); generalWidthRange(GenUsb, l, h2);
        CHECK(h1 == 43700, "range under a 100 kHz input %g", h1);
        CHECK(h2 == 352000 - 300, "range cap %g", h2);
    }
    // 4.4: a 30 kHz USB filter at a 96 kHz channel passes a 25 kHz tone and blocks a 40 kHz one; the rate follows the width while running
    {
        auto wideRun = [&](double tone, double width, double& chanRate, size_t& nWide, size_t& n48) {
            SynthConfig sc;
            sc.mode = 57; sc.snrDb = 30; sc.modeOpt[0] = GenUsb; sc.modeOpt[1] = 0; sc.modeVal[0] = 0; sc.modeVal[1] = tone;
            auto syn = makeGeneralSynth(sc, kRate);
            GeneralReceiver r;
            r.configure(kRate);
            r.setSignalOffset(-generalTuning().tuneOffsetHz);
            r.setSilent(true);
            r.setDemod(GenUsb);
            r.setWidthHz(width);
            std::vector<float> a;
            double rate = 0;
            r.setWideTap([&](const float* x, size_t n, double hz) { a.insert(a.end(), x, x + n); rate = hz; });
            r.setAudioTap([&](const float*, size_t n) { n48 += n; });
            n48 = 0;
            std::vector<cf32> buf(20000);
            uint64_t seq = 0; GeneralTelemetry g;
            for (double t = 0; t < 1.5; t += buf.size() / kRate) { syn->generate(buf.data(), buf.size()); r.feed(buf.data(), buf.size()); if (r.telemetry(g, seq)) seq = g.seq; }
            chanRate = rate; nWide = a.size();
            CHECK(g.demodRate == rate, "telemetry rate %g vs tap %g", g.demodRate, rate);
            const size_t s = a.size() / 2;
            double re = 0, im = 0;
            for (size_t i = s; i < a.size(); i++) { const double ph = 2 * kPi * tone * (double)i / rate; re += a[i] * std::cos(ph); im += a[i] * std::sin(ph); }
            return 2 * std::sqrt(re * re + im * im) / (double)(a.size() - s);
        };
        double r25, r40, r9; size_t nw25, nw40, nw9, n25, n40, n9;
        const double a25 = wideRun(25000, 30000, r25, nw25, n25), a40 = wideRun(40000, 30000, r40, nw40, n40), a9 = wideRun(9000, 2700, r9, nw9, n9);
        printf("  wide USB 30 kHz at %.0f Hz: 25 kHz tone %.3f, 40 kHz tone %.4f; default 9 kHz tone %.4f at %.0f Hz\n", r25, a25, a40, a9, r9);
        CHECK(r25 == 96000 && r40 == 96000 && r9 == 48000, "channel rates %g %g %g", r25, r40, r9);
        CHECK(a25 > 0.3 && a40 < 0.1 * a25, "wide filter 25 kHz %.3f 40 kHz %.4f", a25, a40);
        CHECK(n25 > 60000 && std::abs((double)nw25 / 2 - (double)n25) < 64, "48 kHz copy %zu vs wide %zu", n25, nw25);   // the speaker copy is the wide audio / 2
        CHECK(nw9 == n9, "default: the wide tap is the 48 kHz audio");
        // rate changes while running: no crash, finite output, the rate follows
        SynthConfig sc;
        sc.mode = 57; sc.snrDb = 30; sc.modeOpt[0] = GenUsb; sc.modeOpt[1] = 0; sc.modeVal[0] = 0; sc.modeVal[1] = 1000;
        auto syn = makeGeneralSynth(sc, kRate);
        GeneralReceiver r;
        r.configure(kRate);
        r.setSignalOffset(-generalTuning().tuneOffsetHz);
        r.setSilent(true);
        r.setDemod(GenUsb);
        bool fin = true; size_t got = 0;
        r.setAudioTap([&](const float* x, size_t n) { got += n; for (size_t i = 0; i < n; i++) fin = fin && std::isfinite(x[i]); });
        std::vector<cf32> buf(20000);
        uint64_t seq = 0; GeneralTelemetry g;
        const double widths[] = {2700, 30000, 100000, 2700, 351700, 30000, 2700};
        const double want[] = {48000, 96000, 384000, 48000, 768000, 96000, 48000};
        for (int k = 0; k < 7; k++) {
            r.setWidthHz(widths[k]);
            for (int j = 0; j < 12; j++) { syn->generate(buf.data(), buf.size()); r.feed(buf.data(), buf.size()); }
            if (r.telemetry(g, seq)) seq = g.seq;
            CHECK(g.demodRate == want[k], "step %d width %g: channel rate %g want %g", k, widths[k], g.demodRate, want[k]);
        }
        CHECK(fin && got > 20000, "rate changes keep the audio finite (%zu samples)", got);
    }

    // 4.0: NFM audio low-pass at 3 kHz (was 4 kHz): speech up to 2.5 kHz keeps its level, 3.8 kHz (passed by the 3.9 filter) is cut
    {
        const Run lo = run(GenNfm, GenNfm, 1.5, 30, false, 0, 0, 0, true, true, -60, 2500);
        const Run hi = run(GenNfm, GenNfm, 1.5, 30, false, 0, 0, 0, true, true, -60, 3800);
        const double aLo = toneAmp(lo.aud, 2500), aHi = toneAmp(hi.aud, 3800);
        printf("  NFM 3 kHz low-pass: 2.5 kHz tone %.3f (want 0.25), 3.8 kHz tone %.4f\n", aLo, aHi);
        CHECK(std::fabs(20 * std::log10(aLo / 0.25)) < 1.5, "NFM 2.5 kHz level %.3f", aLo);
        CHECK(aHi < 0.1 * 0.25, "NFM 3.8 kHz not cut: %.4f", aHi);
    }

    // 4.0: CW-L is the mirror of CW (a carrier 100 Hz above the dial: CW 800 Hz, CW-L 600 Hz; 100 Hz below: the other way round);
    // RAW passes the channel undemodulated (a carrier 1.5 kHz above the dial is a 1.5 kHz tone); the same at 20 dB SNR with the channel
    // put 25 kHz off the dial (the station there too), so it is not only the clean centred case
    for (double off : {100.0, -100.0}) {
        const Run u = run(GenCw, GenCw, 1.5, 30, false, off), l = run(GenCwl, GenCwl, 1.5, 30, false, off);
        const double up = 700 + off, dn = 700 - off;
        printf("  CW / CW-L, carrier %+.0f Hz: CW %.3f at %.0f, CW-L %.3f at %.0f\n", off, toneAmp(u.aud, up), up, toneAmp(l.aud, dn), dn);
        CHECK(toneAmp(u.aud, up) > 0.35 && toneAmp(u.aud, dn) < 0.05, "CW note for a carrier %+.0f Hz", off);
        CHECK(toneAmp(l.aud, dn) > 0.35 && toneAmp(l.aud, up) < 0.05, "CW-L note for a carrier %+.0f Hz", off);
    }
    for (double snr : {30.0, 20.0}) {
        const Run r = run(GenRaw, GenRaw, 1.5, snr, false, 1500), o = run(GenRaw, GenRaw, 1.5, snr, false, 25000 + 1500, 25000);
        printf("  RAW at %.0f dB: 1.5 kHz tone %.3f, off the dial %.3f\n", snr, toneAmp(r.aud, 1500), toneAmp(o.aud, 1500));
        CHECK(toneAmp(r.aud, 1500) > 0.3 && r.tel.squelchOpen, "RAW passes the channel (%.0f dB): %.3f", snr, toneAmp(r.aud, 1500));
        CHECK(toneAmp(o.aud, 1500) > 0.3, "RAW with the channel off the dial (%.0f dB): %.3f", snr, toneAmp(o.aud, 1500));
    }
    {   // DSB at 15 dB: still the tone, and noise alone keeps the squelch shut (no false opening)
        const Run d = run(GenDsb, GenDsb, 1.5, 15, false), n = run(GenDsb, GenDsb, 2.0, 15, true);
        printf("  DSB at 15 dB: tone %.3f, noise only open %d\n", toneAmp(d.aud, 1000), n.tel.squelchOpen);
        CHECK(toneAmp(d.aud, 1000) > 0.3 && d.tel.squelchOpen, "DSB at 15 dB: %.3f", toneAmp(d.aud, 1000));
        CHECK(!n.tel.squelchOpen && rms(n.aud) < 1e-4, "DSB noise only: squelch shut");
    }
    {   // DSB, two tones: (cos w1 + cos w2) on the dial, no carrier; the product detector gives both tones back
        GeneralReceiver r;
        r.configure(kRate);
        r.setSignalOffset(0);
        r.setSilent(true);
        r.setDemod(GenDsb);
        r.setWidthHz(generalDefaultWidth(GenDsb));
        r.setChannelOffsetHz(0);
        r.setSquelch(false, true, -60);
        std::vector<float> aud;
        r.setAudioTap([&](const float* x, size_t n) { aud.insert(aud.end(), x, x + n); });
        std::vector<cf32> buf(20000);
        uint64_t k = 0;
        for (int blk = 0; blk < 40; ++blk) {
            for (auto& s : buf) {
                const double t = (double)k++ / kRate;
                s = cf32((float)(0.5 * (std::cos(2 * 3.14159265358979 * 1000 * t) + std::cos(2 * 3.14159265358979 * 2300 * t))), 0.f);
            }
            r.feed(buf.data(), buf.size());
        }
        printf("  DSB two tones: 1000 Hz %.3f, 2300 Hz %.3f\n", toneAmp(aud, 1000), toneAmp(aud, 2300));
        CHECK(toneAmp(aud, 1000) > 0.1 && toneAmp(aud, 2300) > 0.1, "DSB two tones both come out: %.3f / %.3f", toneAmp(aud, 1000), toneAmp(aud, 2300));
    }
    // names and ranges of the new ones; the first six keep their numbers
    CHECK(GenCw == 5 && GenDsb == 6 && GenRaw == 7 && GenCwl == 8 && GenDemodCount == 9, "demodulator numbers");
    CHECK(!strcmp(generalDemodName(GenDsb), "DSB") && !strcmp(generalDemodName(GenRaw), "RAW") && !strcmp(generalDemodName(GenCwl), "CW-L") && !strcmp(generalDemodName(99), "?"), "names");
    CHECK(generalClampWidth(GenRaw, 44000) == 44000 && generalClampWidth(GenDsb, 10) == 1000 && generalClampWidth(GenCwl, 1e9) == 704000, "new ranges");

    // a station 25 kHz above the dial, the channel put on it
    {
        const Run r = run(GenNfm, GenNfm, 1.0, 30, false, 25000, 25000);
        CHECK(std::fabs(20 * std::log10(toneAmp(r.aud, 1000) / 0.25)) < 1.0 && r.tel.squelchOpen, "offset channel %.3f", toneAmp(r.aud, 1000));
        const Run w = run(GenNfm, GenNfm, 1.0, 30, false, 25000, 0);   // the channel left on the dial: nothing there
        CHECK(!w.tel.squelchOpen && rms(w.aud) < 1e-4, "dial channel open %d rms %.5f", w.tel.squelchOpen, rms(w.aud));
    }

    // squelch on noise: auto closes in every demodulator; level closes under the noise threshold
    for (int d = 0; d < GenDemodCount; d++) {
        const Run r = run(d, d, 1.5, 30, true);
        printf("  noise %s: level %.1f noise %.1f open %d rms %.5f\n", generalDemodName(d), r.tel.levelDb, r.tel.noiseDb, r.tel.squelchOpen, rms(r.aud));
        CHECK(!r.tel.squelchOpen && r.tel.blocksOk < 5 && rms(r.aud) < 1e-4, "%s auto squelch on noise: open %d, %llu open blocks, rms %.5f",
              generalDemodName(d), r.tel.squelchOpen, (unsigned long long)r.tel.blocksOk, rms(r.aud));
    }
    {
        const Run n = run(GenNfm, GenNfm, 1.0, 30, true, 0, 0, 0, false, true, -30);   // noise at about -40 dBFS, the station at -10
        const Run s = run(GenNfm, GenNfm, 1.0, 30, false, 0, 0, 0, false, true, -30);
        CHECK(!n.tel.squelchOpen && rms(n.aud) < 1e-4, "level squelch on noise (%.1f dBFS)", n.tel.levelDb);
        CHECK(s.tel.squelchOpen && toneAmp(s.aud, 1000) > 0.2, "level squelch on a station (%.1f dBFS)", s.tel.levelDb);
        const Run o = run(GenNfm, GenNfm, 1.0, 30, true, 0, 0, 0, true, false);
        CHECK(o.tel.squelchOpen && rms(o.aud) > 0.01, "squelch off: noise heard (rms %.4f)", rms(o.aud));
        const Run w = run(GenNfm, GenNfm, 1.5, 8, false);   // a weak station (8 dB in 12.5 kHz) still opens auto
        CHECK(w.tel.squelchOpen, "weak station: snr %.1f", w.tel.snrDb);
    }

    // de-emphasis 50 us on WFM: a 10 kHz tone comes out about 10 dB down against no de-emphasis, 300 Hz unchanged
    {
        const Run a = run(GenWfm, GenWfm, 1.0, 40, false, 0, 0, 0, true, true, -60, 10000), b = run(GenWfm, GenWfm, 1.0, 40, false, 0, 0, 50, true, true, -60, 10000);
        const double db = 20 * std::log10(toneAmp(b.aud, 10000) / toneAmp(a.aud, 10000));
        const Run c = run(GenWfm, GenWfm, 1.0, 40, false, 0, 0, 50, true, true, -60, 300);
        printf("  de-emphasis: 10 kHz %.1f dB, 300 Hz %.3f\n", db, toneAmp(c.aud, 300));
        CHECK(db < -8.5 && db > -11.5, "de-emphasis at 10 kHz %.1f dB", db);
        CHECK(std::fabs(20 * std::log10(toneAmp(c.aud, 300) / 0.25)) < 1.0, "de-emphasis at 300 Hz %.3f", toneAmp(c.aud, 300));
    }

    // WAV recording: the header gives the samples written
    {
        const std::string path = "general_rx_test.wav";
        SynthConfig sc; sc.mode = 57; sc.snrDb = 30;
        auto syn = makeGeneralSynth(sc, kRate);
        GeneralReceiver r;
        r.configure(kRate); r.setSignalOffset(-generalTuning().tuneOffsetHz); r.setSilent(true);
        CHECK(r.startRecording(path) && r.recording(), "record start");
        std::vector<cf32> buf(20000);
        for (int i = 0; i < 100; i++) { syn->generate(buf.data(), buf.size()); r.feed(buf.data(), buf.size()); }   // 1 s
        r.stopRecording();
        FILE* f = fopen(path.c_str(), "rb");
        unsigned char h[44] = {};
        const size_t got = f ? fread(h, 1, 44, f) : 0;
        fseek(f, 0, SEEK_END);
        const long size = f ? ftell(f) : 0;
        if (f) fclose(f);
        remove(path.c_str());
        const uint32_t data = h[40] | h[41] << 8 | h[42] << 16 | (uint32_t)h[43] << 24, sr = h[24] | h[25] << 8 | h[26] << 16 | (uint32_t)h[27] << 24;
        printf("  wav: %ld bytes, data %u, %u Hz\n", size, data, sr);
        CHECK(got == 44 && !memcmp(h, "RIFF", 4) && !memcmp(h + 8, "WAVE", 4) && sr == 48000 && data + 44 == (uint32_t)size && data > 90000, "wav header");
        CHECK(!r.startRecording("/nonexistent-dir/x.wav") && !r.recording(), "a bad path fails");
    }

    // keyed signal (a beacon or CW: 0.5 s on, 1.0 s off, five times): the CW squelch holds through the gaps (no chatter), the others follow them
    {
        SynthConfig on, off;
        on.mode = 57; on.snrDb = 30; off.mode = 57; off.snrDb = 30; off.modeOpt[1] = 1;
        for (int d : {(int)GenCw, (int)GenNfm}) {
            auto sOn = makeGeneralSynth(on, kRate), sOff = makeGeneralSynth(off, kRate);
            GeneralReceiver r;
            r.configure(kRate); r.setSignalOffset(-generalTuning().tuneOffsetHz); r.setSilent(true);
            r.setDemod(d); r.setWidthHz(generalDefaultWidth(d)); r.setSquelch(true, true, -60);
            std::vector<cf32> buf(20000);
            uint64_t seq = 0; bool was = false; int closes = 0;
            auto feedSecs = [&](std::unique_ptr<ModeSynth>& syn, double secs) {
                for (double t = 0; t < secs; t += buf.size() / kRate) {
                    syn->generate(buf.data(), buf.size()); r.feed(buf.data(), buf.size());
                    GeneralTelemetry g;
                    if (r.telemetry(g, seq)) { seq = g.seq; if (getenv("SQDBG")) printf("[%d %.0f %.0f]", (int)g.squelchOpen, g.levelDb, g.noiseDb); if (was && !g.squelchOpen) closes++; was = g.squelchOpen; }
                }
            };
            feedSecs(sOff, 1.0);
            for (int k = 0; k < 5; k++) { feedSecs(sOn, 0.5); feedSecs(sOff, 1.0); }
            printf("  keyed signal %s: squelch closed %d times\n", generalDemodName(d), closes);
            if (d == GenCw) CHECK(closes <= 1, "CW squelch chatters on a keyed signal: %d closes", closes);
            else CHECK(closes >= 3, "%s squelch should follow a keyed signal (%d closes)", generalDemodName(d), closes);
        }
    }

    // one WAV per transmission: station 2 s, nothing 2 s, station 2 s, nothing: two files (a 0.1 s blip would be dropped)
    {
        SynthConfig on, off;
        on.mode = 57; on.snrDb = 30; off.mode = 57; off.snrDb = 30; off.modeOpt[1] = 1;   // quiet: noise only
        auto sOn = makeGeneralSynth(on, kRate), sOff = makeGeneralSynth(off, kRate);
        GeneralReceiver r;
        r.configure(kRate); r.setSignalOffset(-generalTuning().tuneOffsetHz); r.setSilent(true);
        r.setSquelch(true, true, -60);
        r.setTransmissionRecording(true, ".", "general_rx_tx", 0.5);
        std::vector<cf32> buf(20000);
        auto feedSecs = [&](GeneralReceiver& rr, std::unique_ptr<ModeSynth>& syn, double secs) {
            for (double t = 0; t < secs; t += buf.size() / kRate) { syn->generate(buf.data(), buf.size()); rr.feed(buf.data(), buf.size()); }
        };
        feedSecs(r, sOff, 1.0); feedSecs(r, sOn, 2.0); feedSecs(r, sOff, 2.0); feedSecs(r, sOn, 2.0); feedSecs(r, sOff, 2.0);
        r.setTransmissionRecording(false, ".", "general_rx_tx");
        int files = 0;
        for (int i = 1; i <= 6; i++) { char n[64]; snprintf(n, sizeof n, "general_rx_tx_%d.wav", i); if (FILE* f = fopen(n, "rb")) { fclose(f); files++; remove(n); } }
        printf("  per-transmission files: %d (kept %d)\n", files, r.transmissionFiles());
        CHECK(files == 2 && r.transmissionFiles() == 2, "per-transmission files %d / %d", files, r.transmissionFiles());
    }

    // MP3 through LAME (loaded at run time): skipped when the library is not installed; the file must be a valid MP3 stream of about the right length
    if (!GeneralReceiver::mp3Available()) printf("  mp3: libmp3lame not installed, skipped\n");
    else {
        SynthConfig on, off;
        on.mode = 57; on.snrDb = 30; off.mode = 57; off.snrDb = 30; off.modeOpt[1] = 1;
        auto sOn = makeGeneralSynth(on, kRate), sOff = makeGeneralSynth(off, kRate);
        GeneralReceiver r;
        r.configure(kRate); r.setSignalOffset(-generalTuning().tuneOffsetHz); r.setSilent(true);
        r.setSquelch(true, true, -60);
        r.setRecordMp3(true);
        r.setTransmissionRecording(true, ".", "general_rx_mp", 0.5);
        std::vector<cf32> buf(20000);
        auto feedSecs = [&](std::unique_ptr<ModeSynth>& syn, double secs) {
            for (double t = 0; t < secs; t += buf.size() / kRate) { syn->generate(buf.data(), buf.size()); r.feed(buf.data(), buf.size()); }
        };
        feedSecs(sOff, 1.0); feedSecs(sOn, 2.0); feedSecs(sOff, 2.0);
        r.setTransmissionRecording(false, ".", "general_rx_mp");
        int files = 0; long sz = 0; bool sync = false;
        for (int i = 1; i <= 4; i++) {
            char n[64]; snprintf(n, sizeof n, "general_rx_mp_%d.mp3", i);
            if (FILE* f = fopen(n, "rb")) {
                unsigned char h[4] = {};
                const size_t got = fread(h, 1, 4, f);
                fseek(f, 0, SEEK_END); sz = ftell(f); fclose(f); remove(n); files++;
                sync = got == 4 && h[0] == 0xFF && (h[1] & 0xE0) == 0xE0;
            }
        }
        printf("  mp3 files: %d, %ld bytes\n", files, sz);
        CHECK(files == 1 && sync && sz > 10000 && sz < 40000, "mp3 recording: %d files, %ld bytes, sync %d", files, sz, (int)sync);
    }

    // the same as FLAC: the files start with fLaC, STREAMINFO holds the sample count, and they are smaller than the WAV would be
    {
        SynthConfig on, off;
        on.mode = 57; on.snrDb = 30; off.mode = 57; off.snrDb = 30; off.modeOpt[1] = 1;
        auto sOn = makeGeneralSynth(on, kRate), sOff = makeGeneralSynth(off, kRate);
        GeneralReceiver r;
        r.configure(kRate); r.setSignalOffset(-generalTuning().tuneOffsetHz); r.setSilent(true);
        r.setSquelch(true, true, -60);
        r.setRecordFormat(true, {"TITLE=test"});
        r.setTransmissionRecording(true, ".", "general_rx_fl", 0.5);
        std::vector<cf32> buf(20000);
        auto feedSecs = [&](std::unique_ptr<ModeSynth>& syn, double secs) {
            for (double t = 0; t < secs; t += buf.size() / kRate) { syn->generate(buf.data(), buf.size()); r.feed(buf.data(), buf.size()); }
        };
        feedSecs(sOff, 1.0); feedSecs(sOn, 2.0); feedSecs(sOff, 2.0);
        r.setTransmissionRecording(false, ".", "general_rx_fl");
        int files = 0; bool magic = true; long sz = 0; uint64_t total = 0;
        for (int i = 1; i <= 4; i++) {
            char n[64]; snprintf(n, sizeof n, "general_rx_fl_%d.flac", i);
            if (FILE* f = fopen(n, "rb")) {
                unsigned char h[42] = {};
                const size_t got = fread(h, 1, 42, f);
                fseek(f, 0, SEEK_END); sz = ftell(f); fclose(f); remove(n); files++;
                magic = magic && got == 42 && !memcmp(h, "fLaC", 4);
                total = ((uint64_t)(h[21] & 0x0F) << 32) | (uint64_t)h[22] << 24 | h[23] << 16 | h[24] << 8 | h[25];
            }
        }
        printf("  flac files: %d, %ld bytes, %llu samples\n", files, sz, (unsigned long long)total);
        CHECK(files == 1 && magic && total > 90000 && sz < (long)total * 2, "flac recording");
    }

    // audio filters: a 100 Hz low-pass takes most of the power out of the tone / speech the synthesiser sends
    {
        SynthConfig on; on.mode = 57; on.snrDb = 30;
        auto power = [&](double lp) {
            auto syn = makeGeneralSynth(on, kRate);
            GeneralReceiver r;
            r.configure(kRate); r.setSignalOffset(-generalTuning().tuneOffsetHz); r.setSilent(true);
            r.setSquelch(false, false, -60);
            r.setAudioFilters(0, lp, 0);
            double sum = 0; size_t cnt = 0;
            r.setAudioTap([&](const float* x, size_t n) { for (size_t i = 0; i < n; i++) sum += (double)x[i] * x[i]; cnt += n; });
            std::vector<cf32> buf(20000);
            for (double t = 0; t < 3.0; t += buf.size() / kRate) { syn->generate(buf.data(), buf.size()); r.feed(buf.data(), buf.size()); }
            return cnt ? sum / cnt : 0.0;
        };
        const double pOff = power(0), pLp = power(100);
        printf("  audio power: filters off %.5f, 100 Hz low-pass %.5f\n", pOff, pLp);
        CHECK(pOff > 1e-6 && pLp < 0.5 * pOff, "low-pass reduces the audio power");
    }

    // single-file recording: with the squelch on only the burst + pre-roll + hang is written; with it off everything is
    {
        SynthConfig on, off;
        on.mode = 57; on.snrDb = 30; off.mode = 57; off.snrDb = 30; off.modeOpt[1] = 1;
        auto len = [&](bool sq) {
            auto sOn = makeGeneralSynth(on, kRate), sOff = makeGeneralSynth(off, kRate);
            GeneralReceiver r;
            r.configure(kRate); r.setSignalOffset(-generalTuning().tuneOffsetHz); r.setSilent(true);
            r.setDemod(GenNfm); r.setSquelch(sq, true, -60);
            r.setTransmissionGate(0.5, 0.5, false, false);
            const std::string path = "general_rx_sqrec.wav";
            r.startRecording(path);
            std::vector<cf32> buf(20000);
            auto feedSecs = [&](std::unique_ptr<ModeSynth>& syn, double secs) {
                for (double t = 0; t < secs; t += buf.size() / kRate) { syn->generate(buf.data(), buf.size()); r.feed(buf.data(), buf.size()); }
            };
            feedSecs(sOff, 1.0); feedSecs(sOn, 1.5); feedSecs(sOff, 4.0);
            r.stopRecording();
            FILE* f = fopen(path.c_str(), "rb");
            long size = 0;
            if (f) { fseek(f, 0, SEEK_END); size = ftell(f); fclose(f); }
            remove(path.c_str());
            return (size - 44) / 2.0 / 48000.0;
        };
        const double gated = len(true), all = len(false);
        printf("  squelch-gated single file: %.2f s (squelch on), %.2f s (off)\n", gated, all);
        CHECK(gated > 1.5 && gated < 4.0, "squelch on: file %.2f s, expected about 2.5", gated);
        CHECK(all > 6.0, "squelch off: file %.2f s, expected all 6.5", all);
    }

    // pre-roll and hang: two transmissions 0.8 s apart stay one file, the file is longer than the open time, and a
    // channel-IQ sibling plus a CSV line are written beside a name that carries the time, the frequency and the mode
    {
        SynthConfig on, off;
        on.mode = 57; on.snrDb = 30; off.mode = 57; off.snrDb = 30; off.modeOpt[1] = 1;
        auto sOn = makeGeneralSynth(on, kRate), sOff = makeGeneralSynth(off, kRate);
        GeneralReceiver r;
        r.configure(kRate); r.setSignalOffset(-generalTuning().tuneOffsetHz); r.setSilent(true);
        r.setDemod(GenNfm); r.setSquelch(true, true, -60);
        r.setListenHz(145.5e6);
        r.setTransmissionGate(1.0, 1.5, true, true);
        r.setTransmissionRecording(true, ".", "", 0.5);
        std::vector<cf32> buf(20000);
        auto feedSecs = [&](std::unique_ptr<ModeSynth>& syn, double secs) {
            for (double t = 0; t < secs; t += buf.size() / kRate) { syn->generate(buf.data(), buf.size()); r.feed(buf.data(), buf.size()); }
        };
        feedSecs(sOff, 1.0); feedSecs(sOn, 1.5); feedSecs(sOff, 0.8); feedSecs(sOn, 1.5); feedSecs(sOff, 2.5);
        r.setTransmissionRecording(false, ".", "");
        GeneralTelemetry g;
        r.telemetry(g, 0);
        const std::string path = g.recordPath;
        FILE* f = fopen(path.c_str(), "rb");
        unsigned char h[44] = {};
        const size_t got = f ? fread(h, 1, 44, f) : 0;
        if (f) fclose(f);
        const uint32_t data = h[40] | h[41] << 8 | h[42] << 16 | (uint32_t)h[43] << 24;
        std::string iq = path;
        const auto dot = iq.find_last_of('.');
        if (dot != std::string::npos) iq.resize(dot);
        iq += "_48k.cf32";
        FILE* iqF = fopen(iq.c_str(), "rb");
        long iqSz = 0;
        if (iqF) { fseek(iqF, 0, SEEK_END); iqSz = ftell(iqF); fclose(iqF); }
        std::string csv;
        if (FILE* c = fopen("transmissions.csv", "rb")) {
            char b[512];
            while (fgets(b, sizeof b, c)) csv += b;
            fclose(c);
        }
        printf("  hang file: %s, %u bytes, iq %ld, kept %d\n", path.c_str(), data, iqSz, r.transmissionFiles());
        CHECK(r.transmissionFiles() == 1, "hang kept two bursts as %d files", r.transmissionFiles());
        CHECK(path.find("145.500000MHz") != std::string::npos && path.find("_NFM") != std::string::npos, "name %s", path.c_str());
        CHECK(got == 44 && data > 4u * 48000u * 2u, "pre-roll file %u bytes", data);
        CHECK(iqSz > 48000L * 8L, "channel iq %ld", iqSz);
        CHECK(csv.find("NFM") != std::string::npos && csv.find("145500000") != std::string::npos, "csv [%s]", csv.c_str());
        remove(path.c_str()); remove(iq.c_str()); remove("transmissions.csv");
    }

    // neural noise remover: off (the default, and setNoiseRemover(false)) leaves the audio bit-identical; on gives as many samples, finite
    {
        auto go = [&](int mode) {   // 0 untouched, 1 explicitly off, 2 on
            SynthConfig sc;
            sc.mode = 57; sc.snrDb = 12; sc.modeOpt[0] = 0; sc.modeOpt[1] = 0; sc.modeVal[0] = 0; sc.modeVal[1] = 1000;
            auto syn = makeGeneralSynth(sc, kRate);
            GeneralReceiver r;
            r.configure(kRate);
            r.setSignalOffset(-generalTuning().tuneOffsetHz);
            r.setSilent(true);
            r.setDemod(GenNfm);
            r.setWidthHz(generalDefaultWidth(GenNfm));
            if (mode == 1) r.setNoiseRemover(false, 1.f);
            if (mode == 2) r.setNoiseRemover(true, 1.f);
            std::vector<float> a;
            r.setAudioTap([&](const float* x, size_t n) { a.insert(a.end(), x, x + n); });
            std::vector<cf32> buf(20000);
            for (double t = 0; t < 1.5; t += buf.size() / kRate) { syn->generate(buf.data(), buf.size()); r.feed(buf.data(), buf.size()); }
            return a;
        };
        const auto a0 = go(0), a1 = go(1), a2 = go(2);
        CHECK(!a0.empty() && a0.size() == a1.size() && std::memcmp(a0.data(), a1.data(), a0.size() * sizeof(float)) == 0, "noise remover off is bit-identical");
        bool fin = a2.size() == a0.size();
        for (float v : a2) fin = fin && std::isfinite(v) && std::fabs(v) <= 1.f;
        CHECK(fin, "noise remover on keeps the sample count (%zu vs %zu) and stays finite", a2.size(), a0.size());
    }

    // tone gate (NFM): a 1 kHz station opens the squelch only when the 67.0 Hz CTCSS tone (index 0) is heard too; gate off is as before
    {
        auto open = [&](int ctcss, bool withTone) {
            GeneralReceiver r;
            r.configure(kRate);
            r.setSignalOffset(0);
            r.setSilent(true);
            r.setDemod(GenNfm);
            r.setWidthHz(generalDefaultWidth(GenNfm));
            r.setSquelch(true, false, -30);
            r.setToneGate(ctcss, -1);
            std::vector<cf32> buf(20000);
            GeneralTelemetry last;
            uint64_t seq = 0, n = 0;
            double ph = 0;
            for (int blk = 0; blk < 300; blk++) {   // 3 s at 2 MHz
                for (cf32& z : buf) {
                    const double t = (double)n++ / kRate;
                    double dev = 2500.0 * std::sin(2 * kPi * 1000.0 * t);   // 1 kHz station, deviation 2.5 kHz
                    if (withTone) dev += 750.0 * std::sin(2 * kPi * 67.0 * t);   // sub-audible CTCSS, deviation 750 Hz
                    ph = std::fmod(ph + 2 * kPi * dev / kRate, 2 * kPi);
                    z = cf32((float)(0.3 * std::cos(ph)), (float)(0.3 * std::sin(ph)));
                }
                r.feed(buf.data(), buf.size());
                GeneralTelemetry g;
                if (r.telemetry(g, seq)) { seq = g.seq; last = g; }
            }
            return last.squelchOpen;
        };
        const bool offNoTone = open(-1, false), gateNoTone = open(0, false), gateTone = open(0, true);
        CHECK(offNoTone, "tone gate off: the station opens the squelch");
        CHECK(!gateNoTone, "tone gate 67.0 Hz: a station without the tone keeps the squelch shut");
        CHECK(gateTone, "tone gate 67.0 Hz: the station with the tone opens the squelch");
    }

    printf(fails ? "general rx: %d FAILED\n" : "general rx: all passed\n", fails);
    return fails ? 1 : 0;
}

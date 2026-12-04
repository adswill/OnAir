// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Iridium unknown-burst log: a decodable burst writes no line; a plain QPSK burst at 30 ksym/s without a unique word writes an "UNK:" line
// (reason uw) with the right frequency and length; the clip of it is at 500 kHz with the burst at 0 Hz; the size cap stops the clips, not the lines.
#include "dect2/dsp/gen_util.h"
#include "dect2/iridium/iridium_frame.h"
#include "dect2/iridium/iridium_gen.h"
#include "dect2/iridium/iridium_phy.h"
#include "dect2/iridium/iridium_rx.h"
#include "dect2/iridium/iridium_unknown.h"
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <random>
#include <string>
#include <vector>
using namespace dect2;
#include "../common/test_util.h"

static const double kRate = 9.6e6, kSigma = 0.02, kSymRate = 30000;

struct Unk { double t = 0, hz = 0, ms = 0, peak = 0, snr = 0; std::string reason; long long off = 0, len = 0; };

static std::vector<Unk> readLog(const std::string& path) {
    std::vector<Unk> v;
    std::ifstream in(std::filesystem::u8path(path));
    std::string line;
    while (std::getline(in, line)) {
        Unk u; char why[16] = {0};
        const int n = sscanf(line.c_str(), "UNK: %lf %lf %lf %lf %lf %15s %lld %lld", &u.t, &u.hz, &u.ms, &u.peak, &u.snr, why, &u.off, &u.len);
        CHECK(n == 8 && line.rfind("UNK: ", 0) == 0, "bad line: %s", line.c_str());
        if (n == 8) { u.reason = why; v.push_back(u); }
    }
    return v;
}

// QPSK without a unique word: random symbols, root raised cosine (0.4), kSymRate, at offset fHz, starting at t0
static void addPlainBurst(std::vector<cf32>& x, double t0, double fHz, int nsym, uint32_t seed) {
    const double sps = kRate / kSymRate;   // 320
    const int half = 8;
    const auto taps = iridium::rrcTaps(sps, 0.4, half);
    const double A = kSigma * std::sqrt(std::pow(10.0, 3.0) * kSymRate * 2 / kRate) * std::sqrt(sps);   // Es/N0 30 dB
    std::mt19937 g(seed);
    std::vector<cf32> bb((size_t)((nsym + 2 * half + 1) * sps) + taps.size(), cf32(0, 0));
    for (int k = 0; k < nsym; k++) {
        const double ph = M_PI / 4 + M_PI / 2 * (g() & 3);
        const cf32 s((float)std::cos(ph), (float)std::sin(ph));
        const size_t at = (size_t)std::lround(k * sps);
        for (size_t i = 0; i < taps.size(); i++) bb[at + i] += s * taps[i];
    }
    const size_t s0 = (size_t)(t0 * kRate) - taps.size() / 2;
    for (size_t i = 0; i < bb.size() && s0 + i < x.size(); i++) {
        const double w = 2 * M_PI * fHz * (double)(s0 + i) / kRate;
        x[s0 + i] += (float)A * bb[i] * cf32((float)std::cos(w), (float)std::sin(w));
    }
}

struct Run { std::vector<Unk> lines; int decoded = 0, unknownFrames = 0; uint64_t clipBytes = 0; bool full = false; std::string clip; uint64_t apiLines = 0; };

static Run run(const std::string& log, bool clips, uint64_t cap, bool logOn, int nPlain) {
    // 0.9 s: one decodable ring alert (IRA) at -1.2 MHz, then plain bursts at +137.3 kHz, 0.1 s apart
    std::vector<cf32> x((size_t)(0.9 * kRate), cf32(0, 0));
    IridiumTestBurst a;
    a.bits = iridiumBuildIra(23, 5, 0.3, 0.9, 780, {0x12345, 0x2345});
    a.downlink = true; a.preamble = iridium::kPreambleShort; a.startSec = 0.05; a.freqHz = -1.2e6;
    a.amplitude = (float)(kSigma * std::sqrt(std::pow(10.0, 3.0) * iridium::kSymbolRate * 2 / kRate));
    iridiumRenderBursts({a}, kRate, 0, x.data(), x.size());
    for (int i = 0; i < nPlain; i++) addPlainBurst(x, 0.2 + 0.1 * i, 137.3e3, 200, 11 + i);
    genutil::NoiseSource ns(3);
    ns.add(x.data(), x.size(), (float)kSigma);

    Run res;
    IridiumReceiver r;
    r.configure(kRate);
    r.setCenterMhz(1622);
    r.setOffline(true);
    std::mutex mu;
    r.setBurstCallback([&](const IridiumBurstBits&, const IridiumFrame& f) { std::lock_guard<std::mutex> lk(mu); res.decoded++; if (f.type == IridiumType::Unknown) res.unknownFrames++; });
    std::string err;
    if (logOn) CHECK(r.startUnknownLog(log, clips, cap, &err), "%s", err.c_str());
    for (size_t at = 0; at < x.size(); at += 4096) r.feed(x.data() + at, std::min<size_t>(4096, x.size() - at));
    r.flush();
    res.apiLines = r.unknownLines(); res.clipBytes = r.unknownClipBytes(); res.full = r.unknownClipsFull();
    res.clip = r.unknownLogOpen() ? "" : "";
    r.stopUnknownLog();
    if (logOn) res.lines = readLog(log);
    if (getenv("UNK_DEBUG")) for (const Unk& u : res.lines) printf("UNK t=%.3f hz=%.0f ms=%.2f peak=%.1f snr=%.1f %s %lld %lld\n", u.t, u.hz, u.ms, u.peak, u.snr, u.reason.c_str(), u.off, u.len);
    return res;
}

int main() {
    const auto dir = std::filesystem::temp_directory_path() / "dect2_iridium_unknown";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    const std::string log = (dir / "unk.txt").string(), clip = (dir / "unk.cs8").string();
    const double wantHz = 1622e6 + 137.3e3, wantMs = 200 / kSymRate * 1e3;

    // (a) + (b) + (c): one decodable burst, two plain QPSK bursts, clips on
    {
        const Run R = run(log, true, 450ull << 20, true, 2);
        CHECK(R.decoded >= 1 && R.unknownFrames == 0, "the ring alert decodes (%d decoded, %d unknown frames)", R.decoded, R.unknownFrames);
        int nearA = 0, nearB = 0;
        for (const Unk& u : R.lines) {
            if (std::fabs(u.hz - (1622e6 - 1.2e6)) < 20e3) nearA++;
            if (std::fabs(u.hz - wantHz) < 2e3) nearB++;
        }
        CHECK(nearA == 0, "the decodable burst has a line");
        CHECK(nearB == 2 && R.lines.size() == 2, "%zu lines, %d at the plain bursts' frequency", R.lines.size(), nearB);
        CHECK(R.apiLines == R.lines.size(), "unknownLines() %llu, file %zu", (unsigned long long)R.apiLines, R.lines.size());
        std::vector<int8_t> cs;
        { std::ifstream in(std::filesystem::u8path(clip), std::ios::binary); cs.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()); }
        CHECK(cs.size() == R.clipBytes, "clip file %zu bytes, counter %llu", cs.size(), (unsigned long long)R.clipBytes);
        long long next = 0;
        for (const Unk& u : R.lines) {
            CHECK(u.reason == "uw", "reason %s", u.reason.c_str());
            CHECK(std::fabs(u.hz - wantHz) < 2e3, "frequency %.0f, wanted %.0f", u.hz, wantHz);
            CHECK(std::fabs(u.ms - wantMs) < 0.1 * wantMs, "length %.2f ms, wanted %.2f", u.ms, wantMs);
            CHECK(u.t > 1e9 && u.peak > 10, "time %.3f peak %.1f", u.t, u.peak);
            // clip: the burst plus 1 ms each side at 500 kHz, in order in the file
            const double wantLen = (u.ms + 2) * 500;
            CHECK(u.off == next && std::fabs((double)u.len - wantLen) < 0.02 * wantLen + 4, "clip offset %lld (want %lld) length %lld (want %.0f)", u.off, next, u.len, wantLen);
            if (u.off < 0 || (size_t)(2 * (u.off + u.len)) > cs.size()) { CHECK(false, "clip outside the file"); continue; }
            next = u.off + u.len;
            // the clip's mean frequency (power weighted, +-100 kHz) is near 0 Hz: the burst was mixed to its centre
            double sp = 0, sf = 0;
            for (double f = -100e3; f <= 100e3; f += 500) {
                std::complex<double> acc(0, 0);
                for (long long i = 0; i < u.len; i++) {
                    const double w = -2 * M_PI * f * (double)i / kIridiumClipRate;
                    acc += std::complex<double>(cs[(size_t)(2 * (u.off + i))], cs[(size_t)(2 * (u.off + i) + 1)]) * std::complex<double>(std::cos(w), std::sin(w));
                }
                const double p = std::norm(acc);
                sp += p; sf += p * f;
            }
            CHECK(std::fabs(sf / sp) < 3e3, "clip centre %.0f Hz", sf / sp);
        }
    }
    // the size cap: room for one clip only; the second line stays, without a clip
    {
        const Run R = run(log, true, 2 * 5500, true, 2);
        CHECK(R.lines.size() == 2, "%zu lines with the cap", R.lines.size());
        if (R.lines.size() == 2) {
            CHECK(R.lines[0].off == 0 && R.lines[0].len > 0, "first clip kept");
            CHECK(R.lines[1].off == -1 && R.lines[1].len == -1, "second clip stopped by the cap (%lld %lld)", R.lines[1].off, R.lines[1].len);
        }
        CHECK(R.full && R.clipBytes <= 2 * 5500, "cap flag %d, %llu bytes", (int)R.full, (unsigned long long)R.clipBytes);
    }
    // clips off: lines say -1 -1 and no clip file is made
    {
        std::filesystem::remove(clip);
        const Run R = run(log, false, 450ull << 20, true, 1);
        CHECK(R.lines.size() == 1 && R.lines[0].off == -1 && R.lines[0].len == -1, "clips off");
        CHECK(!std::filesystem::exists(clip), "a clip file without clips");
    }
    // log off: nothing is written
    {
        const std::string none = (dir / "none.txt").string();
        const Run R = run(none, true, 1 << 20, false, 1);
        CHECK(R.apiLines == 0 && !std::filesystem::exists(none), "a line with the log off");
    }
    std::filesystem::remove_all(dir);
    return testSummary("iridium_unknown");
}

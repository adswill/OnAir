// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// DME benchmark with the parameters another project published for its DME decoder (written here from those parameters, no code taken):
// 2.5 MS/s complex IQ, 2700 random X pulse pairs per second (12 us spacing, 60 us dead time), Gaussian pulses 3.5 us FWHM (or cos2),
// the Morse ident "SFO" keyed as a regular 1350 pairs/s train (dot 0.125 s, also 0.1 and 0.16 s), AWGN. SNR = peak pulse power over
// the noise in 1 MHz. A found pair counts when it is within 1.5 us of a true pair after removing one constant timing offset (measured
// at 25 dB); every other one (double detections too) is a false pair. The receiver is the engine's DmeLiveReceiver (IQ in).
// The targets are the published figures of that decoder; the table is printed for every row.
#include "dect2/common/cpu_meter.h"
#include "dect2/dme/dme_live.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <random>
#include <string>
#include <vector>
using namespace dect2;
#include "../common/test_util.h"

namespace {

constexpr double kFs = 2.5e6;

struct Sig { std::vector<cf32> iq; std::vector<double> truth; double dur; };

const char* morse(char c) {
    static const std::map<char, const char*> m = {{'S', "..."}, {'F', "..-."}, {'O', "---"}};
    return m.at(c);
}

// snrDb < -50: noise only. cos2: cos2 pulses instead of Gaussian. dot 0: no ident.
Sig make(double snrDb, double dur, unsigned seed, double cfoHz = 0, bool cos2 = false, double dot = 0.125, bool pulses = true) {
    std::mt19937_64 r(seed);
    Sig s; s.dur = dur;
    // pair times: random replies (Poisson, 60 us dead time after a pair, 2700 pairs/s in all) and, while the ident is keyed, the regular
    // 1350 pairs/s train with the random replies filling up to the same total rate
    std::vector<std::pair<double, double>> keys;   // key-down intervals
    if (dot > 0) {
        double t = 0.3;
        const std::string id = "SFO";
        for (size_t li = 0; li < id.size(); li++) {
            const std::string code = morse(id[li]);
            for (size_t j = 0; j < code.size(); j++) {
                const double d = code[j] == '-' ? 3 * dot : dot;
                keys.push_back({t, t + d});
                t += d + (j + 1 < code.size() ? dot : 3 * dot);
            }
        }
    }
    std::vector<double> ident;
    for (const auto& k : keys)
        for (double t = k.first; t < k.second; t += 1.0 / 1350.0) ident.push_back(t);
    const double dead = 60e-6;
    auto keyed = [&](double t) { for (const auto& k : keys) if (t >= k.first && t < k.second) return true; return false; };
    std::exponential_distribution<double> ex1(1.0 / (1.0 / 2700 - dead)), ex2(1.0 / (1.0 / 1350 - dead));
    std::vector<double> all = ident;
    if (pulses) {
        size_t ii = 0;
        for (double t = 1e-3; t < dur - 1e-4;) {
            t += dead + (keyed(t) ? ex2(r) : ex1(r));
            while (ii < ident.size() && ident[ii] < t - dead) ii++;
            if (ii < ident.size() && std::fabs(ident[ii] - t) < dead) continue;    // the dead time around an ident pair
            if (t < dur - 1e-4) all.push_back(t);
        }
    } else all.clear();
    std::sort(all.begin(), all.end());
    s.truth = all;
    const size_t n = (size_t)(dur * kFs);
    s.iq.assign(n, cf32(0, 0));
    const double sig = 3.5e-6 / (2.0 * std::sqrt(2.0 * std::log(2.0)));   // Gaussian amplitude, FWHM 3.5 us
    const double half = cos2 ? 3.5e-6 : 4.0 * sig;                     // cos2: amplitude cos^2(pi t / 7 us), half amplitude at +-1.75 us
    std::uniform_real_distribution<double> ph(0, 2 * M_PI);
    const double w = 2 * M_PI * cfoHz / kFs;
    for (double tp : all) {
        const double p0 = ph(r);
        for (double c : {tp, tp + 12e-6}) {
            const long a = std::max(0L, (long)std::floor((c - half) * kFs)), b = std::min((long)n - 1, (long)std::ceil((c + half) * kFs));
            for (long i = a; i <= b; i++) {
                const double t = (double)i / kFs - c;
                double v = cos2 ? (std::fabs(t) < half ? std::pow(std::cos(M_PI * t / (2 * half)), 2) : 0.0) : std::exp(-t * t / (2 * sig * sig));
                s.iq[(size_t)i] += cf32((float)(v * std::cos(p0 + w * i)), (float)(v * std::sin(p0 + w * i)));
            }
        }
    }
    // noise: SNR is the peak pulse power (1) over the noise power in 1 MHz (2.5 MHz of white noise -> 1 / 2.5 of it)
    const double snr = snrDb < -50 ? 1e1 : std::pow(10.0, snrDb / 10);
    const double ntot = 1.0 / (snr * 1e6 / kFs);
    std::normal_distribution<float> nd(0.f, (float)std::sqrt(ntot / 2));
    for (auto& x : s.iq) x += cf32(nd(r), nd(r));
    return s;
}

struct Run { std::vector<double> det; std::string ident; double cpu = 0; };

Run decode(const Sig& s) {
    Run out;
    DmeLiveReceiver rx;
    rx.configure(kFs);
    rx.setPairCallback([&](double t) { out.det.push_back(t); });
    const uint64_t c0 = cpu::threadNs();
    const size_t blk = 65536;
    for (size_t i = 0; i < s.iq.size(); i += blk) rx.feed(s.iq.data() + i, std::min(blk, s.iq.size() - i));
    out.cpu = (double)(cpu::threadNs() - c0) * 1e-9;
    DmeTelemetry t;
    rx.telemetry(t, ~0ull);
    out.ident = t.ident;
    while (!out.ident.empty() && out.ident.back() == ' ') out.ident.pop_back();
    while (!out.ident.empty() && out.ident.front() == ' ') out.ident.erase(0, 1);
    return out;
}

// matched pairs and false pairs: each true pair takes at most one detection within 1.5 us (after the offset)
void score(const std::vector<double>& truth, std::vector<double> det, double off, int& hit, int& fals) {
    std::sort(det.begin(), det.end());
    std::vector<char> used(det.size(), 0);
    hit = 0;
    size_t j = 0;
    for (double t : truth) {
        while (j < det.size() && det[j] - off < t - 1.5e-6) j++;
        size_t best = det.size();
        for (size_t k = j; k < det.size() && det[k] - off <= t + 1.5e-6; k++)
            if (!used[k] && (best == det.size() || std::fabs(det[k] - off - t) < std::fabs(det[best] - off - t))) best = k;
        if (best < det.size()) { used[best] = 1; hit++; }
    }
    fals = (int)det.size() - hit;
}

// where the false pairs are: offset (us, rounded) of each unmatched detection from the nearest true pair, the three commonest
std::string falseWhere(const std::vector<double>& truth, std::vector<double> det, double off) {
    std::sort(det.begin(), det.end());
    std::map<long, int> h;
    for (double d : det) {
        const double t = d - off;
        auto it = std::lower_bound(truth.begin(), truth.end(), t);
        double best = 1e9;
        if (it != truth.end()) best = *it - t;
        if (it != truth.begin() && std::fabs(*(it - 1) - t) < std::fabs(best)) best = *(it - 1) - t;
        if (std::fabs(best) > 1.5e-6) h[std::lround(-best * 1e6)]++;
    }
    std::vector<std::pair<int, long>> v;
    for (const auto& e : h) v.push_back({e.second, e.first});
    std::sort(v.rbegin(), v.rend());
    std::string o;
    for (size_t k = 0; k < v.size() && k < 3; k++) o += std::to_string(v[k].second) + "us:" + std::to_string(v[k].first) + " ";
    return o;
}

double measureOffset(const Sig& s, const Run& r) {
    std::vector<double> d;
    for (double t : r.det) {
        auto it = std::lower_bound(s.truth.begin(), s.truth.end(), t - 6e-6);
        if (it != s.truth.end() && std::fabs(*it - t) < 6e-6) d.push_back(t - *it);
    }
    if (d.empty()) return 0;
    std::nth_element(d.begin(), d.begin() + d.size() / 2, d.end());
    return d[d.size() / 2];
}

} // namespace

int main() {
    // the published figures of the other decoder: pairs found (%), false pairs per second (where given)
    const std::map<int, std::pair<double, double>> ref = {{3, {7.3, 2.5}}, {4, {17.6, 99}}, {5, {37.1, 3.9}}, {6, {63.5, 99}}, {7, {86.5, 99}},
                                                         {8, {97.4, 0.4}}, {9, {99.8, 99}}, {10, {99.9, 0.0}}, {12, {99.9, 0.0}}, {15, {99.9, 0.0}}, {20, {99.9, 0.0}}};
    printf("DME bench (2.5 MS/s, 5 s x 3 per row, SFO ident)\n");
    const Sig cal = make(25, 5, 999);
    const Run calr = decode(cal);
    const double off = measureOffset(cal, calr);
    printf("timing offset at 25 dB: %.2f us (%zu pairs)\n", off * 1e6, calr.det.size());
    printf("%-14s %8s %8s %8s %9s  %s\n", "row", "pairs%", "ref%", "false/s", "ref f/s", "ident (3 files)");
    auto row = [&](const char* name, double snr, double cfo, bool cos2, double dot, double refP, double refF, bool needIdent) {
        int hit = 0, fal = 0, tot = 0, idOk = 0;
        std::string ids, where;
        double dur = 0;
        for (unsigned k = 0; k < 3; k++) {
            const Sig s = make(snr, dot > 0.13 ? 6.0 : 5.0, 100 + k * 17 + (unsigned)(snr * 10) + (unsigned)(cfo / 1000) + (cos2 ? 7 : 0) + (unsigned)(dot * 1000), cfo, cos2, dot);
            const Run r = decode(s);
            int h, f;
            score(s.truth, r.det, off, h, f);
            hit += h; fal += f; tot += (int)s.truth.size(); dur += s.dur;
            if (r.ident == "SFO") idOk++;
            if (k == 0 && f > 0) where = falseWhere(s.truth, r.det, off);
            ids += "'" + r.ident + "' ";
        }
        const double pct = 100.0 * hit / std::max(1, tot), fps = fal / dur;
        printf("%-14s %8.1f %8.1f %8.2f %9s  %d/3 %s\n", name, pct, refP, fps, refF > 50 ? "-" : std::to_string(refF).substr(0, 4).c_str(), idOk, ids.c_str());
        if (!where.empty()) printf("%-14s false pairs from the nearest true pair (first file): %s\n", "", where.c_str());
        CHECK(pct >= refP, "%s: pairs %.1f %% below %.1f %%", name, pct, refP);
        if (refF < 50) CHECK(fps <= refF, "%s: false pairs %.2f/s above %.2f/s", name, fps, refF);
        if (needIdent) CHECK(idOk == 3, "%s: ident read %d of 3 times: %s", name, idOk, ids.c_str());
    };
    for (const auto& e : ref) {
        char nm[32]; snprintf(nm, sizeof nm, "%d dB", e.first);
        row(nm, e.first, 0, false, 0.125, e.second.first, e.second.second, true);
    }
    row("8 dB 20 kHz", 8, 20e3, false, 0.125, 97.0, 99, true);
    row("8 dB 60 kHz", 8, 60e3, false, 0.125, 91.0, 99, true);
    row("8 dB cos2", 8, 0, true, 0.125, 97.0, 99, true);
    row("15 dB dot .10", 15, 0, false, 0.10, 99.9, 99, true);
    row("15 dB dot .16", 15, 0, false, 0.16, 99.9, 99, true);
    {   // noise only, 20 s: false pairs and the CPU time of 20 s at 2.5 MS/s on this thread
        const Sig s = make(-100, 20, 4242, 0, false, 0, false);
        const Run r = decode(s);
        const double fps = r.det.size() / s.dur;
        printf("%-14s %8s %8s %8.3f %9s  ident '%s'\n", "noise 20 s", "-", "-", fps, "0.05", r.ident.c_str());
        printf("CPU: %.2f s for 20 s of 2.5 MS/s on one thread (ref 1.76 s)\n", r.cpu);
        CHECK(fps <= 0.05, "noise only: %.3f false pairs/s", fps);
        CHECK(r.ident.empty(), "noise only: ident '%s'", r.ident.c_str());
#ifndef _WIN32   // 1.76 s is xng's figure on a Linux/macOS machine; the shared MinGW runners are not comparable
        CHECK(r.cpu <= 1.76, "CPU %.2f s for 20 s", r.cpu);
#endif
    }
    return testSummary("test_dme_bench");
}

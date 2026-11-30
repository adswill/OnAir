// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Scanner learning engine (4.9): per-bin noise thresholds, activity by hour of week, mode prior, cooperative pairs, persistence, size cap.
#include "dect2/scan/learn.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <sstream>
#include <vector>
using namespace dect2::scan;
#include "../common/test_util.h"

static uint32_t rngState = 4242;
static float uni() { rngState = rngState * 1664525u + 1013904223u; return ((float)(rngState >> 8) + 0.5f) / (float)(1u << 24); }
static float gauss() { return std::sqrt(-2.0f * std::log(uni())) * std::cos(6.2831853f * uni()); }

static const double kDay = 86400.0, kHour = 3600.0;
static const double kT0 = 20000.0 * kDay;   // a Unix-time midnight

static void thresholdAdaptsToNoise() {
    Learn L;
    for (int s = 0; s < 400; s++) {
        std::vector<float> x = {-80.0f + 6.0f * gauss(), -80.0f + 0.5f * gauss()};
        L.observe(x, s);
    }
    CHECK(L.thresholdDb(0) > L.thresholdDb(1) + 10.0f, "noisy bin %.1f vs quiet bin %.1f", L.thresholdDb(0), L.thresholdDb(1));
    CHECK(L.thresholdDb(1) < -75.0f && L.thresholdDb(1) > -82.0f, "quiet threshold %.1f stays low", L.thresholdDb(1));
    CHECK(L.thresholdDb(9) == L.params().noise.fallbackDb, "unseen bin uses the fallback");
}

static void widebandBurstDoesNotPoison() {
    Learn L;
    const int N = 64;
    for (int s = 0; s < 300; s++) {
        std::vector<float> x(N);
        for (auto& v : x) v = -85.0f + 2.0f * gauss();
        L.observe(x, s);
    }
    std::vector<float> before;
    for (int i = 0; i < N; i++) before.push_back(L.thresholdDb(i));
    std::vector<float> burst(N, -50.0f);
    L.observe(burst, 300);
    float worst = 0;
    for (int i = 0; i < N; i++) worst = std::max(worst, std::fabs(L.thresholdDb(i) - before[i]));
    CHECK(worst < 1.0f, "burst moved a threshold by %.2f dB", worst);
    for (int s = 301; s < 400; s++) {   // a floor that really rises is learned in the end
        std::vector<float> x(N);
        for (auto& v : x) v = -70.0f + 2.0f * gauss();
        L.observe(x, s);
    }
    CHECK(L.thresholdDb(5) > before[5] + 8.0f, "a lasting rise is learned: %.1f -> %.1f", before[5], L.thresholdDb(5));
}

static void histogramPredictsBusyHour() {
    Learn L;
    for (int d = 0; d < 14; d++) L.recordHit(118.1e6, kT0 + d * kDay + 9.2 * kHour, 20, "am", "voice");
    const double now = kT0 + 14 * kDay;
    const double busy = L.pNow(118.1e6, now + 9.5 * kHour), quiet = L.pNow(118.1e6, now + 15.0 * kHour);
    CHECK(busy > 0.8 && quiet < 0.1, "busy hour %.2f, quiet hour %.2f", busy, quiet);
    CHECK(L.pNow(121.5e6, now + 9.5 * kHour) == 0, "unknown channel is 0");
    auto w = L.weights({118.1e6, 121.5e6}, now + 9.5 * kHour);
    CHECK(w.size() == 2 && w[0] > w[1] && w[1] > 0, "weights order a busy channel first and keep a floor");
}

static void decayForgetsOldPattern() {
    Learn L;
    for (int d = 0; d < 7; d++) L.recordHit(156.8e6, kT0 + d * kDay + 9.2 * kHour, 5, "fm", "voice");
    for (int d = 56; d < 63; d++) L.recordHit(156.8e6, kT0 + d * kDay + 20.2 * kHour, 5, "fm", "voice");
    const double now = kT0 + 63 * kDay;
    const double old = L.pNow(156.8e6, now + 9.5 * kHour), cur = L.pNow(156.8e6, now + 20.5 * kHour);
    CHECK(cur > 0.7 && old < 0.05, "new pattern %.2f, old pattern %.3f", cur, old);
}

static void proofOrderLearnsMode() {
    Learn L;
    double t = kT0;
    const char* seq[] = {"am", "ssb", "am", "am", "dmr", "am", "ssb", "am"};
    for (const char* m : seq) L.recordHit(7.1e6, t += 600, 10, m, std::string(m) + "-sync");
    auto o = L.proofOrder(7.1e6);
    CHECK(o.size() == 3 && o[0] == "am" && o[1] == "ssb" && o[2] == "dmr", "order wrong (%zu entries, first %s)", o.size(), o.empty() ? "-" : o[0].c_str());
    const ChannelStat* c = L.channel(7.1e6);
    CHECK(c && c->mode == "am" && c->proof == "am-sync" && c->hits == 8 && std::fabs(c->airtimeS - 80) < 1e-6, "channel summary");
    CHECK(L.proofOrder(9.9e6).empty(), "unknown channel has no order");
}

static void partnersFound() {
    Learn L;
    for (int i = 0; i < 10; i++) {
        const double t = kT0 + i * 600.0;
        L.recordHit(121.9e6, t, 8, "am", "voice");        // ground
        L.recordHit(118.3e6, t + 2.0, 8, "am", "voice");   // tower, 2 s later
        L.recordHit(127.0e6, t + 300.0, 8, "am", "voice");   // unrelated
    }
    auto p = L.partners(121.9e6);
    CHECK(p.size() == 1 && std::fabs(p[0].freqHz - 118.3e6) < 1, "partner of ground: %zu found", p.size());
    auto q = L.partners(118.3e6);
    CHECK(q.size() == 1 && std::fabs(q[0].freqHz - 121.9e6) < 1, "partnership is symmetric");
    CHECK(L.partners(127.0e6).empty(), "unrelated channel has no partner");
}

static void saveLoadRoundTrip() {
    Learn A;
    for (int s = 0; s < 50; s++) A.observe({-80.0f + gauss(), -70.0f + 3.0f * gauss(), -90.0f}, s);
    for (int i = 0; i < 6; i++) {
        A.recordHit(121.9e6, kT0 + i * kDay + 9 * kHour, 8, "am", "voice");
        A.recordHit(118.3e6, kT0 + i * kDay + 9 * kHour + 1.5, 6, "am", "voice");
    }
    A.recordHit(118.3e6, kT0 + 7 * kDay, 4, "dmr", "dmr-sync");
    std::stringstream ss;
    A.save(ss, "Dubai home", "SN 1");
    const std::string text = ss.str();
    Learn B;
    std::istringstream in(text);
    CHECK(B.load(in, "Dubai home", "SN 1"), "load accepted");
    CHECK(B.channelCount() == 2 && B.bins() == 3, "channels %zu bins %zu", B.channelCount(), B.bins());
    const double now = kT0 + 8 * kDay + 9.3 * kHour;
    CHECK(std::fabs(B.pNow(121.9e6, now) - A.pNow(121.9e6, now)) < 0.01, "prediction survives: %.3f vs %.3f", B.pNow(121.9e6, now), A.pNow(121.9e6, now));
    CHECK(std::fabs(B.thresholdDb(1) - A.thresholdDb(1)) < 0.05f, "threshold survives");
    CHECK(B.proofOrder(118.3e6) == A.proofOrder(118.3e6) && B.proofOrder(118.3e6).size() == 2, "mode order survives");
    CHECK(B.partners(121.9e6).size() == 1, "pair survives");
    std::istringstream bad1(text), bad2(text);
    Learn C;
    CHECK(!C.load(bad1, "Other place", "SN 1") && !C.load(bad2, "Dubai home", "SN 2") && C.channelCount() == 0, "another place or radio refused");
    // merging: loading the same file again adds the counts instead of replacing them
    std::istringstream again(text);
    B.load(again, "Dubai home", "SN 1");
    CHECK(B.channel(121.9e6)->hits == 12, "merge adds hits: %u", B.channel(121.9e6)->hits);
    CHECK(Learn::fileName("Dubai home", "SN 1") == "learn_Dubai_home_SN_1.txt", "file name %s", Learn::fileName("Dubai home", "SN 1").c_str());
}

static void sizeCap() {
    LearnParams p;
    p.maxChannels = 50;
    p.maxPairs = 100;
    Learn L(p);
    for (int c = 0; c < 200; c++) {
        const int n = c < 20 ? 30 : 1;   // the first 20 channels are the busy ones
        for (int i = 0; i < n; i++) L.recordHit(100e6 + c * 25e3, kT0 + c * 10.0 + i * kHour, 5, "am", "voice");
    }
    std::stringstream ss;
    L.save(ss, "x", "y");
    Learn B(p);
    CHECK(B.load(ss, "x", "y"), "capped file loads");
    CHECK(B.channelCount() <= 50, "file holds %zu channels", B.channelCount());
    int busyKept = 0;
    for (int c = 0; c < 20; c++) busyKept += B.channel(100e6 + c * 25e3) != nullptr;
    CHECK(busyKept == 20, "busy channels kept: %d of 20", busyKept);
    CHECK(L.channelCount() <= 50 * 5 / 4 + 1, "memory bounded at %zu", L.channelCount());
}

int main() {
    thresholdAdaptsToNoise();
    widebandBurstDoesNotPoison();
    histogramPredictsBusyHour();
    decayForgetsOldPattern();
    proofOrderLearnsMode();
    partnersFound();
    saveLoadRoundTrip();
    sizeCap();
    return testSummary("scan_learn");
}

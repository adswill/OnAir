// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The fast-scan hooks on sweep::SweepSource: the defaults change nothing, and FastScanner::run calls scanBegin once, retuneFast per hop and
// scanEnd once, also when the source fails mid-scan.
#include "dect2/fastscan/plan.h"
#include "dect2/fastscan/scanner.h"
#include <algorithm>
#include <cstdio>

using namespace dect2;
using namespace dect2::fastscan;
static int gFail = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); gFail++; } } while (0)

// A driver that overrides only retune(): the hooks keep the old behaviour
class PlainSource : public sweep::SweepSource {
public:
    explicit PlainSource(double rate) : rate_(rate) {}
    bool retune(double, std::string&) override { retunes++; return true; }
    size_t capture(cf32* out, size_t n) override { for (size_t i = 0; i < n; i++) out[i] = cf32(0.f, 0.f); return n; }
    double sampleRate() const override { return rate_; }
    int retunes = 0;
private:
    double rate_;
};

// Counts every hook; retuneFast uses the default (which calls retune) unless failAt says to fail from that call on
class CountingSource : public PlainSource {
public:
    using PlainSource::PlainSource;
    bool scanBegin(const sweep::ScanHints& h) override { begins++; hints = h; return true; }
    bool retuneFast(double hz, std::string& e) override {
        fast++;
        if (failAt >= 0 && fast > failAt) return false;
        return sweep::SweepSource::retuneFast(hz, e);
    }
    void scanEnd() override { ends++; }
    int begins = 0, fast = 0, ends = 0, failAt = -1;
    sweep::ScanHints hints;
};

static void testDefaults() {
    PlainSource s(2.4e6);
    sweep::ScanHints h;
    std::string err;
    CHECK(s.scanBegin(h) == false);
    CHECK(s.retuneFast(100e6, err) && s.retunes == 1);
    s.scanEnd();
    CHECK(s.retunes == 1);
}

static void testScanCalls() {
    const RadioProfile& rtl = radioProfile("rtlsdr");
    FastScanConfig c;
    c.plan.bands = {{102e6, 104e6}};
    c.threads = 1;
    FastScanner fs; std::string err;
    CHECK(fs.configure(c, rtl, err));
    const FastPlan& p = fs.plan();
    CountingSource src(p.rateHz);
    RunHooks hk; hk.maxPasses = 2;
    std::atomic<bool> cancel{false};
    CHECK(fs.run(src, &cancel, hk, err));
    CHECK(src.begins == 1);
    CHECK(src.ends == 1);
    CHECK(src.fast >= (int)p.hops.size());   // one pass visits every hop
    CHECK(src.retunes == src.fast);          // the default retuneFast forwards every hop to retune
    CHECK(src.hints.dwellSec == p.dwellSec);
    double lo = p.hops.front().centerHz, hi = lo;
    for (const Hop& h : p.hops) { lo = std::min(lo, h.centerHz); hi = std::max(hi, h.centerHz); }
    CHECK(src.hints.lowHz == lo && src.hints.highHz == hi);
    printf("scan calls: begin %d, retuneFast %d, scanEnd %d over %zu hops\n", src.begins, src.fast, src.ends, p.hops.size());
}

static void testScanFailure() {
    const RadioProfile& rtl = radioProfile("rtlsdr");
    FastScanConfig c;
    c.plan.bands = {{102e6, 104e6}};
    c.threads = 1;
    FastScanner fs; std::string err;
    CHECK(fs.configure(c, rtl, err));
    CountingSource src(fs.plan().rateHz);
    src.failAt = 2;
    RunHooks hk; hk.maxPasses = 2;
    std::atomic<bool> cancel{false};
    CHECK(!fs.run(src, &cancel, hk, err));
    CHECK(src.begins == 1);
    CHECK(src.ends == 1);
}

int main() {
    testDefaults();
    testScanCalls();
    testScanFailure();
    if (gFail) { printf("%d failure(s)\n", gFail); return 1; }
    printf("scan hooks: all checks passed\n");
    return 0;
}

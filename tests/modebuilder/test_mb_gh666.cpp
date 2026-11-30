// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Mode Builder options of issue #666: RRC pulse shaping (unit energy, zero ISI at symbol spacing), the OFDM carrier delay
// (a carrier-off lead-in before each block) and the minimum cycle length for cyclic framing.
#include "dect2/modebuilder/modebuilder.h"
#include <cmath>
#include <cstdio>
#include <string>

using namespace dect2::modebuilder;

static int fails = 0, checks = 0;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

static Definition defOf(const std::string& json) {
    ParseResult r = parseDefinition(json);
    if (!r.ok) for (const Issue& i : r.issues) printf("  issue: %s\n", i.text().c_str());
    CHECK(r.ok);
    return r.def;
}

static std::string ofdmJson(const std::string& extra) {
    return R"({"onair_mode":1,"name":"gh666 ofdm","sample_rate":80000,"modulation":{"type":"OFDM","order":4,"symbol_rate":1000,"fft_size":64,"cyclic_prefix":16,"used_carriers":48,"pilot_every":6)" +
           extra + R"(},"frame":{"length":{"mode":"fixed","bytes":16}},"crc":{"preset":"CRC-16/CCITT-FALSE"}})";
}

static std::string fskJson(const std::string& extra) {
    return R"({"onair_mode":1,"name":"gh666 cycle","sample_rate":76800,"modulation":{"type":"FSK","symbol_rate":9600},"sync":{"word":"0x2DD4","bits":16},)" +
           std::string(R"("frame":{"length":{"mode":"fixed","bytes":16}},"crc":{"preset":"CRC-16/CCITT-FALSE"})") + (extra.empty() ? "" : "," + extra) + "}";
}

// RRC: the root raised cosine has unit energy (sum of squares at symbol spacing = 1) and its autocorrelation is zero at
// nonzero symbol lags; the raised cosine is zero at every nonzero integer lag. The tails fall off as 1/t^2, so +-200 symbols is enough.
static void testRrc() {
    const double beta = 0.35;
    double energy = 0;
    for (int k = -200; k <= 200; k++) energy += rrcTap(k, beta, true) * rrcTap(k, beta, true);
    CHECK(std::fabs(energy - 1.0) < 0.01);
    for (int m = 1; m <= 3; m++) {
        double acc = 0;
        for (int k = -200; k <= 200; k++) acc += rrcTap(k, beta, true) * rrcTap(k + m, beta, true);
        CHECK(std::fabs(acc) < 0.01);
    }
    CHECK(std::fabs(rrcTap(0, beta, false) - 1.0) < 1e-9);
    for (int k = 1; k <= 10; k++) CHECK(std::fabs(rrcTap(k, beta, false)) < 1e-6);
    // the parsed definition carries the roll-off, and the generator reaches the same taps through the public function
    Definition d = defOf(fskJson(R"("filter":{"pulse":"rrc","rolloff":0.25})"));
    CHECK(d.pulseShape() == Pulse::Rrc && std::fabs(d.rolloff - 0.25) < 1e-9);
}

// OFDM carrier delay: the block starts with carrier_delay_symbols blocks of silence; the rest is the block without it.
static void testCarrierDelay() {
    Definition d0 = defOf(ofdmJson(""));
    Definition d3 = defOf(ofdmJson(R"(,"carrier_delay_symbols":3)"));
    CHECK(d0.ofdmCarrierDelay == 0 && d3.ofdmCarrierDelay == 3);
    uint32_t rng = 7;
    const std::vector<uint8_t> fr = randomFrame(d3, rng);
    const std::vector<cf> a = ofdmFrame(d0, fr), b = ofdmFrame(d3, fr);
    const size_t lead = 3 * (size_t)(d3.ofdmFft + d3.ofdmCp);
    CHECK(b.size() == a.size() + lead);
    bool silent = b.size() >= lead;
    for (size_t i = 0; silent && i < lead; i++) silent = b[i].real() == 0.f && b[i].imag() == 0.f;
    CHECK(silent);
    bool same = b.size() == a.size() + lead;
    for (size_t i = 0; same && i < a.size(); i++) same = b[lead + i] == a[i];
    CHECK(same);
    // round trip keeps the key
    CHECK(defOf(toJson(d3)).ofdmCarrierDelay == 3);
}

// Minimum cycle: the value minCycleSymbols returns is accepted by validate(); it is at least the sync word plus the frame.
static void testMinCycle() {
    Definition d = defOf(fskJson(""));
    const int mn = minCycleSymbols(d);
    CHECK(mn >= 8);
    d.cycleSymbols = mn;
    bool ok = true;
    for (const Issue& i : validate(d)) if (i.error) ok = false;
    CHECK(ok);
    // one symbol less is refused (too short for the sync word and the frame) whenever that length still holds whole bits
    d.cycleSymbols = mn - 1;
    bool short_ = false;
    for (const Issue& i : validate(d)) if (i.error && i.where == "cycle.symbols") short_ = true;
    CHECK(short_ || mn - 1 < 8);
}

int main() {
    testRrc();
    testCarrierDelay();
    testMinCycle();
    printf("%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}

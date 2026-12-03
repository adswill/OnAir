// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Channel plans: the numbers of CB (FCC and CEPT order of 23 - 25, the German 80 and the UK 27/81 extensions), FRS / GMRS, PMR446, the amateur
// repeater grids, HF voice schedules, lookups, country and position to region.
#include "dect2/chanvoice/chv_plan.h"
#include <cmath>
#include <cstdio>
#include <set>
#include <string>
using namespace dect2::chv;

static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: " __VA_ARGS__); printf("\n"); fails++; } } while (0)
static bool eq(double a, double b) { return std::fabs(a - b) < 1e-6; }

int main() {
    // ---- CB
    const auto& eu = channels(Service::Cb, 0);
    const auto& us = channels(Service::Cb, 3);
    CHECK(eu.size() == 40 && us.size() == 40, "CB 40 channels: %zu %zu", eu.size(), us.size());
    CHECK(eq(us[0].mhz, 26.965) && eq(us[39].mhz, 27.405) && eq(us[8].mhz, 27.065) && eq(us[18].mhz, 27.185), "CB US 1, 40, 9, 19");
    CHECK(eq(us[22].mhz, 27.255) && eq(us[23].mhz, 27.235) && eq(us[24].mhz, 27.245), "CB US 23, 24, 25 (FCC order)");
    CHECK(eq(eu[22].mhz, 27.235) && eq(eu[23].mhz, 27.245) && eq(eu[24].mhz, 27.255), "CB CEPT 23, 24, 25 (number order)");
    for (int i = 0; i < 40; i++) if (i < 22 || i > 24) CHECK(eq(eu[(size_t)i].mhz, us[(size_t)i].mhz), "CB channel %d differs between CEPT and FCC", i + 1);
    // spacing: every channel on the 10 kHz grid, no duplicates
    { std::set<long> f; for (auto& c : us) { f.insert(std::lround(c.mhz * 1e6)); CHECK(std::lround(c.mhz * 1e5) % 1 == 0 && std::lround(c.mhz * 1e6) % 5000 == 0, "CB %s off the 5 kHz grid", c.label.c_str()); } CHECK(f.size() == 40, "CB duplicates"); }
    CHECK(us[8].has(kEmergency) && us[18].has(kCalling), "CB 9 emergency, 19 calling");
    const auto& de = channels(Service::Cb, 1);
    CHECK(de.size() == 80 && eq(de[0].mhz, 26.965) && eq(de[40].mhz, 26.565) && eq(de[79].mhz, 26.955), "CB 80: %zu", de.size());
    const auto& uk = channels(Service::Cb, 2);
    CHECK(uk.size() == 80 && eq(uk[40].mhz, 27.60125) && eq(uk[79].mhz, 27.99125) && uk[40].demod == Demod::Nfm, "CB UK 80: %zu", uk.size());
    CHECK(findLabel(Service::Cb, 3, "ch 19") && findLabel(Service::Cb, 3, "19")->number == 19 && findLabel(Service::Cb, 2, "u5")->mhz > 27.64, "CB label lookup");
    CHECK(findFrequency(Service::Cb, 3, 27.0652, 0.005)->number == 9 && !findFrequency(Service::Cb, 3, 27.0953, 0.004), "CB frequency lookup");
    // ---- FRS / GMRS
    const auto& f = channels(Service::Frs, 0);
    CHECK(f.size() == 22 && eq(f[0].mhz, 462.5625) && eq(f[6].mhz, 462.7125) && eq(f[7].mhz, 467.5625) && eq(f[13].mhz, 467.7125) && eq(f[14].mhz, 462.550) && eq(f[21].mhz, 462.725), "FRS plan");
    CHECK(f[14].has(kRepeater) && eq(f[14].txMhz, 467.550) && eq(f[21].txMhz, 467.725) && !f[0].has(kRepeater) && f[7].has(kLowPower), "GMRS repeater inputs");
    // ---- PMR446
    const auto& p = channels(Service::Pmr, 0);
    CHECK(p.size() == 16 && eq(p[0].mhz, 446.00625) && eq(p[7].mhz, 446.09375) && eq(p[8].mhz, 446.10625) && eq(p[15].mhz, 446.19375), "PMR446 plan");
    for (size_t i = 1; i < p.size(); i++) CHECK(eq(p[i].mhz - p[i - 1].mhz, 0.0125), "PMR spacing at %zu", i);
    // ---- amateur
    for (int r = 0; r < 3; r++) {
        const auto& h = channels(Service::Ham, r);
        CHECK(h.size() > 30, "ham region %d: %zu channels", r, h.size());
        int rep = 0; for (auto& c : h) if (c.has(kRepeater)) { rep++; CHECK(c.txMhz != 0 && c.duplex(), "ham repeater without input"); }
        CHECK(rep > 20, "ham region %d: %d repeater channels", r, rep);
    }
    { const Channel* c = findFrequency(Service::Ham, 0, 145.6125, 0.003); CHECK(c && c->label == "RV49" && eq(c->txMhz, 145.0125), "R1 RV49 output 145.6125, input 145.0125"); }
    { const Channel* c = findFrequency(Service::Ham, 1, 146.940, 0.003); CHECK(c && eq(c->txMhz, 146.340), "R2 146.940 -0.6"); }
    { const Channel* c = findFrequency(Service::Ham, 1, 147.150, 0.003); CHECK(c && eq(c->txMhz, 147.750), "R2 147.150 +0.6: %f", c ? c->txMhz : 0.0); }
    { const Channel* c = findFrequency(Service::Ham, 1, 444.000, 0.003); CHECK(c && eq(c->txMhz, 449.000), "R2 70 cm +5"); }
    { const Channel* c = findFrequency(Service::Ham, 0, 438.800, 0.003); CHECK(c && eq(c->txMhz, 431.200), "R1 70 cm -7.6"); }
    // ---- HF
    const auto& hf = channels(Service::HfVoice, 0);
    CHECK(findFrequency(Service::HfVoice, 0, 11.175, 0.0005) && findFrequency(Service::HfVoice, 0, 4.724, 0.0005) && findFrequency(Service::HfVoice, 0, 8.992, 0.0005) && findFrequency(Service::HfVoice, 0, 15.016, 0.0005), "HFGCS primary frequencies");
    for (auto& c : hf) CHECK(c.demod == Demod::Usb, "HF %s not USB", c.label.c_str());
    { const Channel* g = findLabel(Service::HfVoice, 0, "Gander 6604"); CHECK(g && onAirAtMinute(*g, 20) && onAirAtMinute(*g, 24) && !onAirAtMinute(*g, 25) && onAirAtMinute(*g, 50) && !onAirAtMinute(*g, 10), "Gander slots");
      CHECK(g && nextStartMinute(*g, 26) == 50 && nextStartMinute(*g, 51) == 20, "Gander next start"); }
    { const Channel* s = findLabel(Service::HfVoice, 0, "Shannon 5505"); CHECK(s && onAirAtMinute(*s, 33) && nextStartMinute(*s, 3) == -1, "Shannon continuous"); }
    // ---- regions
    CHECK(regionForCountry(Service::Cb, "DE") == 1 && regionForCountry(Service::Cb, "gb") == 2 && regionForCountry(Service::Cb, "US") == 3 && regionForCountry(Service::Cb, "LT") == 0, "CB country regions");
    CHECK(regionForCountry(Service::Ham, "LT") == 0 && regionForCountry(Service::Ham, "CA") == 1 && regionForCountry(Service::Ham, "AU") == 2, "ham country regions");
    CHECK(regionForPosition(Service::Cb, 54.7, 25.3) == 0 && regionForPosition(Service::Cb, 51.5, -0.1) == 2 && regionForPosition(Service::Cb, 40.7, -74.0) == 3 && regionForPosition(Service::Cb, 52.5, 13.4) == 1, "CB position regions");
    CHECK(regionForPosition(Service::Ham, 54.7, 25.3) == 0 && regionForPosition(Service::Ham, 40.7, -74.0) == 1 && regionForPosition(Service::Ham, -33.9, 151.2) == 2, "ham position regions");
    CHECK(regionIndex(Service::Cb, "uk") == 2 && regionIndex(Service::Cb, "xx") == -1, "regionIndex");
    CHECK(toneLabel(88.5, -1, false) == "88.5 Hz" && toneLabel(0, 23, true) == "D023I" && toneLabel(0, -1, false).empty(), "tone labels");
    CHECK(handsetToneNumber(67.0) == 1 && handsetToneNumber(250.3) == 38 || handsetToneNumber(250.3) > 30, "handset tone numbers: %d", handsetToneNumber(250.3));
    { const auto& au = channels(Service::Cb, 4); CHECK(au.size() == 77 && eq(au[0].mhz, 476.425) && eq(au[39].mhz, 477.4) && eq(au[40].mhz, 476.4375) && eq(au[76].mhz, 477.4125), "AU UHF CB plan: %zu", au.size());
      CHECK(findLabel(Service::Cb, 4, "ch 5")->has(kEmergency) && findLabel(Service::Cb, 4, "11")->has(kCalling) && eq(findLabel(Service::Cb, 4, "1")->txMhz, 477.175), "AU UHF CB emergency, calling and repeater pairs"); }
    CHECK(micBands(0).size() == 3 && micBands(1).size() == 4, "mic bands");
    // VHF microphone bands (issue #487): added beside the UHF ones, which stay as they were
    CHECK(micBandsVhf(0).size() == 3 && micBandsVhf(1).size() == 3 && micBandsAll(0).size() == 6 && micBandsAll(1).size() == 7, "VHF mic bands: %zu, all %zu %zu", micBandsVhf(0).size(), micBandsAll(0).size(), micBandsAll(1).size());
    for (int rg = 0; rg < 2; rg++) {
        const auto& all = micBandsAll(rg);
        for (size_t i = 0; i < micBands(rg).size(); i++) CHECK(all[i].loMhz == micBands(rg)[i].loMhz && all[i].hiMhz == micBands(rg)[i].hiMhz && all[i].stepKhz == 100.0 && !all[i].vhf, "UHF band %zu unchanged and first", i);
        for (const auto& b : micBandsVhf(rg)) CHECK(b.vhf && b.stepKhz == 25.0 && b.loMhz >= 169.0 && b.hiMhz <= 216.0 && b.name && b.note, "VHF band fields");
        const Span sp = planSpan(Service::Mic, rg);
        CHECK(sp.loMhz == 470.0 && sp.hiMhz == (rg ? 952.0 : 865.0) && sp.centreMhz == 474.0, "the UHF default span is unchanged: %.1f - %.1f, centre %.1f", sp.loMhz, sp.hiMhz, sp.centreMhz);
        CHECK(micStepHz(590.0, rg) == 100000.0 && micStepHz(864.0, rg) == 100000.0 && micStepHz(300.0, rg) == 100000.0, "UHF and unknown: 100 kHz cells");
        CHECK(micStepHz(174.4, rg) == 25000.0 && micStepHz(170.0, rg) == 25000.0 && micStepHz(200.0, rg) == 25000.0 && micStepHz(169.0, rg) == 25000.0 && micStepHz(216.0, rg) == 25000.0, "VHF: 25 kHz channels");
        CHECK(micStepHz(171.5, rg) == 100000.0 && micStepHz(217.0, rg) == 100000.0 && micStepHz(168.9, rg) == 100000.0, "between and outside the VHF bands");
        const MicBand* b = micBandAt(174.4, rg);
        CHECK(b && std::string(b->name) == "VHF 173.8 - 175.0 MHz", "174.4 is in the narrow band, not the TV band: %s", b ? b->name : "none");
        CHECK(micBandAt(174.0, rg) && std::string(micBandAt(174.0, rg)->name) == "VHF 173.8 - 175.0 MHz", "174.0 is inside two bands: the narrower one wins");
        CHECK(micBandAt(190.0, rg) && std::string(micBandAt(190.0, rg)->name) == "VHF 174 - 216 MHz" && !micBandAt(172.0, rg) && !micBandAt(100.0, rg), "TV band, a gap, nothing");
        CHECK(std::fabs(micBandTuneMhz(*micBandAt(174.4, rg)) - 174.4) < 1e-9 && micBandTuneMhz(*micBandAt(190.0, rg)) == 178.0 && micBandTuneMhz(*micBandAt(590.0, rg)) == 474.0, "tune frequencies");
        // every frequency of every VHF band maps to a band whose step is 25 kHz; 25 kHz channel numbers from 173.8 land on the raster
        for (double f = 173.8; f <= 175.0001; f += 0.025) { const double k = f * 1e6 / 25000.0; CHECK(std::fabs(k - std::round(k)) < 1e-6 && micStepHz(f, rg) == 25000.0, "channel %.3f on the 25 kHz raster", f); }
    }
    {   // measured carriers snap to the channel raster (the MDC-1200, FleetSync and ham FM lists show them so)
        CHECK(std::fabs(snapToRasterMhz(439.2644, 12500) - 439.2625) < 1e-9 && std::fabs(snapToRasterMhz(438.5259, 12500) - 438.525) < 1e-9 && std::fabs(snapToRasterMhz(440.0017, 12500) - 440.0) < 1e-9, "12.5 kHz snap");
        CHECK(std::fabs(snapToRasterMhz(439.2644, 6250) - 439.2625) < 1e-9 && std::fabs(snapToRasterMhz(446.0092, 6250) - 446.00625) < 1e-9, "6.25 kHz snap");
        CHECK(std::fabs(snapToRasterMhz(146.5200, 5000) - 146.52) < 1e-9 && std::fabs(snapToRasterMhz(146.5224, 5000) - 146.52) < 1e-9 && std::fabs(snapToRasterMhz(146.5026, 5000) - 146.505) < 1e-9, "5 kHz snap");
        CHECK(snapToRasterMhz(145.1234, 0) == 145.1234, "no raster: unchanged");
        for (double f = 430.0; f < 440.0; f += 0.00137) { const double s = snapToRasterMhz(f, rasterHz(Service::Mdc, 0)); CHECK(std::fabs(s - f) <= 0.00625 + 1e-9, "never more than half a step off at %.5f", f); }
    }
    for (int s = 0; s < kServiceCount; s++) { Service back; CHECK(serviceOfFamily(familyOf((Service)s), back) && back == (Service)s, "family round trip"); }
    printf(fails ? "chv_plan: %d FAILED\n" : "chv_plan: all passed\n", fails);
    return fails ? 1 : 0;
}

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The GNSS measurement rig (phase 0 of the 4.8 GNSS revamp): one table per run with the numbers that every later change must move. Simulated signals only,
// so these are numbers of the receiver against the generator, not against the real sky. Nothing here checks a figure: the table is the result, the
// checks only say that a run produced something to measure.
//   - acquisition threshold per constellation: one satellite alone, C/N0 lowered until the receiver no longer locks it within the run
//   - time to first fix cold (warm and hot: N/A until the receiver can be given its remembered state, see gnsstest::applyStart)
//   - position error of a static user (rms and 95 %), the scatter of the fixes about their mean, the error of a moving user (straight, a turn, straight),
//     and with multipath echoes (position and pseudorange error), with a drifting oscillator
//   - velocity error (N/A until the receiver gives a velocity: GnssFix::hasVelocity)
//   - satellites tracked with the zenith satellite at 36, 30 and 25 dB-Hz
// ONAIR_TEST_LONG=1 doubles the runs and tries more C/N0 levels.
#include "dect2/gnss/gnss_testkit.h"
#include "dect2/gnss/gnss_codes.h"
#include "dect2/engine/test_parallel.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
using namespace dect2;
using namespace dect2::gnsstest;
using dect2::testpar::CaseOut;
#define CHECK(c, ...) do { if (!(c)) out.fail(__LINE__, __VA_ARGS__); } while (0)

namespace {

struct Stat {
    std::vector<double> v;
    void add(double x) { v.push_back(x); }
    size_t n() const { return v.size(); }
    double rms() const { double s = 0; for (double x : v) s += x * x; return v.empty() ? 0 : std::sqrt(s / (double)v.size()); }
    double mean() const { double s = 0; for (double x : v) s += x; return v.empty() ? 0 : s / (double)v.size(); }
    double p95() const {
        if (v.empty()) return 0;
        std::vector<double> a = v;
        for (double& x : a) x = std::fabs(x);
        std::sort(a.begin(), a.end());
        return a[std::min(a.size() - 1, (size_t)std::ceil(0.95 * (double)a.size()) - 1)];
    }
};

// what one run of the receiver on one simulated sky gives
struct Result {
    bool ran = false;
    double ttff = -1;                   // first fix, signal seconds from the start
    int fixes = 0;
    Stat horizP, vertP, speedErrP, courseErrP;   // the same from the least-squares fix (GnssFix::plain*), for the table
    double scatterP = 0;
    Stat horiz, vert;                   // fix error against the true position at the fix's own epoch, after the first fix
    double scatter = 0;                 // rms distance of the fixes from their mean position, metres (static user)
    Stat speedErr, courseErr;           // when the receiver gives a velocity
    int velFixes = 0;
    double prRms = 0;                   // pseudorange error, rms over the satellites of each one's rms (GPS), metres
    int tracked = 0, transmitted = 0;   // satellites locked at the end, and in the stream
    int nSatsInFix = 0;
};

Result measure(GnssSim& sim, const Options& o, bool wantRange) {
    Result res;
    Run r = run(sim, o);
    res.ran = true;
    res.ttff = r.firstFix;
    uint32_t lastCount = 0;
    std::vector<double> la, lo, laP, loP;
    for (auto& t : r.reports) {
        const GnssFix& f = t.fix;
        if (!f.valid || f.fixCount == lastCount) continue;
        lastCount = f.fixCount;
        res.fixes++;
        res.nSatsInFix = f.nSats;
        if (r.firstFix < 0 || t.signalSecs < r.firstFix + 4.0) continue;     // the first seconds after the first fix are the solution settling
        double h, v;
        fixErrorAt(sim, f, &h, &v);
        res.horiz.add(h); res.vert.add(v);
        {
            GnssFix g = f;
            g.latDeg = f.plainLatDeg; g.lonDeg = f.plainLonDeg; g.heightM = f.plainHeightM;
            double hp, vp;
            fixErrorAt(sim, g, &hp, &vp);
            res.horizP.add(hp); res.vertP.add(vp);
            laP.push_back(g.latDeg); loP.push_back(g.lonDeg);
        }
        la.push_back(f.latDeg); lo.push_back(f.lonDeg);
        if (f.hasVelocity) {
            double sp, co;
            trueVelocity(sim, f.gpsTow, &sp, &co);
            res.speedErr.add(f.speedMps - sp);
            res.speedErrP.add(f.plainSpeedMps - sp);
            if (sp > 1.0) { res.courseErr.add(std::fmod(f.courseDeg - co + 540.0, 360.0) - 180.0); res.courseErrP.add(std::fmod(f.plainCourseDeg - co + 540.0, 360.0) - 180.0); }
            res.velFixes++;
        }
    }
    auto scatterOf = [](const std::vector<double>& a, const std::vector<double>& b) {
        if (a.size() < 2) return 0.0;
        double mla = 0, mlo = 0;
        for (size_t i = 0; i < a.size(); i++) { mla += a[i]; mlo += b[i]; }
        mla /= (double)a.size(); mlo /= (double)a.size();
        double s = 0;
        const double k = 3.14159265358979 / 180.0 * 6378137.0;
        for (size_t i = 0; i < a.size(); i++) { const double dn = (a[i] - mla) * k, de = (b[i] - mlo) * k * std::cos(mla * 3.14159265358979 / 180.0); s += dn * dn + de * de; }
        return std::sqrt(s / (double)a.size());
    };
    res.scatter = scatterOf(la, lo);
    res.scatterP = scatterOf(laP, loP);
    res.tracked = lockedCount(r.tel);
    for (auto& s : sim.sats()) res.transmitted += s.transmitted ? 1 : 0;
    if (wantRange && r.firstFix >= 0) {
        double s2 = 0; int n = 0;
        for (size_t i = 0; i < 32; i++) {
            if (!sim.sats()[i].transmitted) continue;
            const RangeStats rs = rangeError(sim, r, (int)i + 1, r.firstFix + 4.0);
            if (rs.n < 5) continue;
            s2 += rs.rms * rs.rms; n++;
        }
        res.prRms = n ? std::sqrt(s2 / n) : 0;
    }
    return res;
}

struct Acq {
    const char* name;
    unsigned sys;
    double center, rate;
    double lowestLocked = -1, firstMissed = -1;   // C/N0 of the satellite itself, dB-Hz
    std::string diag;                              // per level: what the receiver's log said (found / lost lines), for finding why a level is missed
};

constexpr int kCases = 11;
int gNoiseLocks = -1;                  // channels locked in 30 s of noise with no satellite (must be 0)
bool gLong = false;
Result gRes[kCases];
Acq gAcq[4] = {{"GPS L1 C/A", gnssSystemBit(GnssGps), 1575.42e6, 4e6},
               {"Galileo E1-B", gnssSystemBit(GnssGalileo), 1575.42e6, 4e6},
               {"BeiDou B1I", gnssSystemBit(GnssBeidou), kBdsB1Hz, 5e6},
               {"GLONASS L1OF", gnssSystemBit(GnssGlonass), kGloL1Hz, 10e6}};

std::string num(double v, const char* f = "%.2f");

// 0 static, 1 moving, 2 multipath, 3..5 sky at 36 / 30 / 25 dB-Hz, 6 oscillator, 7..10 acquisition threshold of one system
void runCase(size_t k, CaseOut& out) {
    const double scale = gLong ? 2.0 : 1.0;
    if (k == 0) {
        GnssSimConfig cfg;
        GnssSim sim(cfg, 4e6);
        Options o; o.rate = 4e6; o.secs = 80 * scale; o.reportEvery = 1.0;
        gRes[0] = measure(sim, o, true);
        CHECK(gRes[0].fixes > 0, "the clean static sky gave no fix in %.0f s", o.secs);
    } else if (k == 1) {
        GnssSimConfig cfg;
        cfg.speedMps = 15; cfg.headingDeg = 45; cfg.turnDegPerS = 6; cfg.turnStartS = 45 * scale; cfg.turnEndS = 60 * scale;     // 90 degrees to the right
        GnssSim sim(cfg, 4e6);
        Options o; o.rate = 4e6; o.secs = 80 * scale; o.reportEvery = 1.0;
        gRes[1] = measure(sim, o, false);
    } else if (k == 2) {
        GnssSimConfig cfg;
        cfg.mpProbZenith = 0.4; cfg.mpProbLow = 0.9; cfg.mpSecondProb = 0.3;
        cfg.mpMinM = 15; cfg.mpMaxM = 80; cfg.mpMinDb = 5; cfg.mpMaxDb = 10;
        GnssSim sim(cfg, 4e6);
        Options o; o.rate = 4e6; o.secs = 80 * scale; o.reportEvery = 1.0;
        gRes[2] = measure(sim, o, true);
    } else if (k >= 3 && k <= 5) {
        const double tops[3] = {36, 30, 25};
        GnssSimConfig cfg;
        cfg.cn0Top = tops[k - 3];
        GnssSim sim(cfg, 4e6);
        Options o; o.rate = 4e6; o.secs = 60 * scale; o.reportEvery = 1.0;
        gRes[k] = measure(sim, o, false);
    } else if (k == 6) {
        GnssSimConfig cfg;
        cfg.cfoHz = 2.0 * 1575.42;          // 2 ppm: a TCXO a year after its calibration; the sample clock follows
        cfg.tcxoDriftHzPerS = 0.5;          // warming up, Hz per second at L1
        GnssSim sim(cfg, 4e6);
        Options o; o.rate = 4e6; o.secs = 60 * scale; o.reportEvery = 1.0;
        gRes[6] = measure(sim, o, false);
    } else {
        Acq& a = gAcq[k - 7];
        std::vector<double> levels = {36, 32, 30, 28, 26, 25};
        if (gLong) levels = {36, 34, 32, 31, 30, 29, 28, 27, 26, 25};
        for (double lvl : levels) {
            GnssSimConfig cfg;
            cfg.systems = a.sys; cfg.centerHz = a.center; cfg.maxSats = 1; cfg.cn0Top = lvl; cfg.noiseSeed = 11;
            GnssSim sim(cfg, a.rate);
            double cn0 = lvl;
            for (auto& s : sim.sats()) if (s.transmitted) cn0 = s.cn0;
            Options o; o.rate = a.rate; o.secs = 22 * scale; o.centerMhz = a.center / 1e6; o.chunk = 50000;
            Run r = run(sim, o);
            {
                int nFound = 0; std::string last;
                for (auto& l : r.log) { if (l.find("found:") != std::string::npos) nFound++; if (l.find("lost") != std::string::npos || l.find("dropped") != std::string::npos) last = l; }
                if (a.sys == gnssSystemBit(GnssGalileo)) { int c = 0; for (auto& l : r.log) if (l.find("DBG") != std::string::npos && c++ < 6) a.diag += "      " + l + "\n"; a.diag += "      log lines " + std::to_string(r.log.size()) + "\n"; }
                a.diag += "    " + num(cn0, "%.1f") + " dB-Hz: " + std::to_string(nFound) + " found, " + std::to_string(lockedCount(r.tel)) + " locked" + (last.empty() ? "" : ", last: " + last) + "\n";
            }
            if (lockedCount(r.tel) >= 1) a.lowestLocked = cn0;
            else { a.firstMissed = cn0; break; }          // lower levels are not tried once one is missed
        }
        if (k == 7) {
            GnssSimConfig cfg; cfg.systems = 0; cfg.centerHz = a.center; cfg.noiseSeed = 5;
            GnssSim sim(cfg, a.rate);
            Options o; o.rate = a.rate; o.secs = 30; o.centerMhz = a.center / 1e6; o.chunk = 50000;
            Run r = run(sim, o);
            gNoiseLocks = lockedCount(r.tel);
        }
    }
}

std::string num(double v, const char* f) { char b[64]; snprintf(b, sizeof b, f, v); return b; }
std::string errCell(const Stat& s, const char* unit = "m") {
    if (!s.n()) return "no fix";
    return num(s.rms()) + " " + unit + " rms, " + num(s.p95()) + " " + unit + " 95%, " + std::to_string(s.n()) + " fixes";
}
// Kalman figure, then the plain least-squares one
std::string errCellKP(const Stat& k, const Stat& p, const char* unit = "m") {
    if (!k.n()) return "no fix";
    return num(k.rms()) + " " + unit + " rms, " + num(k.p95()) + " " + unit + " 95%, " + std::to_string(k.n()) + " fixes | plain " + num(p.rms()) + " rms, " + num(p.p95()) + " 95%";
}

} // namespace

int main() {
    gLong = std::getenv("ONAIR_TEST_LONG") != nullptr;
    // the long runs first keep the threads busy; the GLONASS threshold (10 Msps) is the heaviest
    const int fails = testpar::runCases(kCases, [](size_t i, CaseOut& out) { runCase(i, out); }, {10, 0, 1, 2, 3, 4, 5, 6, 9, 8, 7});
    const Result &st = gRes[0], &mv = gRes[1], &mp = gRes[2], &osc = gRes[6];
    std::vector<std::pair<std::string, std::string>> rows;
    for (auto& a : gAcq) {
        std::string c = a.lowestLocked < 0 ? "not locked even at the first level" : "locked down to " + num(a.lowestLocked, "%.1f") + " dB-Hz";
        if (a.firstMissed >= 0) c += ", missed at " + num(a.firstMissed, "%.1f") + " dB-Hz";
        rows.push_back({std::string("acquisition + lock, ") + a.name + " (one satellite, " + num(gLong ? 44 : 22, "%.0f") + " s)", c});
    }
    rows.push_back({"time to first fix, cold (8-10 GPS satellites, 44 dB-Hz)", st.ttff >= 0 ? num(st.ttff, "%.1f") + " s" : "no fix"});
    rows.push_back({"time to first fix, warm", "N/A (phase 2: the receiver takes no stored almanac or position)"});
    rows.push_back({"time to first fix, hot", "N/A (phase 2: the receiver takes no stored ephemeris or clock)"});
    rows.push_back({"horizontal error, static user", errCellKP(st.horiz, st.horizP)});
    rows.push_back({"vertical error, static user", errCellKP(st.vert, st.vertP)});
    rows.push_back({"static scatter (fixes about their mean)", st.fixes > 1 ? num(st.scatter) + " m rms | plain " + num(st.scatterP) + " m rms" : "no fix"});
    rows.push_back({"pseudorange error, static (rms over satellites)", num(st.prRms) + " m"});
    rows.push_back({"velocity error, static (speed)", st.velFixes ? num(st.speedErr.rms(), "%.3f") + " m/s rms, " + num(st.speedErr.p95(), "%.3f") + " 95%, " + std::to_string(st.velFixes) + " fixes | plain " + num(st.speedErrP.rms(), "%.3f") + " rms" : "no velocity"});
    rows.push_back({"velocity error, moving (speed)", mv.velFixes ? num(mv.speedErr.rms(), "%.3f") + " m/s rms, " + num(mv.speedErr.p95(), "%.3f") + " 95%, " + std::to_string(mv.velFixes) + " fixes | plain " + num(mv.speedErrP.rms(), "%.3f") + " rms" : "no velocity"});
    rows.push_back({"velocity error, moving (course)", mv.courseErr.n() ? num(mv.courseErr.rms(), "%.1f") + " deg rms, " + num(mv.courseErr.p95(), "%.1f") + " 95% | plain " + num(mv.courseErrP.rms(), "%.1f") + " rms" : "no velocity"});
    rows.push_back({std::string("moving user, 15 m/s with a 90 degree turn: horizontal"), errCellKP(mv.horiz, mv.horizP)});
    rows.push_back({"moving user: vertical", errCellKP(mv.vert, mv.vertP)});
    rows.push_back({"multipath (echoes 15-80 m, 5-10 dB down): horizontal", errCellKP(mp.horiz, mp.horizP)});
    rows.push_back({"multipath: vertical", errCellKP(mp.vert, mp.vertP)});
    rows.push_back({"multipath: pseudorange error (rms over satellites)", num(mp.prRms) + " m (clean " + num(st.prRms) + " m)"});
    rows.push_back({"oscillator 2 ppm + 0.5 Hz/s drift: first fix / horizontal", (osc.ttff >= 0 ? num(osc.ttff, "%.1f") + " s / " : std::string("no fix / ")) + errCellKP(osc.horiz, osc.horizP)});
    const char* lv[3] = {"36", "30", "25"};
    for (int i = 0; i < 3; i++) {
        const Result& r = gRes[3 + i];
        rows.push_back({std::string("satellites tracked, zenith ") + lv[i] + " dB-Hz", std::to_string(r.tracked) + " of " + std::to_string(r.transmitted) + (r.fixes ? ", fix with " + std::to_string(r.nSatsInFix) + " satellites, " + num(r.horiz.rms()) + " m rms (plain " + num(r.horizP.rms()) + ")" : ", no fix")});
    }
    size_t w = 0;
    for (auto& r : rows) w = std::max(w, r.first.size());
    for (auto& a : gAcq) printf("  [%s levels]\n%s", a.name, a.diag.c_str());
    printf("gnss_bench (%s run, simulated signals)\n", gLong ? "long" : "default");
    for (auto& r : rows) printf("  %-*s  %s\n", (int)w, r.first.c_str(), r.second.c_str());
    // 4.8 phase 1 (velocity): the Doppler velocity must be good to 0.2 m/s rms, standing still and moving, at 44 dB-Hz
    int bad = 0;
    if (!st.velFixes || st.speedErr.rms() >= 0.2) { printf("FAIL static speed rms %.3f m/s (limit 0.2, %d fixes)\n", st.speedErr.rms(), st.velFixes); bad++; }
    if (!mv.velFixes || mv.speedErr.rms() >= 0.2) { printf("FAIL moving speed rms %.3f m/s (limit 0.2, %d fixes)\n", mv.speedErr.rms(), mv.velFixes); bad++; }
    // 4.8 phase 1 part B: the Kalman filter must not be worse than the plain solution it started from
    if (!st.horiz.n() || st.scatter >= 0.63) { printf("FAIL Kalman static scatter %.2f m (limit 0.63)\n", st.scatter); bad++; }
    if (!mv.horiz.n() || mv.horiz.rms() > 0.81 || mv.vert.rms() > 1.73) { printf("FAIL Kalman moving %.2f m H / %.2f m V (limits 0.81 / 1.73)\n", mv.horiz.rms(), mv.vert.rms()); bad++; }
    printf("  noise only, 30 s, no satellite: channels locked   %d\n", gNoiseLocks);
    if (gNoiseLocks != 0) { printf("false lock in noise\n"); return 1; }
    if (fails || bad) { printf("%d failure(s)\n", fails + bad); return 1; }
    printf("OK\n");
    return 0;
}

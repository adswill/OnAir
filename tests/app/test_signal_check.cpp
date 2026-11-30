// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Signal check verdict: one case per doctor code, the order of the checks, and the carried fix (app/ui/signal_check_logic.h).
#include "../../app/ui/signal_check_logic.h"
#include <cstdio>
#include <initializer_list>
using namespace signalcheck;
using dect2::doctor::Code;
using dect2::doctor::Finding;
using dect2::doctor::Report;
static int fails = 0;
static void check(bool ok, const char* w) { if (!ok) { printf("FAIL: %s\n", w); fails++; } }

static Report reportOf(std::initializer_list<Code> codes) {
    Report r;
    for (Code c : codes) {
        Finding f;
        f.code = c;
        f.text = "finding";
        r.findings.push_back(f);
    }
    r.valid = true;
    return r;
}

int main() {
    // one case per code
    check(signalVerdict(reportOf({Code::Clipping}), false).problem == Problem::Overload, "clipping -> Overload");
    check(signalVerdict(reportOf({Code::NoSignal}), false).problem == Problem::NoSignal, "no signal -> No signal");
    check(signalVerdict(reportOf({Code::WeakSignal}), false).problem == Problem::Weak, "weak -> Weak");
    check(signalVerdict(reportOf({Code::OffCentre}), false).problem == Problem::OffCentre, "off-centre -> Off centre");
    check(signalVerdict(reportOf({Code::RateTooNarrow}), false).problem == Problem::RateTooNarrow, "too narrow -> Rate too narrow");
    check(signalVerdict(reportOf({Code::WrongMode}), false).problem == Problem::WrongMode, "wrong mode -> Wrong mode");
    check(signalVerdict(reportOf({Code::UsbDrops}), false).problem == Problem::Drops, "usb drops -> Drops");
    check(signalVerdict(reportOf({Code::CpuDrops}), false).problem == Problem::Drops, "cpu drops -> Drops");
    check(signalVerdict(reportOf({Code::Interferer}), false).problem == Problem::Interferer, "interferer -> Interferer");

    // codes that never decide the verdict
    check(signalVerdict(reportOf({Code::DcSpike}), false).problem == Problem::Ok, "dc spike alone -> OK");
    check(signalVerdict(reportOf({Code::IqImbalance}), false).problem == Problem::Ok, "iq imbalance alone -> OK");
    check(signalVerdict(reportOf({Code::LooksFine}), false).problem == Problem::Ok, "looks fine -> OK");
    check(signalVerdict(Report{}, false).problem == Problem::Ok, "no findings -> OK");
    check(signalVerdict(Report{}, false).word == "OK", "OK word");
    check(signalVerdict(reportOf({Code::DcSpike, Code::LooksFine}), false).tone == Tone::Good, "OK tone is good");

    // order: first real problem wins
    check(signalVerdict(reportOf({Code::WeakSignal, Code::Clipping}), false).problem == Problem::Overload, "clipping beats weak signal");
    check(signalVerdict(reportOf({Code::WeakSignal, Code::NoSignal}), false).problem == Problem::NoSignal, "no signal beats weak signal");
    check(signalVerdict(reportOf({Code::Interferer, Code::OffCentre}), false).problem == Problem::OffCentre, "off-centre beats interferer");
    check(signalVerdict(reportOf({Code::CpuDrops, Code::WrongMode}), false).problem == Problem::WrongMode, "wrong mode beats drops");
    check(signalVerdict(reportOf({Code::Interferer, Code::UsbDrops}), false).problem == Problem::Drops, "drops beat interferer");
    check(signalVerdict(reportOf({Code::Clipping}), true).problem == Problem::Radio, "radio problem beats clipping");
    check(signalVerdict(reportOf({Code::Clipping}), true).tone == Tone::Bad, "radio problem is bad");
    check(signalVerdict(Report{}, true).problem == Problem::Radio, "radio problem with no findings");

    // tones
    check(signalVerdict(reportOf({Code::Clipping}), false).tone == Tone::Bad, "overload is bad");
    check(signalVerdict(reportOf({Code::WeakSignal}), false).tone == Tone::Warn, "weak is a warning");

    // the fix and its number come from the chosen finding
    Report r = reportOf({Code::WeakSignal, Code::Clipping});
    r.findings[1].fix = dect2::doctor::Fix::LowerGain;
    r.findings[1].value = 6;
    Verdict v = signalVerdict(r, false);
    check(v.fix == dect2::doctor::Fix::LowerGain, "clipping fix carried");
    check(v.value == 6, "clipping fix number carried");
    check(v.code == Code::Clipping, "chosen code carried");
    check(v.cause == "finding", "cause is the finding's line");

    {   // the card: closed draws nothing; the details carry the measurements and the drops flag
        CardState cs;
        check(!showsCard(cs), "closed card draws nothing");
        cs.open = true;
        check(!showsCard(cs), "open card without a result waits");
        cs.have = true;
        check(showsCard(cs), "open card with a result draws");
        dect2::doctor::Report r; r.valid = true; r.m.rmsDbfs = -20; r.m.strongestHz = 1500; r.m.strongestBwHz = 200000;
        const Details d = details(r, true);
        check(d.levelDbfs == -20 && d.offsetKhz == 1.5 && d.bwKhz == 200 && d.drops, "details carry the measurements and drops");
    }

    if (fails == 0) printf("signal_check: all passed\\n");
    return fails ? 1 : 0;
}

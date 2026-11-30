// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Scan radio pool: roles, catch dispatch, parking, loss, queue order (core/include/dect2/scan/radio_pool.h).
#include "dect2/scan/radio_pool.h"
#include "dect2/scan/session.h"
#include "dect2/sweep/sweep.h"
#include <cstdio>
#include <string>
#include <vector>
using namespace dect2::scan;
static int fails = 0;
static void check(bool ok, const char* w) { if (!ok) { printf("FAIL: %s\n", w); fails++; } }

static RadioCaps caps(double bw, double hop, double lo = 24e6, double hi = 1.7e9) { return {bw, hop, lo, hi}; }
static Catch mk(double f, bool data = false, int prio = 0, int64_t at = 0) {
    Catch c; c.freqHz = f; c.mode = "nfm"; c.bandwidthHz = 12500; c.prerollMs = 500; c.dataMode = data; c.priority = prio; c.atMs = at; return c;
}

static void rolesAutoAssign() {
    RadioPool p;
    p.addRadio(1, caps(2e6, 5));
    check(p.scannerId() == 1 && p.radios()[0].role == RadioRole::Scan, "single radio scans");
    p.addRadio(2, caps(20e6, 1));        // faster sweeper takes over
    p.addRadio(3, caps(2e6, 8));
    check(p.scannerId() == 2, "fastest sweeper scans");
    check(p.find(1)->role == RadioRole::Listen && p.find(3)->role == RadioRole::Decode, "others listen and decode");
    p.setEnabled(3, false);
    check(p.find(3)->role == RadioRole::Off, "disabled radio is off");
}
static void catchGoesToFreeListener() {
    RadioPool p;
    p.addRadio(1, caps(20e6, 1)); p.addRadio(2, caps(2e6, 5));
    Dispatch d = p.onCatch(mk(118e6));
    check(d.kind == Dispatch::Kind::Assigned && d.radioId == 2, "listener takes the catch");
    check(!p.scannerParked() && !p.find(1)->busy, "scanner keeps sweeping");
    check(p.find(2)->task.prerollMs == 500 && p.find(2)->task.freqHz == 118e6, "task carries frequency and preroll");
    p.release(2);
    check(!p.find(2)->busy, "released");
}
static void dataModeGoesToDecoder() {
    RadioPool p;
    p.addRadio(1, caps(20e6, 1)); p.addRadio(2, caps(2e6, 5)); p.addRadio(3, caps(2e6, 6));
    check(p.find(2)->role == RadioRole::Listen && p.find(3)->role == RadioRole::Decode, "roles");
    check(p.onCatch(mk(1090e6, true)).radioId == 3, "data to decoder");
    check(p.onCatch(mk(118e6, false)).radioId == 2, "voice to listener");
}
static void noFreeListenerParksScanner() {
    RadioPool p;
    p.addRadio(1, caps(20e6, 1));
    Dispatch d = p.onCatch(mk(118e6));
    check(d.kind == Dispatch::Kind::Parked && d.radioId == 1 && p.scannerParked(), "single radio parks");
    p.release(1);
    check(!p.scannerParked(), "scanner resumes");
    p.addRadio(2, caps(2e6, 5));
    p.onCatch(mk(118e6));               // listener busy
    d = p.onCatch(mk(119e6));
    check(d.kind == Dispatch::Kind::Parked && d.radioId == 1, "listener busy: scanner parks");
}
static void outOfRangeSkipped() {
    RadioPool p;
    p.addRadio(1, caps(20e6, 1, 24e6, 1.7e9)); p.addRadio(2, caps(2e6, 5, 24e6, 500e6));
    check(p.onCatch(mk(5e6)).kind == Dispatch::Kind::Skipped && p.queued() == 0, "below every range");
    Dispatch d = p.onCatch(mk(900e6));  // only the scanner covers it
    check(d.kind == Dispatch::Kind::Parked && d.radioId == 1, "only scanner covers: parks");
}
static void releaseOnLoss() {
    RadioPool p;
    p.addRadio(1, caps(20e6, 1)); p.addRadio(2, caps(2e6, 5)); p.addRadio(3, caps(2e6, 6));
    p.onCatch(mk(118e6));
    check(p.find(2)->busy, "listener busy");
    check(p.removeRadio(2), "removed");
    check(p.find(2) == nullptr, "gone");
    bool moved = false;
    for (const auto& r : p.radios()) moved = moved || (r.busy && r.task.freqHz == 118e6);
    check(moved && p.queued() == 0, "task reassigned");
    check(p.removeRadio(1), "scanner removed");
    p.release(3);
    check(p.scannerId() == 3, "scanner lost: another radio scans once free");
    check(!p.removeRadio(99), "unknown id");
    RadioPool q;                        // last radio lost: the task waits
    q.addRadio(1, caps(20e6, 1));
    q.onCatch(mk(118e6));
    q.removeRadio(1);
    check(q.queued() == 1 && q.scannerId() == -1, "task waits with no radio");
    q.addRadio(4, caps(20e6, 1));
    check(q.queued() == 0 && q.find(4)->task.freqHz == 118e6, "task resumes on a new radio");
}
static void queueByPriority() {
    RadioPool p;
    p.addRadio(1, caps(20e6, 1)); p.addRadio(2, caps(2e6, 5));
    p.onCatch(mk(100e6, false, 0, 1));  // takes the listener
    p.onCatch(mk(101e6, false, 0, 2));  // parks the scanner
    check(p.onCatch(mk(102e6, false, 1, 5)).kind == Dispatch::Kind::Queued, "queued");
    p.onCatch(mk(103e6, false, 5, 6));
    p.onCatch(mk(104e6, false, 1, 3));  // same priority as 102 but earlier
    check(p.queued() == 3, "three waiting");
    p.release(2);
    check(p.find(2)->task.freqHz == 103e6, "highest priority first");
    p.release(2);
    check(p.find(2)->task.freqHz == 104e6, "then earlier time");
    p.release(2);
    check(p.find(2)->task.freqHz == 102e6, "then the rest");
}
// records every retune the pool asks of a radio; capture is not used by the pool
struct FakeSource : dect2::sweep::SweepSource {
    std::vector<double> tunes;
    bool ok = true;
    bool retune(double centerHz, std::string&) override { tunes.push_back(centerHz); return ok; }
    size_t capture(dect2::cf32*, size_t) override { return 0; }
    double sampleRate() const override { return 2e6; }
};
static void PoolRetunesListener() {
    RadioPool p;
    FakeSource scanSrc, listenSrc;
    p.addRadio(1, caps(20e6, 1)); p.addRadio(2, caps(2e6, 5));
    p.setSource(1, &scanSrc); p.setSource(2, &listenSrc);
    p.onCatch(mk(118e6));                                   // listener takes it
    check(listenSrc.tunes.size() == 1 && listenSrc.tunes[0] == 118e6, "listener retuned to the catch");
    check(scanSrc.tunes.empty() && p.find(2)->lastRetuneOk, "scanner not retuned, retune result kept");
    p.onCatch(mk(119e6));                                   // listener busy: scanner parks on it
    check(scanSrc.tunes.size() == 1 && scanSrc.tunes[0] == 119e6, "parked scanner retuned");
    p.onCatch(mk(120e6));                                   // nothing free: queued
    p.release(2);                                           // queue drains onto the listener
    check(listenSrc.tunes.size() == 2 && listenSrc.tunes[1] == 120e6, "queued catch retunes on drain");
    listenSrc.ok = false;
    p.release(2);
    p.onCatch(mk(122e6));
    check(listenSrc.tunes.back() == 122e6 && !p.find(2)->lastRetuneOk, "failed retune is reported");
    RadioPool q;                                            // no source attached: model only, no retune
    q.addRadio(1, caps(20e6, 1));
    q.onCatch(mk(118e6));
    check(q.find(1)->busy && !q.find(1)->lastRetuneOk, "radio without source is model only");
}
static void sessionBasics() {
    ScanSession s;
    s.addRadio(1); s.addRadio(1); s.addBand({118e6, 137e6, 25e3, "am"});
    s.openChannel({118.1e6, "am", 2, 0}); s.logHit({10, 118.1e6, "am", 2, "voice", 4000});
    check(s.radios.size() == 1 && s.bands.size() == 1 && s.hitsAt(118.1e6).size() == 1, "session");
    s.closeChannel(118.1e6);
    check(s.channels.empty(), "channel closed");
}
int main() {
    rolesAutoAssign(); catchGoesToFreeListener(); dataModeGoesToDecoder(); noFreeListenerParksScanner();
    outOfRangeSkipped(); releaseOnLoss(); queueByPriority(); PoolRetunesListener(); sessionBasics();
    if (!fails) printf("OK\n");
    return fails ? 1 : 0;
}

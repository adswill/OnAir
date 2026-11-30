// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
#include "scan/radios_vm.h"
#include <cstdio>
using namespace radiosvm;
using R = dect2::scan::RadioRole;
static int gFail = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); gFail++; } } while (0)

static RadioIn rtl() { RadioIn r; r.id = 0; r.name = "RTL-SDR V4"; r.serial = "00000001"; r.board = "RTL-SDR V4"; r.maxRateHz = 3.2e6; r.minFreqHz = 24e6; r.maxFreqHz = 1766e6; return r; }
static RadioIn hackrf() { RadioIn r; r.id = 1; r.name = "HackRF Pro"; r.serial = "0000abcd"; r.board = "HackRF Pro"; r.maxRateHz = 20e6; r.minFreqHz = 1e6; r.maxFreqHz = 6e9; return r; }

static const Card* cardFor(const std::vector<Card>& cs, int id) { for (const Card& c : cs) if (c.id == id) return &c; return nullptr; }

int main() {
    // two radios: the fastest sweeper (HackRF, native sweep) scans even though it is listed second
    Board b;
    b.sync({rtl(), hackrf()});
    CHECK(b.pool().radios().size() == 2);
    CHECK(b.autoRoles());
    CHECK(b.pool().scannerId() == 1);
    auto cs = b.cards();
    CHECK(cs.size() == 2 && cs[0].id == 0 && cs[1].id == 1);
    CHECK(cs[1].role == R::Scan && cs[1].task == Card::Task::Sweeping);
    CHECK(cs[0].role == R::Listen && cs[0].task == Card::Task::Idle);
    CHECK(cs[0].name == "RTL-SDR V4" && cs[0].serial == "00000001");
    CHECK(cs[0].range == "24.0 - 1766.0 MHz");
    CHECK(!cs[0].usable.empty() && cs[0].usable.find("MHz") != std::string::npos);
    CHECK(radiosvm::sweepMhzPerSec(hackrf()) > radiosvm::sweepMhzPerSec(rtl()));

    // a role picked by the user calls the pool, turns Auto roles off and moves the scanner
    b.setRole(0, R::Scan);
    CHECK(!b.autoRoles());
    CHECK(b.pool().find(0)->role == R::Scan);
    CHECK(b.pool().find(1)->role == R::Listen);   // the old scanner is demoted, not removed
    CHECK(b.pool().scannerId() == 0);
    b.setRole(1, R::Decode);
    CHECK(b.pool().find(1)->role == R::Decode && b.pool().find(0)->role == R::Scan);
    // a manual role survives a re-sync with the same radios
    b.sync({rtl(), hackrf()});
    CHECK(b.pool().find(1)->role == R::Decode && !b.autoRoles());

    // Off disables the radio and its card says so; a role brings it back
    b.setRole(1, R::Off);
    CHECK(b.pool().find(1)->role == R::Off && !b.pool().find(1)->enabled);
    CHECK(cardFor(b.cards(), 1)->task == Card::Task::Off);
    b.setRole(1, R::Listen);
    CHECK(b.pool().find(1)->enabled && b.pool().find(1)->role == R::Listen);

    // Auto roles back on: the fastest sweeper scans again; a radio the user switched Off stays Off
    b.setRole(1, R::Off);
    b.setAuto(true);
    CHECK(b.autoRoles() && b.pool().find(1)->role == R::Off);
    CHECK(b.pool().find(0)->role == R::Scan);   // only one enabled radio: it scans
    b.setRole(1, R::Listen);
    b.setAuto(true);
    CHECK(b.pool().scannerId() == 1);

    // a catch goes to the listener; its card shows the task with frequency and mode
    b.setAuto(false);
    b.setRole(0, R::Listen);
    b.setRole(1, R::Scan);
    dect2::scan::Catch c;
    c.freqHz = 461.0375e6;
    c.mode = "dmr";
    c.bandwidthHz = 12500;
    const dect2::scan::Dispatch d = b.pool().onCatch(c);
    CHECK(d.kind == dect2::scan::Dispatch::Kind::Assigned && d.radioId == 0);
    cs = b.cards();
    CHECK(cs[0].task == Card::Task::Listening && cs[0].freq == "461.0375" && cs[0].mode == "dmr");
    b.pool().release(0);
    CHECK(cardFor(b.cards(), 0)->task == Card::Task::Idle);

    // a radio that goes away is removed from the pool and its cards; a new one is added
    b.sync({hackrf()});
    CHECK(b.pool().radios().size() == 1 && b.cards().size() == 1 && b.cards()[0].id == 1);
    b.sync({rtl(), hackrf()});
    CHECK(b.pool().radios().size() == 2);

    // no radio: no cards, no pool entries
    b.sync({});
    CHECK(b.cards().empty() && b.pool().radios().empty());

    if (gFail == 0) printf("test_scan_radios_vm: all checks passed\n");
    return gFail ? 1 : 0;
}

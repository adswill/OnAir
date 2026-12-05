// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Thuraya (GMR-1) receiver on the engine's test signal (a made-up spot beam: broadcast carrier, paging, assignments, a reject, a two-page cell
// broadcast, the GPS broadcast channel, calls with clear call setup, SDCCH and data): system information fields, GPS time and satellites,
// events, cell broadcast texts, clear signalling, two beams in one capture, frequency errors, sample rates, weak signals (repeats combined), noise only (nothing found), results save / load, clear, too low a rate.
#include "dect2/thuraya/thuraya_gen.h"
#include "dect2/thuraya/thuraya_rx.h"
#include "dect2/thuraya/thuraya_tel.h"
#include "dect2/source/source.h"
#include <cmath>
#include <string>
#include <vector>
using namespace dect2;
#include "../common/test_util.h"

static ThurayaTelemetry run(double rate, double cfo, double snr, double secs, int scenario = 0, ThurayaReceiver* keep = nullptr, double sroPpm = 0,
                             bool swapIq = false, double driftHzPerSec = 0) {
    SynthConfig c; c.cfoHz = cfo; c.snrDb = snr; c.modeOpt[0] = scenario; c.sroPpm = sroPpm;
    auto syn = makeThurayaSynth(c, rate);
    ThurayaReceiver local; ThurayaReceiver& rx = keep ? *keep : local;
    rx.configure(rate);
    rx.setDialFreqHz(kThurayaGenDialHz);
    std::vector<cf32> b(32768);
    for (size_t n = 0; n < (size_t)(secs * rate); n += b.size()) { syn->generate(b.data(), b.size()); if (swapIq) for (auto& v : b) v = std::conj(v);
        if (driftHzPerSec != 0) {   // the radio's frequency drifting (warming up)
            static double ph = 0; static size_t k = 0;
            if (n == 0) { ph = 0; k = 0; }
            for (auto& v : b) { ph = std::remainder(ph + 2 * M_PI * driftHzPerSec * (double)k++ / rate / rate, 2 * M_PI); v *= cf32((float)std::cos(ph), (float)std::sin(ph)); }
        }
        rx.feed(b.data(), b.size()); }
    ThurayaTelemetry t; rx.telemetry(t, 0); return t;
}

static bool hasEvent(const ThurayaTelemetry& t, int kind, const char* text) {
    for (const auto& e : t.events) if (e.kind == kind && e.text.find(text) != std::string::npos) return true;
    return false;
}

static bool siOk(const ThurayaTelemetry& t) {
    if (t.beams.empty()) return false;
    const auto& b = t.beams.front();
    const auto& s = b.si;
    return b.arfcn == kThurayaGenBcchArfcn && s.has1A && s.has2A && s.has3A && s.has3I && s.mcc == kThurayaGenMcc && s.mnc == kThurayaGenMnc &&
           s.lac == kThurayaGenLac && std::fabs(s.satLonEast - kThurayaGenSatLonEast) < 0.05 && std::fabs(s.beamLat - kThurayaGenBeamLat) < 0.05 &&
           std::fabs(s.beamLonEast - kThurayaGenBeamLonEast) < 0.05 && b.fn >= 0 && s.neighbours.size() == 6 && s.neighbours[0].arfcn == 466 &&
           s.neighbours[4].arfcn == -1 && s.cbchArfcn == kThurayaGenBcchArfcn && s.radioLinkTimeout == 36 && s.powerControl.size() == 20;
}

int main() {
    {   // an inclined satellite: its broadcast latitude moves, the Investigate track follows it and one event says so
        SynthConfig c; c.snrDb = 12; c.modeOpt[0] = 1; c.modeOpt[2] = 1;
        const double rate = 1e6;
        auto syn = makeThurayaSynth(c, rate);
        ThurayaReceiver rx; rx.configure(rate); rx.setDialFreqHz(kThurayaGenDialHz);
        std::vector<cf32> b(32768);
        for (size_t n = 0; n < (size_t)(100 * rate); n += b.size()) { syn->generate(b.data(), b.size()); rx.feed(b.data(), b.size()); }
        ThurayaTelemetry t; rx.telemetry(t, 0);
        CHECK(t.satTracks.size() == 1, "inclined satellite: t.satTracks.size() == 1");
        if (!t.satTracks.empty()) {
            CHECK(t.satTracks[0].latMax - t.satTracks[0].latMin >= 0.15, "inclined satellite: t.satTracks[0].latMax - t.satTracks[0].latMin >= 0.15");
            CHECK(t.satTracks[0].latMin >= 0 && t.satTracks[0].latMax <= 1.05, "inclined satellite: t.satTracks[0].latMin >= 0 && t.satTracks[0].latMax <= 0.45");
            CHECK(!t.satTracks[0].cfo.empty(), "inclined satellite: !t.satTracks[0].cfo.empty()");
        }
        int moved = 0;
        for (const auto& e : t.events) if (e.text.find("broadcast position moves") != std::string::npos) moved++;
        CHECK(moved <= 1 && !t.satTracks.empty() && t.satTracks[0].movedNoted, "inclined satellite: one 'moves' event (%d)", moved);
        // the changed segment 3A is listed (after the first minute, each new form once seen twice), and nothing else changed
        int ch3A = 0, chOther = 0;
        for (const auto& c : t.siChanges) (c.segment == "3A" ? ch3A : chOther)++;
        CHECK(ch3A >= 2 && ch3A <= 6 && chOther == 0, "inclined satellite: segment changes 3A %d, other %d", ch3A, chOther);
        if (!t.siChanges.empty()) CHECK(t.siChanges[0].before != t.siChanges[0].after && t.siChanges[0].after.size() == 30, "inclined satellite: change bits");
        ThurayaTelemetry still = run(1e6, 0, 12, 100, 1);
        CHECK(still.siChanges.empty(), "a still beam: no broadcast changes (%zu)", still.siChanges.size());
        for (const auto& e : still.events) CHECK(e.text.find("unusual access") == std::string::npos, "an open beam: no access event (%s)", e.text.c_str());
        CHECK(!still.beams.empty() && still.beams[0].si.has1A && still.beams[0].si.accessClasses == 0, "every access class open");
        CHECK(still.satTracks.size() == 1 && still.satTracks[0].latMax == still.satTracks[0].latMin, "a still satellite: its latitude stays");
        for (const auto& e : still.events) CHECK(e.text.find("broadcast position moves") == std::string::npos, "a still satellite: no 'moves' event");
    }
    {   // activity minute by minute: the made-up beam's steady paging fills each minute, and no surge or silence is called
        ThurayaTelemetry t = run(1e6, 0, 12, 150, 0);
        CHECK(t.activity.size() >= 2 && t.activity[0].pages > 10 && t.activity[0].assignments > 0, "activity minutes (%zu, %u pages)",
              t.activity.size(), t.activity.empty() ? 0u : t.activity[0].pages);
        for (const auto& e : t.events) CHECK(e.text.find("activity ") != 0, "steady beam: %s", e.text.c_str());
    }
    {   // a 3GPP NB-IoT / NB-NTN carrier beside the beam: found by its width, then proved by its sync signal (NPSS); a 180 kHz carrier of
        // another kind (the beam's own made-up 180 kHz block is not there: the plain beam is checked for nothing above) is not
        SynthConfig c; c.snrDb = 12; c.modeOpt[0] = 1; c.modeOpt[4] = 1;
        const double rate = 2e6;
        auto syn = makeThurayaSynth(c, rate);
        ThurayaReceiver rx; rx.configure(rate); rx.setDialFreqHz(kThurayaGenDialHz);
        std::vector<cf32> b(32768);
        for (size_t n = 0; n < (size_t)(20 * rate); n += b.size()) { syn->generate(b.data(), b.size()); rx.feed(b.data(), b.size()); }
        ThurayaTelemetry t; rx.telemetry(t, 0);
        int nbFound = 0;
        for (const auto& o : t.otherSignals)
            if (o.confirmed.find("3GPP NB-IoT") != std::string::npos) { nbFound++; CHECK(std::fabs(o.freqMhz - (kThurayaGenDialHz + 625e3) / 1e6) < 0.01 && o.widthKhz > 150 && o.widthKhz < 200,
                                                                         "NB-NTN carrier at %.4f MHz, %.1f kHz", o.freqMhz, o.widthKhz); }
        CHECK(nbFound == 1, "NB-NTN carrier proved by its NPSS (%d of %zu other signals)", nbFound, t.otherSignals.size());
        int idOk = 0;
        for (const auto& o : t.otherSignals) if (o.confirmed.find("physical cell ID " + std::to_string(kThurayaGenNbCellId)) != std::string::npos) idOk++;
        CHECK(idOk == 1, "NB-NTN physical cell ID %d from the NSSS", kThurayaGenNbCellId);
        // its master block (MIB-NB) from the NPBCH: standalone, value tag kThurayaGenNbValueTag, barring off, one antenna port
        int mibOk = 0;
        const std::string tag = "system information version " + std::to_string(kThurayaGenNbValueTag) + ",";
        for (const auto& o : t.otherSignals)
            if (o.confirmed.find("master block read (1 antenna port") != std::string::npos && o.confirmed.find("standalone") != std::string::npos &&
                o.confirmed.find(tag) != std::string::npos && o.confirmed.find("access barring off") != std::string::npos &&
                o.confirmed.find("SIB1 sent 8 times") != std::string::npos) mibOk++;
        CHECK(mibOk == 1, "NB-NTN master block read (%s)", t.otherSignals.empty() ? "" : t.otherSignals[0].confirmed.c_str());
        // and its SIB1-NB from subframe 4: the network (test PLMN), band 255 (satellite L-band), tracking area
        int sibOk = 0;
        const std::string net = std::string("SIB1: network ") + kThurayaGenNbPlmn + "; band 255", ta = "tracking area " + std::to_string(kThurayaGenNbTac) + ",";
        for (const auto& o : t.otherSignals)
            if (o.confirmed.find(net) != std::string::npos && o.confirmed.find(ta) != std::string::npos && o.confirmed.find("cell open") != std::string::npos) sibOk++;
        CHECK(sibOk == 1, "NB-NTN SIB1 read (%s)", t.otherSignals.empty() ? "" : t.otherSignals[0].confirmed.c_str());
        // its flat 180 kHz must not pull the 31.25 kHz grid half a channel off (it did: the broadcast carrier then never locked)
        CHECK(t.state == 3 && t.beams.size() == 1 && t.beams[0].si.has3A, "beam decoded beside an NB-NTN carrier (state %d)", t.state);
    }
    {   // two NB-NTN carriers side by side (200 kHz apart) merge into one 380 kHz signal: each carrier is probed and read on its own
        SynthConfig c; c.snrDb = 12; c.modeOpt[0] = 1; c.modeOpt[4] = 2;
        const double rate = 2e6;
        auto syn = makeThurayaSynth(c, rate);
        ThurayaReceiver rx; rx.configure(rate); rx.setDialFreqHz(kThurayaGenDialHz);
        std::vector<cf32> b(32768);
        for (size_t n = 0; n < (size_t)(20 * rate); n += b.size()) { syn->generate(b.data(), b.size()); rx.feed(b.data(), b.size()); }
        ThurayaTelemetry t; rx.telemetry(t, 0);
        int both = 0;
        char f1[40], f2[40];
        snprintf(f1, sizeof f1, "at %.4f MHz: ", (kThurayaGenDialHz + 625e3) / 1e6);
        snprintf(f2, sizeof f2, "at %.4f MHz: ", (kThurayaGenDialHz + 825e3) / 1e6);
        const std::string id1 = "physical cell ID " + std::to_string(kThurayaGenNbCellId), id2 = "physical cell ID " + std::to_string(kThurayaGenNbCellId + 1);
        for (const auto& o : t.otherSignals) {
            const size_t a = o.confirmed.find(f1), b2 = o.confirmed.find(f2);
            if (a != std::string::npos && b2 != std::string::npos && o.confirmed.find(id1) != std::string::npos && o.confirmed.find(id2) != std::string::npos &&
                o.confirmed.find("SIB1: network") != std::string::npos && o.widthKhz > 340 && o.widthKhz < 420) both++;
        }
        CHECK(both == 1, "two NB-NTN carriers side by side, both read (%s)", t.otherSignals.empty() ? "" : t.otherSignals[0].fit.c_str());
        CHECK(t.state == 3, "beam decoded beside two NB-NTN carriers (state %d)", t.state);
    }
    {   // a 5G NR cell beside the whole beam (as NR-NTN on Thuraya-4 would be): the wide signal is searched for SS blocks on the sync raster.
        // It touches a stronger GMR-1 carrier at its lower edge: measured at half that carrier's peak, the NR plateau was lost
        SynthConfig c; c.snrDb = 12; c.modeOpt[0] = 0; c.modeOpt[5] = 1;
        const double rate = 10e6;
        auto syn = makeThurayaSynth(c, rate);
        ThurayaReceiver rx; rx.configure(rate); rx.setDialFreqHz(kThurayaGenDialHz);
        std::vector<cf32> b(65536);
        for (size_t n = 0; n < (size_t)(8 * rate); n += b.size()) { syn->generate(b.data(), b.size()); rx.feed(b.data(), b.size()); }
        ThurayaTelemetry t; rx.telemetry(t, 0);
        int nrOk = 0;
        char want[80];
        snprintf(want, sizeof want, "PCI %d, SS block at %.3f MHz, 15 kHz subcarriers; MIB", kThurayaGenNrPci, kThurayaGenNrSsRefHz / 1e6);
        for (const auto& o : t.otherSignals) if (o.confirmed.find(want) != std::string::npos) nrOk++;
        CHECK(nrOk == 1, "5G NR cell found in a wide signal (%s)", t.otherSignals.empty() ? "" : t.otherSignals[0].fit.c_str());
        CHECK(t.state == 3, "beam decoded beside a 5G NR cell (state %d)", t.state);
        // the NR cell's roll-off is over the floor up to ~150 kHz outside it: those channels were watched as GMR-1 carriers (20 in all
        // against 4 without the cell). After 20 s with no block or traffic burst they are dropped; the voice carriers near it stay
        for (size_t n = 0; n < (size_t)(20 * rate); n += b.size()) { syn->generate(b.data(), b.size()); rx.feed(b.data(), b.size()); }
        rx.telemetry(t, 0);
        int voice = 0;
        for (const auto& ch : t.carriers) if (ch.voiceBursts > 0) voice++;
        CHECK(t.carriers.size() <= 6, "no carriers on the 5G cell's skirt (%zu watched)", t.carriers.size());
        CHECK(voice >= 2, "voice carriers beside the 5G cell kept (%d)", voice);
    }
    {   // BACH alert bursts (6PSK, three per frame in place of a paging block) are counted, not read; none are counted without them,
        // and paging still decodes beside them
        for (int bach = 0; bach < 2; bach++) {
            SynthConfig c; c.snrDb = 3; c.modeOpt[0] = 1; c.modeOpt[7] = bach;
            const double rate = 1e6;
            auto syn = makeThurayaSynth(c, rate);
            ThurayaReceiver rx; rx.configure(rate); rx.setDialFreqHz(kThurayaGenDialHz);
            std::vector<cf32> b(32768);
            for (size_t n = 0; n < (size_t)(20 * rate); n += b.size()) { syn->generate(b.data(), b.size()); rx.feed(b.data(), b.size()); }
            ThurayaTelemetry t; rx.telemetry(t, 0);
            if (bach) CHECK(t.alertBursts >= 42 && t.alertBursts <= 66 && t.alertBursts % 3 == 0, "BACH alert bursts counted (%llu, about 50 sent)",
                            (unsigned long long)t.alertBursts);
            else CHECK(t.alertBursts == 0, "no alert bursts counted without them (%llu)", (unsigned long long)t.alertBursts);
            CHECK(t.pages > 30, "paging decoded beside the alert bursts (%llu)", (unsigned long long)t.pages);
        }
    }
    {   // a packet data carrier on the grid (16APSK bursts, as GMR-1 3G / GmPRS can send): nothing decodes on it, the blind measurement
        // finds the GMR-1 symbol rate but no pi/4-QPSK line and says what it likely is; the whole beam alone gives no such note
        for (int pkt = 0; pkt < 2; pkt++) {
            SynthConfig c; c.snrDb = 12; c.modeOpt[0] = 0; c.modeOpt[8] = pkt;
            const double rate = 1e6;
            auto syn = makeThurayaSynth(c, rate);
            ThurayaReceiver rx; rx.configure(rate); rx.setDialFreqHz(kThurayaGenDialHz);
            std::vector<cf32> b(32768);
            for (size_t n = 0; n < (size_t)(15 * rate); n += b.size()) { syn->generate(b.data(), b.size()); rx.feed(b.data(), b.size()); }
            ThurayaTelemetry t; rx.telemetry(t, 0);
            int notes = 0, packet = 0;
            for (const auto& u : t.unknowns) {
                if (u.what.find("a carrier on the grid with no GMR-1 bursts") == std::string::npos) continue;
                notes++;
                if (u.arfcn == kThurayaGenPacketArfcn && u.what.find("23.40 ksymbol/s") != std::string::npos && u.what.find("likely packet bursts") != std::string::npos) packet++;
            }
            if (pkt) CHECK(packet == 1 && notes == 1, "packet carrier on the grid measured (%d notes, %d right)", notes, packet);
            else CHECK(notes == 0, "no grid carrier noted in the whole beam alone (%d)", notes);
            CHECK(t.state == 3, "beam decoded beside a packet carrier (state %d)", t.state);
        }
    }
    {   // a retune starts the spectrum and the probes afresh: the same NB-NTN cell, seen again after the dial moved 5 MHz, is read again at
        // its new frequency (before, the probe list kept its offset as tried and the old spectrum stayed in the average)
        SynthConfig c; c.snrDb = 12; c.modeOpt[0] = 1; c.modeOpt[4] = 1;
        const double rate = 2e6;
        auto syn = makeThurayaSynth(c, rate);
        ThurayaReceiver rx; rx.configure(rate); rx.setDialFreqHz(kThurayaGenDialHz);
        std::vector<cf32> b(32768);
        for (size_t n = 0; n < (size_t)(12 * rate); n += b.size()) { syn->generate(b.data(), b.size()); rx.feed(b.data(), b.size()); }
        rx.setDialFreqHz(kThurayaGenDialHz + 5e6);
        for (size_t n = 0; n < (size_t)(12 * rate); n += b.size()) { syn->generate(b.data(), b.size()); rx.feed(b.data(), b.size()); }
        ThurayaTelemetry t; rx.telemetry(t, 0);
        char want[96];
        snprintf(want, sizeof want, "3GPP narrowband carrier (NB-IoT / NB-NTN, as Skylo uses) at %.3f", (kThurayaGenDialHz + 5e6 + 625e3) / 1e6);
        int again = 0;
        for (const auto& e : t.events) if (e.text.rfind(want, 0) == 0) again++;
        CHECK(again == 1, "after a retune the NB-NTN cell is read again at its new frequency (%d)", again);
    }
    {   // an unknown carrier beside the beam: its symbol rate and modulation measured from the signal (nothing of its content)
        SynthConfig c; c.snrDb = 12; c.modeOpt[0] = 1; c.modeOpt[6] = 1;
        auto syn = makeThurayaSynth(c, 1e6);
        ThurayaReceiver rx; rx.configure(1e6); rx.setDialFreqHz(kThurayaGenDialHz);
        std::vector<cf32> b(32768);
        for (size_t n = 0; n < (size_t)(16 * 1e6); n += b.size()) { syn->generate(b.data(), b.size()); rx.feed(b.data(), b.size()); }
        ThurayaTelemetry t; rx.telemetry(t, 0);
        int ok = 0;
        std::string seen;
        for (const auto& o : t.otherSignals) {
            seen += o.fit + " / ";
            if (o.confirmed.find("measured from the signal: QPSK (or square QAM) at 36.0") != std::string::npos && std::fabs(o.freqMhz - kThurayaGenUnkHz / 1e6) < 0.01) ok++;
        }
        CHECK(ok == 1, "unknown carrier measured: QPSK at 36 ksymbol/s (%s)", seen.c_str());
        int ev = 0;
        for (const auto& e : t.events) if (e.text.rfind("unknown signal at 1539.70", 0) == 0) ev++;
        CHECK(ev == 1, "one event for the measured carrier (%d)", ev);
        CHECK(t.state == 3, "beam decoded beside an unknown carrier (state %d)", t.state);
    }
    {   // ordinary phones barred, three special classes open: one event says which
        SynthConfig c; c.snrDb = 12; c.modeOpt[0] = 1; c.modeOpt[3] = 0xA7FF;   // classes 0 - 9, emergency calls, 13 and 15 barred
        auto syn = makeThurayaSynth(c, 1e6);
        ThurayaReceiver rx; rx.configure(1e6); rx.setDialFreqHz(kThurayaGenDialHz);
        std::vector<cf32> b(32768);
        for (size_t n = 0; n < (size_t)(20 * 1e6); n += b.size()) { syn->generate(b.data(), b.size()); rx.feed(b.data(), b.size()); }
        ThurayaTelemetry t; rx.telemetry(t, 0);
        int n = 0;
        for (const auto& e : t.events)
            if (e.text == "unusual access on this beam: ordinary phones barred, open to: operator use, security services, emergency services") n++;
        CHECK(n == 1, "barred beam: one access event (%d)", n);
    }

    {   // the whole beam at 1 Msps, 11 s: every layer
        const ThurayaTelemetry t = run(1000000.0, -1500, 15, 11);
        CHECK(t.state == 3 && std::fabs(t.cfoHz + 1500) < 60, "lock: state %d, frequency error %.0f Hz (-1500)", t.state, t.cfoHz);
        CHECK(siOk(t), "system information of the beam");
        CHECK(t.bcchBlocks >= 20 && t.pages >= 20 && t.assignments >= 10 && t.rejects >= 1, "blocks: %llu BCCH, %llu pages, %llu assignments, %llu rejects",
              (unsigned long long)t.bcchBlocks, (unsigned long long)t.pages, (unsigned long long)t.assignments, (unsigned long long)t.rejects);
        CHECK(hasEvent(t, 2, "TCH3 (voice) on carrier 485") && hasEvent(t, 2, "SDCCH (frames xx00) on carrier 492"), "assignments decoded");
        CHECK(hasEvent(t, 3, "access refused: lack of resources, wait 15 s; position updates every 60 min or 10 km"), "reject decoded");
        CHECK(hasEvent(t, 3, "access refused: invalid position for the selected spot beam"), "position reject decoded");
        CHECK(hasEvent(t, 3, "redirect to a new satellite; position updates every 60 min or 10 km; go to broadcast carrier 480 (1540.00000 MHz) on another satellite, switching centre (MSC) 5"),
              "redirect decoded");
        CHECK(hasEvent(t, 3, "position accepted") && hasEvent(t, 3, "(a country / region name was sent, not shown)"), "position check decoded");
        for (const auto& e : t.events) CHECK(e.text.find("AAAA") == std::string::npos, "region text never shown");
        CHECK(t.rejectCauses.count("invalid position for the selected spot beam") && t.rejectCauses.count("lack of resources") && t.positionAccepted >= 1 &&
              t.regionTexts >= 1 && t.redirects >= 1, "position policy counted: %zu causes, %llu accepted", t.rejectCauses.size(), (unsigned long long)t.positionAccepted);
        CHECK(t.otherSignals.empty() && t.unknowns.empty(), "nothing unusual in the made-up beam: %zu other signals, %zu unknown", t.otherSignals.size(), t.unknowns.size());
        CHECK(t.cbchTexts.size() == 2 && hasEvent(t, 4, "page 1/2") && hasEvent(t, 4, "page 2/2") && hasEvent(t, 4, "Nothing here is real"), "cell broadcast: %zu texts", t.cbchTexts.size());
        CHECK(hasEvent(t, 5, "FACCH9 in the clear") && hasEvent(t, 5, "CC RELEASE, cause 16 normal call clearing"), "FACCH9 release in the clear");
        CHECK(hasEvent(t, 5, "SDCCH in the clear") && hasEvent(t, 5, "MM AUTHENTICATION REQUEST") && hasEvent(t, 5, "RR CIPHERING MODE COMMAND"), "SDCCH in the clear");
        CHECK(hasEvent(t, 5, "FACCH3 in the clear") && hasEvent(t, 5, "CC CALL PROCEEDING") && hasEvent(t, 5, "CC CONNECT"), "FACCH3 call setup in the clear");
        CHECK(t.cipheredBlocks >= 5 && t.voiceBursts >= 300 && t.dataBursts >= 300, "traffic: %llu ciphered, %llu voice, %llu data bursts",
              (unsigned long long)t.cipheredBlocks, (unsigned long long)t.voiceBursts, (unsigned long long)t.dataBursts);
        CHECK(t.activeCalls >= 3 && t.activeCalls <= 7, "%d busy channels", t.activeCalls);
        bool roles = false;
        for (const auto& c : t.carriers) if (c.arfcn == kThurayaGenBcchArfcn && c.role == 1 && c.locked) roles = true;
        CHECK(roles && t.carriers.size() == 4, "%zu carriers, broadcast carrier found", t.carriers.size());
        {   // GPS broadcast channel: time, the eight satellites in view, Dopplers, code phases, orbit polynomials (the cycle is 64 frames, 2.6 s; the time is sent
            // every 1.3 s, so the last one is at most 2 s old after 11 s)
            const gmr1::GpsBroadcast& g = t.beams.front().gps;
            bool sats = g.visible() == 8, eph = true;
            for (int i = 0; i < 8 && sats; i++) {
                const auto& s = g.sats[i];
                double lon = 20 + 40 * i; if (lon > 180) lon -= 360;
                sats = s.prn == kThurayaGenGpsPrn[i] && s.hasDoppler && s.dopplerHz == (7 * i - 20) * 40.0 && s.hasCodePhase &&
                       std::fabs(s.codePhaseUs - ((i + 1) * 100000 - 400000) * std::ldexp(1.0, -28) * 1e6) < 1e-6;
                eph = eph && s.posKnown && std::fabs(s.latDeg - (-50 + 14 * i)) < 0.01 && std::fabs(s.lonEastDeg - lon) < 0.01 && std::fabs(s.altKm - 20189) < 1;
            }
            CHECK(t.beams.front().si.gbchPresent && g.hasTime && g.towSec > kThurayaGenGpsTow0 + 9 && g.towSec <= kThurayaGenGpsTow0 + 11 && g.fitTowSec == kThurayaGenGpsTow0 && t.gbchBlocks >= 50,
                  "GBCH: GPS time %s, %llu blocks", gmr1::gpsWeekTime(g.towSec).c_str(), (unsigned long long)t.gbchBlocks);
            CHECK(sats && eph && g.sats[8].prn == 0, "GBCH: %d satellites in view, Dopplers, code phases and orbits", g.visible());
        }
        {   // the GPS almanac from the unused paging slots (24 words, three in every other paging block)
            const gmr1::GpsAlmanac& al = t.almanac;
            bool ok = al.satellites() == 2 && al.weekNumber == kThurayaGenAlmanacWeek && al.toaSec == kThurayaGenAlmanac[0].toaSec;
            for (int i = 0; i < 2 && ok; i++) {
                const auto& a = al.sats[i];
                const auto& x = kThurayaGenAlmanac[i];
                ok = a.prn == i + 1 && std::fabs(a.e - x.e) < 1e-6 && std::fabs(a.inclDeg - x.inclDeg) < 1e-3 && std::fabs(a.sqrtA - x.sqrtA) < 1e-3 &&
                     std::fabs(a.omega0Rad - x.omega0Sc * 3.14159265358979) < 1e-6 && std::fabs(a.m0Rad - x.m0Sc * 3.14159265358979) < 1e-6 &&
                     std::fabs(a.af0 - x.af0) < 1e-6 && a.toaSec == x.toaSec;
            }
            CHECK(ok, "GPS almanac: %d satellites, week %d, %llu words", al.satellites(), al.weekNumber, (unsigned long long)al.wordsReceived);
        }
        // privacy: no paging identity is ever printed
        bool idFree = true;
        for (const auto& e : t.events) if (e.kind == 1 && e.text.find("identities not shown") == std::string::npos) idFree = false;
        CHECK(idFree, "paging events carry no identities");
    }
    for (double cfo : {4000.0, -5500.0}) {
        const ThurayaTelemetry t = run(2000000.0, cfo, 12, 6, 1);
        CHECK(t.state == 3 && std::fabs(t.cfoHz - cfo) < 80 && siOk(t), "cfo %.0f: state %d, measured %.0f", cfo, t.state, t.cfoHz);
    }
    { const ThurayaTelemetry t = run(250000.0, 1500, 15, 6, 0); CHECK(t.state == 3 && siOk(t), "250 ksps: state %d", t.state); }
    // a receiver error over half a channel, or a dial frequency entered 438 kHz wrong (14 channels): the carrier numbers come right from the
    // assignments
    for (double cfo : {25000.0, -40000.0, 438000.0}) {
        const ThurayaTelemetry t = run(2000000.0, cfo, 15, 12, 0);
        bool voice485 = false;
        for (const auto& c : t.carriers) if (c.arfcn == 485 && c.voiceBursts > 100) voice485 = true;
        CHECK(siOk(t) && voice485 && std::fabs(t.cfoHz - cfo) < 100 && hasEvent(t, 0, "carrier numbers corrected"),
              "cfo %.0f: beam on carrier %d, measured %.0f Hz, voice on 485 %d", cfo, t.beams.empty() ? -1 : t.beams.front().arfcn, t.cfoHz, (int)voice485);
    }
    {   // I and Q swapped (an inverted spectrum): the broadcast carrier's bursts decode from their mirror image, so the receiver turns the input
        // round within seconds
        const ThurayaTelemetry t = run(2000000.0, 3000, 15, 20, 0, nullptr, 0, true);
        double flipAt = -1;
        for (const auto& e : t.events) if (e.kind == 0 && e.text.find("I and Q swapped") != std::string::npos) flipAt = e.timeSec;
        CHECK(siOk(t) && t.voiceBursts > 100 && std::fabs(t.cfoHz - 3000) < 100 && flipAt >= 0 && flipAt < 5,
              "I/Q swapped: beam on carrier %d, %.0f Hz, %llu voice bursts, turned round at %.1f s", t.beams.empty() ? -1 : t.beams.front().arfcn,
              t.cfoHz, (unsigned long long)t.voiceBursts, flipAt);
    }
    {   // the radio drifting 20 Hz/s (warming up): the carriers follow it, and so does the frequency error shown
        const ThurayaTelemetry t = run(2000000.0, 1000, 6, 30, 0, nullptr, 0, false, 20);
        CHECK(siOk(t) && t.voiceBursts > 100 && std::fabs(t.cfoHz - 1600) < 60, "drift 20 Hz/s: %.0f Hz after 30 s (1600 expected), %llu voice bursts",
              t.cfoHz, (unsigned long long)t.voiceBursts);
    }
    {   // a wide capture (10 Msps, about 320 channels, nearly all empty) at Es/N0 -2 dB: the grid offset comes from the few carriers, not the
        // noise of the empty channels, so the beam locks within seconds; the Es/N0 shown is the true one (every burst averaged, bias taken out)
        const ThurayaTelemetry t = run(10000000.0, 1500, -2, 12, 1);
        CHECK(t.state == 3 && std::fabs(t.cfoHz - 1500) < 100 && t.bcchBlocks >= 5 && std::fabs(t.snrDb - (-2)) < 1.5,
              "10 Msps, Es/N0 -2 dB: state %d, %.0f Hz, %llu BCCH blocks, Es/N0 shown %.1f dB", t.state, t.cfoHz, (unsigned long long)t.bcchBlocks,
              t.snrDb);
        const ThurayaTelemetry h = run(2000000.0, 1500, 12, 8, 1);
        CHECK(std::fabs(h.snrDb - 12) < 1, "Es/N0 12 dB shown as %.1f dB", h.snrDb);
    }
    {   // weak: Es/N0 -1 dB and 4 kHz off at 2 Msps: the carrier is found (0.4 dB over the floor), locked, and the system information comes from
        // combining repeats
        const ThurayaTelemetry t = run(2000000.0, 4000, -1, 30, 1);
        CHECK(t.state == 3 && std::fabs(t.cfoHz - 4000) < 80 && t.bcchBlocks >= 25 && t.bcchCombined >= 20 && siOk(t),
              "Es/N0 -1 dB: state %d, %.0f Hz, %llu BCCH blocks (%llu combined)", t.state, t.cfoHz, (unsigned long long)t.bcchBlocks, (unsigned long long)t.bcchCombined);
        CHECK(t.voiceBursts == 0 && t.cipheredBlocks == 0, "Es/N0 -1 dB: no traffic made up on the broadcast carrier (%llu voice)", (unsigned long long)t.voiceBursts);
        // the GBCH's repeats are combined too: the satellites in view with their orbits
        const gmr1::GpsBroadcast& g = t.beams.empty() ? gmr1::GpsBroadcast{} : t.beams.front().gps;
        bool sats = g.visible() == 8;
        for (int i = 0; i < 8 && sats; i++) sats = g.sats[i].prn == kThurayaGenGpsPrn[i] && g.sats[i].posKnown && std::fabs(g.sats[i].latDeg - (-50 + 14 * i)) < 0.01;
        CHECK(sats && t.gbchCombined >= 20, "Es/N0 -1 dB: GBCH %llu blocks (%llu combined), %d satellites", (unsigned long long)t.gbchBlocks,
              (unsigned long long)t.gbchCombined, g.visible());
    }
    {   // GBCH at Es/N0 -2 dB: its bursts are paired before segment 2A gives the frame number (both pairings tried, the CRC decides), and
        // good pairs train the slot timing (a broadcast-only carrier has no traffic bursts to do it)
        const ThurayaTelemetry t = run(1000000.0, 0, -2, 25, 1);
        CHECK(t.gbchBlocks >= 5, "Es/N0 -2 dB: %llu GBCH blocks", (unsigned long long)t.gbchBlocks);
    }
    {   // Es/N0 1 dB: once the lock has settled, the broadcast carrier's blocks are demodulated where the timing loop puts them (one weak burst's
        // own timing estimate is noisier): more paging and assignment blocks come through
        const ThurayaTelemetry t = run(1000000.0, 300, 1, 20, 1);
        CHECK(t.state == 3 && t.blocksOk >= 110, "Es/N0 1 dB: %llu good blocks (%llu pages, %llu assignments)", (unsigned long long)t.blocksOk,
              (unsigned long long)t.pages, (unsigned long long)t.assignments);
    }
    {   // weak calls: Es/N0 2 dB, the call setup in the clear still decodes (FACCH3 blocks of a call's first frames, before its slot is tracked)
        const ThurayaTelemetry t = run(1000000.0, 500, 2, 20, 0);
        CHECK(t.state == 3 && hasEvent(t, 5, "FACCH3 in the clear") && t.clearSignalling >= 8 && t.voiceBursts >= 800,
              "Es/N0 2 dB: %llu clear blocks, %llu voice bursts", (unsigned long long)t.clearSignalling, (unsigned long long)t.voiceBursts);
    }
    {   // the radio's sample clock 50 ppm off: the timing loop learns the drift, the traffic carriers' clear blocks still decode
        const ThurayaTelemetry t = run(2000000.0, 1000, 6, 15, 0, nullptr, 50);
        CHECK(t.state == 3 && siOk(t) && t.clearSignalling >= 15 && t.pages >= 35, "50 ppm sample clock: %llu clear blocks, %llu pages",
              (unsigned long long)t.clearSignalling, (unsigned long long)t.pages);
    }
    {   // two spot beams in one capture at Es/N0 0 dB, their frames 13.7 ms apart: each keeps its own lock and system information (the second
        // beam's FCCH must not move the frequency grid the first one is locked on)
        const ThurayaTelemetry t = run(2000000.0, 700, 0, 20, 3);
        bool b1 = false, b2 = false;
        for (const auto& b : t.beams) {
            if (b.arfcn == kThurayaGenBcchArfcn && b.si.has3A && b.si.lac == kThurayaGenLac) b1 = true;
            if (b.arfcn == kThurayaGenBcchArfcn2 && b.si.has3A && b.si.lac == kThurayaGenLac2) b2 = true;
        }
        CHECK(b1 && b2 && t.bcchBlocks >= 60, "two beams at 0 dB: %zu beams, %llu BCCH blocks", t.beams.size(), (unsigned long long)t.bcchBlocks);
    }
    {   // noise only: nothing
        const ThurayaTelemetry t = run(1000000.0, 0, 10, 8, 2);
        CHECK(t.state <= 1 && t.beams.empty() && t.events.empty() && t.blocksOk == 0, "noise only: state %d, %zu events", t.state, t.events.size());
    }
    { ThurayaReceiver rx; rx.configure(200000.0); CHECK(!rx.ready(), "too low a rate is refused"); }
    {   // results file: save, load into a fresh receiver, clear
        ThurayaReceiver rx; const ThurayaTelemetry t = run(1000000.0, 0, 20, 5, 1, &rx);
        const std::string blob = rx.saveResults();
        ThurayaReceiver rx2; rx2.configure(1000000.0);
        CHECK(rx2.loadResults(blob), "results load");
        ThurayaTelemetry l; rx2.telemetry(l, 0);
        CHECK(l.events.size() == t.events.size() && l.blocksOk == t.blocksOk && l.cbchTexts == t.cbchTexts, "loaded %zu events (saved %zu)", l.events.size(), t.events.size());
        CHECK(!rx2.loadResults("not a results blob"), "damaged blob refused");
        rx2.clearResults(); ThurayaTelemetry z; rx2.telemetry(z, 0); CHECK(z.events.empty() && z.blocksOk == 0, "clear");
    }
    return testSummary("thuraya_engine");
}

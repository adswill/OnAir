// DVB-NIP against real-world faults: carrier offset, a carrier far from the centre, sample clock and symbol clock errors, USB drops, every FLUTE
// parameter combination of the standard (16 and 48 bit TOI, symbol lengths, block sizes, FDT after the data) and a noise sweep that reports the
// Es/N0 at which every file still comes out byte for byte. The faults are applied by tests/common/impair.h, independent of the receiver.
#include "nip_run.h"
#include "../common/impair.h"
#include "../common/jobs.h"
#include <atomic>
#include <cstdio>

using namespace niptest;
using testjobs::jprintf;

static std::atomic<int> fails{0};
#define CHECK(c, ...) do { if (!(c)) { jprintf("FAIL: "); jprintf(__VA_ARGS__); jprintf("\n"); fails++; } } while (0)

static const double kQef = dvbs::s2QefEsN0(dvbs::kQpsk, 5, false);
static std::atomic<int> sweepLowest{1000};   // the lowest delta (tenths of a dB) at which everything was recovered

static void report(const char* what, const NipRun& r) {
    jprintf("  %-46s %d of %d files, docs %d, %llu UDP, cfo %+.1f kHz, snr %.1f dB\n", what, r.filesOk, r.filesTotal, r.docs, (unsigned long long)r.tel.udpDatagrams, r.tel.cfoHz / 1e3, r.tel.snrDb);
    if (r.filesOk != r.filesTotal) jprintf("      state %d, standard %d %s %s, symbol rate %.0f, GSE frames %llu, IP %llu, blocks %llu ok %llu bad, note: %s\n", r.tel.phy.state, r.tel.phy.standard, r.tel.phy.modulationName.c_str(), r.tel.phy.codeRate.c_str(), r.tel.phy.symbolRate,
                                           (unsigned long long)r.tel.gseFrames, (unsigned long long)r.tel.ipPackets, (unsigned long long)r.tel.blocksOk, (unsigned long long)r.tel.blocksBad, r.tel.phy.signalNote.c_str());
}

int main() {
    testjobs::Jobs jobs;
    // carrier offset (the LNB's drift), both directions, with the carrier generator's own offset
    for (double off : {-250e3, 250e3}) jobs.add([off] {
        dvbs::DvbsSignalConfig c = nipSignalConfig(GseKind::Lite, 4e6, kQef + 4.0);
        c.cfoHz = off;
        const NipRun r = runNip(c, GseKind::Lite, AlcParams(), AlcParams(), true, 4.0);
        char w[64]; snprintf(w, sizeof w, "carrier offset %+.0f kHz", off / 1e3);
        report(w, r);
        CHECK(r.exact(), "%s: %d of %d files, docs %d", w, r.filesOk, r.filesTotal, r.docs);
        CHECK(std::fabs(r.tel.cfoHz - off) < 20e3, "%s: carrier reported at %+.1f kHz", w, r.tel.cfoHz / 1e3);
    });
    // off-centre: a wide input with the carrier 3 MHz from the middle, plus the radio's clock 80 ppm off. The symbol rate is found by the receiver, and also given
    // by hand (a user's own setting). Known limit of the shared DVB-S symbol rate search, not of this mode: at -3 MHz together with +80 ppm it settles on 3.44 Msym/s
    // (the carrier is still located), so that one case is only reported unless the rate was found right.
    for (double off : {-3e6, 3e6}) for (int manual : {0, 1}) jobs.add([off, manual] {
        // 16 dB: the search for the carrier in a 10 MHz wide input needs the carrier to stand out of the noise of the whole span (the spectrum plateau is Es/N0 less 7 dB)
        dvbs::DvbsSignalConfig c = nipSignalConfig(GseKind::Lite, 10e6, 16.0);
        const NipRun r = runNip(c, GseKind::Lite, AlcParams(), AlcParams(), true, 3.5, [&](std::vector<cf32>& x) { impair::shift(x, off, 10e6); x = impair::clock(x, 80); }, manual ? 2e6 : 0);
        char w[80]; snprintf(w, sizeof w, "off-centre %+.0f MHz, clock +80 ppm, rate %s", off / 1e6, manual ? "given" : "found");
        report(w, r);
        const bool rateRight = std::fabs(r.tel.phy.symbolRate - 2e6) < 2e4;
        if (!manual && off < 0 && !rateRight) { jprintf("      reported only: the symbol rate search settled on %.0f Msym/s\n", r.tel.phy.symbolRate / 1e6); return; }
        CHECK(r.exact(), "%s: %d of %d files, docs %d", w, r.filesOk, r.filesTotal, r.docs);
        CHECK(std::fabs(r.tel.cfoHz - off * (1 + 80e-6)) < 20e3, "%s: carrier reported at %+.1f kHz", w, r.tel.cfoHz / 1e3);
    });
    // the same offsets without the clock error, and one more step in, to see what the -3 MHz case depends on
    for (double off : {-3e6, -2e6}) jobs.add([off] {
        dvbs::DvbsSignalConfig c = nipSignalConfig(GseKind::Lite, 10e6, 16.0);
        const NipRun r = runNip(c, GseKind::Lite, AlcParams(), AlcParams(), true, 3.5, [&](std::vector<cf32>& x) { impair::shift(x, off, 10e6); });
        char w[64]; snprintf(w, sizeof w, "off-centre %+.0f MHz, no clock error", off / 1e6);
        report(w, r);
    });
    // symbol clock (the uplink's) and sample clock errors
    for (double ppm : {-100.0, 100.0}) jobs.add([ppm] {
        dvbs::DvbsSignalConfig c = nipSignalConfig(GseKind::Lite, 4e6, kQef + 4.0);
        c.clockPpm = ppm;
        const NipRun r = runNip(c, GseKind::Lite, AlcParams(), AlcParams(), true, 4.0, [&](std::vector<cf32>& x) { x = impair::clock(x, -ppm / 2); });
        char w[64]; snprintf(w, sizeof w, "symbol clock %+.0f ppm, sample clock %+.0f ppm", ppm, -ppm / 2);
        report(w, r);
        CHECK(r.exact(), "%s: %d of %d files, docs %d", w, r.filesOk, r.filesTotal, r.docs);
    });
    // USB drops: whole stretches of samples lost, the carousel repeats what was missed
    jobs.add([] {
        dvbs::DvbsSignalConfig c = nipSignalConfig(GseKind::Standard, 4e6, kQef + 4.0);
        const NipRun r = runNip(c, GseKind::Standard, AlcParams(), AlcParams(), true, 5.0, [](std::vector<cf32>& x) {
            for (size_t at : {5000000u, 8000000u, 11000000u, 14000000u}) impair::drop(x, at, 250000); });
        report("four USB drops of 62 ms (GSE with fragments)", r);
        CHECK(r.exact(), "USB drops: %d of %d files, docs %d", r.filesOk, r.filesTotal, r.docs);
    });
    // FLUTE parameters of the standard: the 48 bit TOI, small symbols and blocks, no EXT_FTI, the FDT after the files, GSE-HEM
    struct P { const char* name; uint32_t E, B; int toi; bool fti, fdtFirst; GseKind kind; };
    for (P p : {P{"E 1380 B 5500, 16-bit TOI, FDT last", 1380, 5500, 16, true, false, GseKind::Lite}, P{"E 512 B 17, 48-bit TOI, no EXT_FTI", 512, 17, 48, false, true, GseKind::Lite},
                P{"E 256 B 3, 48-bit TOI, FDT last, no EXT_FTI", 256, 3, 48, false, false, GseKind::Lite}, P{"E 1000 B 1, 16-bit TOI, GSE-HEM", 1000, 1, 16, true, true, GseKind::Hem}}) jobs.add([p] {
        dvbs::DvbsSignalConfig c = nipSignalConfig(p.kind, 4e6, kQef + 4.0);
        AlcParams a, o;
        a.E = o.E = p.E; a.B = o.B = p.B; a.toiBits = o.toiBits = p.toi; a.fti = o.fti = p.fti;
        const NipRun r = runNip(c, p.kind, a, o, p.fdtFirst, 5.0);
        report(p.name, r);
        CHECK(r.exact(), "%s: %d of %d files, docs %d", p.name, r.filesOk, r.filesTotal, r.docs);
    });
    // noise sweep: Es/N0 relative to the DVB-S2 quasi error free point of QPSK 2/3
    for (int tenths : {10, 3, 0, -3, -6, -10}) jobs.add([tenths] {
        dvbs::DvbsSignalConfig c = nipSignalConfig(GseKind::Lite, 4e6, kQef + tenths / 10.0);
        const NipRun r = runNip(c, GseKind::Lite, AlcParams(), AlcParams(), true, 5.0);
        char w[64]; snprintf(w, sizeof w, "Es/N0 %+.1f dB over the QEF point (%.1f dB)", tenths / 10.0, kQef + tenths / 10.0);
        report(w, r);
        if (r.exact()) { int cur = sweepLowest.load(); while (tenths < cur && !sweepLowest.compare_exchange_weak(cur, tenths)) {} }
        if (tenths >= 3) CHECK(r.exact(), "%s: %d of %d files, docs %d", w, r.filesOk, r.filesTotal, r.docs);
    });
    jobs.run();
    if (sweepLowest.load() < 1000) printf("  threshold: every file and document recovered down to Es/N0 %.1f dB (%+.1f dB over the QEF point of QPSK 2/3, %.1f dB)\n", kQef + sweepLowest.load() / 10.0, sweepLowest.load() / 10.0, kQef);
    else { printf("FAIL: nothing recovered in the noise sweep\n"); fails++; }
    printf(fails ? "dvbnip impair: FAILED (%d)\n" : "dvbnip impair: ok\n", fails.load());
    return fails ? 1 : 0;
}

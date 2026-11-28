// CMMB receiver on the test signal: the generator -> the real receiver -> the transport stream
// packets. This is the acceptance criterion of the mode: the numbered test packets come out of the
// receiver in order, with no gaps and none wrong.
#include "dect2/cmmb/cmmb_testkit.h"

#include <cmath>
#include <cstdio>
#include <cstring>

using namespace dect2;
using namespace dect2::cmmb;

static int failures = 0;
#define CHECK(c, ...) do { if (!(c)) { failures++; printf("FAIL line %d: %s  ", __LINE__, #c); printf(__VA_ARGS__); printf("\n"); } } while (0)

static const char* only = nullptr;
#define CASE(NAME) if (!only || strstr(NAME, only))

// The receiver found what was sent, and everything after the start-up came out right.
static void expectGood(const char* name, const kit::Result& r, double minFraction, double maxLockSec) {
    // the net rate of Annex E: 129.024 kbit a slot of 25 ms, 40 slots a frame
    const double perSec = 129.024 * 40.0 / 8.0 / 188.0;
    const double upTime = r.lastGoodSec - r.firstGoodSec;
    printf("  %-44s first packet at %.2f s, %llu good, %llu wrong, %llu missing; lock %s slot %d, C/N %.1f dB, MER %.1f dB, %.2f Mbps; cpu %.2fx real time\n",
           name, r.firstGoodSec, (unsigned long long)r.good, (unsigned long long)r.wrong, (unsigned long long)r.missing,
           r.tel.locked ? "yes" : "no", r.tel.slotNumber, r.tel.snrDb, r.tel.merDb, r.tel.netMbps,
           r.signalSec / std::max(r.rxCpu, 1e-9));
    CHECK(r.firstGoodSec >= 0 && r.firstGoodSec < maxLockSec, "%s: first packet at %.2f s", name, r.firstGoodSec);
    CHECK(r.wrong == 0, "%s: %llu wrong packets", name, (unsigned long long)r.wrong);
    CHECK(r.backwards == 0, "%s: the packets came out of order", name);
    CHECK(r.missing == 0, "%s: %llu packets missing", name, (unsigned long long)r.missing);
    CHECK((double)r.good >= minFraction * perSec * std::max(0.0, r.signalSec - maxLockSec), "%s: %llu packets, expected about %.0f",
          name, (unsigned long long)r.good, perSec * (r.signalSec - maxLockSec));
    CHECK(r.seqBack == 0, "%s: the telemetry sequence went back", name);
    CHECK(r.tel.locked, "%s: the receiver did not lock", name);
    CHECK(r.tel.slotNumber >= 0, "%s: no slot number", name);
    (void)upTime;
}

int main(int argc, char** argv) {
    if (argc > 1) { only = argv[1]; }

    // ---- the plain case: QPSK, rate 1/2, RS(240,224), 40 dB
    CASE("QPSK 40 dB") {
        kit::Scenario o;
        o.sc = kit::makeSignal(Modulation::Qpsk, LdpcRate::Half, RsCode::R224, 40);
        o.seconds = 2.0;
        o.verbose = true;   // DIAG-TEMP
        kit::Result r = kit::run(o);
        expectGood("QPSK 1/2 RS(240,224), 40 dB", r, 0.95, 0.6);
        CHECK(r.tel.merDb > 30.0 && r.tel.merDb < 42.0, "the MER %.1f dB at 40 dB, C/N %.1f dB", r.tel.merDb, r.tel.snrDb);
        CHECK(r.tel.modulation == 1 && r.tel.rate == 0 && r.tel.rsCode == 1, "the configuration in the telemetry");
        CHECK(r.tel.netMbps > 5.0 && r.tel.netMbps < 5.3, "the net rate %.3f Mbps", r.tel.netMbps);
        CHECK(r.tel.packets > 6000, "%llu packets", (unsigned long long)r.tel.packets);
    }

    // ---- a lower signal: the soft bits still decode
    CASE("QPSK 25 dB") {
        kit::Scenario o;
        o.sc = kit::makeSignal(Modulation::Qpsk, LdpcRate::Half, RsCode::R224, 25);
        o.seconds = 2.0;
        kit::Result r = kit::run(o);
        expectGood("QPSK 1/2 RS(240,224), 25 dB", r, 0.95, 0.6);
    }
    CASE("QPSK 20 dB") {
        kit::Scenario o;
        o.sc = kit::makeSignal(Modulation::Qpsk, LdpcRate::Half, RsCode::R224, 20);
        o.seconds = 2.0;
        kit::Result r = kit::run(o);
        expectGood("QPSK 1/2 RS(240,224), 20 dB", r, 0.9, 0.6);
    }

    // ---- an echo channel
    CASE("QPSK echo") {
        kit::Scenario o;
        o.sc = kit::makeSignal(Modulation::Qpsk, LdpcRate::Half, RsCode::R224, 30);
        o.sc.echoes.push_back({6.0, 60.0});
        o.seconds = 2.0;
        o.verbose = true;   // DIAG-TEMP
        kit::Result r = kit::run(o);
        for (size_t i = 0; i < r.log.size() && i < 80; i++) printf("  LOG %s\n", r.log[i].c_str());   // DIAG-TEMP
        expectGood("QPSK 1/2 RS(240,224), 30 dB, echo 6 dB at +60", r, 0.9, 0.6);
    }

    // ---- a carrier offset
    CASE("QPSK cfo") {
        kit::Scenario o;
        o.sc = kit::makeSignal(Modulation::Qpsk, LdpcRate::Half, RsCode::R224, 30);
        o.sc.cfoHz = 3000;
        o.seconds = 2.0;
        kit::Result r = kit::run(o);
        expectGood("QPSK 1/2, 30 dB, cfo 3 kHz", r, 0.9, 0.8);
    }

    // ---- odd chunk sizes and 8 bit samples
    CASE("QPSK odd chunks") {
        kit::Scenario o;
        o.sc = kit::makeSignal(Modulation::Qpsk, LdpcRate::Half, RsCode::R224, 30);
        o.chunkMode = 1;
        o.seconds = 2.0;
        kit::Result r = kit::run(o);
        expectGood("QPSK 1/2, 30 dB, odd chunk sizes, 8 bit", r, 0.9, 0.8);
    }

    // ---- no signal: nothing comes out and the receiver stays unlocked
    CASE("noise only") {
        kit::Scenario o;
        o.sc = kit::makeSignal(Modulation::Qpsk, LdpcRate::Half, RsCode::R224, -80);
        o.seconds = 0.5;
        kit::Result r = kit::run(o);
        printf("  %-44s %llu good, %llu wrong, state %d\n", "noise only", (unsigned long long)r.good,
               (unsigned long long)r.wrong, r.tel.state);
        CHECK(r.good == 0 && r.tel.state == 0, "noise only: %llu packets, state %d", (unsigned long long)r.good, r.tel.state);
    }

    printf(failures ? "cmmb_rx: %d FAILED\n" : "cmmb_rx: all passed\n", failures);
    return failures ? 1 : 0;
}

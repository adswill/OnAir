// The DVB-NIP carrier (a DVB-S2 QPSK carrier whose payload is GSE) through the automatic symbol rate search, off the centre of a 10 MHz input and with
// the radio's clock off (4.8: -3 MHz with +80 ppm settled on 3.44 Msym/s). The receiver's log is printed when the rate is wrong.
#include "nip_run.h"
#include "../common/impair.h"
#include "../common/jobs.h"
#include <atomic>
#include <cstdio>

using namespace niptest;
using testjobs::jprintf;

static std::atomic<int> fails{0};
#define CHECK(c, ...) do { if (!(c)) { jprintf("FAIL: "); jprintf(__VA_ARGS__); jprintf("\n"); fails++; } } while (0)

int main() {
    testjobs::Jobs jobs;
    for (double off : {-3e6, 3e6}) for (double ppm : {80.0, 0.0}) jobs.add([off, ppm] {
        dvbs::DvbsSignalConfig c = nipSignalConfig(GseKind::Lite, 10e6, 16.0);
        std::vector<std::string> log;
        const NipRun r = runNip(c, GseKind::Lite, AlcParams(), AlcParams(), true, 3.5, [&](std::vector<cf32>& x) { impair::shift(x, off, 10e6); if (ppm != 0) x = impair::clock(x, ppm); }, 0, &log);
        char w[80]; snprintf(w, sizeof w, "off-centre %+.0f MHz, clock %+.0f ppm", off / 1e6, ppm);
        const bool ok = std::fabs(r.tel.phy.symbolRate / (2e6 * (1 - ppm * 1e-6)) - 1) < 0.015;
        jprintf("%-40s rate %.4f Msym/s, %d of %d files%s\n", w, r.tel.phy.symbolRate / 1e6, r.filesOk, r.filesTotal, ok ? "" : "  <--");
        if (!ok) for (const auto& s : log) jprintf("      log: %s\n", s.c_str());
        CHECK(ok, "%s: symbol rate %.4f Msym/s", w, r.tel.phy.symbolRate / 1e6);
        CHECK(r.exact(), "%s: %d of %d files, docs %d", w, r.filesOk, r.filesTotal, r.docs);
    });
    jobs.run();
    jprintf(fails ? "dvbnip srsearch: FAILED (%d)\n" : "dvbnip srsearch: ok\n", fails.load());
    return fails ? 1 : 0;
}

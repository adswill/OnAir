// DVB-S/S2 automatic symbol rate search with the carrier off the centre of a wide input and the radio's clock off nominal (4.8: at -3 MHz and +80 ppm
// the search settled on 3.44 Msym/s for a 2 Msym/s carrier). The rate is left to the receiver; it must end within the timing loop's pull-in range of the
// true rate and the packets must come out clean. The short set is the failing case and a few neighbours; ONAIR_TEST_LONG=1 runs the sweep over rates,
// offsets, clock errors, roll-offs and noise.
#include "dect2/dvbs/dvbs_testkit.h"
#include "../common/impair.h"
#include "../common/jobs.h"
#include <atomic>
#include <cstdio>
#include <cstdlib>

using namespace dect2;
using namespace dect2::dvbs;
using testjobs::jprintf;

static std::atomic<int> fails{0};
#define CHECK(c, ...) do { if (!(c)) { jprintf("FAIL: "); jprintf(__VA_ARGS__); jprintf("\n"); fails++; } } while (0)

struct Case { int std; double rs, fs, off, ppm, roll, esn0, secs; };

static void runOne(const Case& k) {
    RunConfig rc = makeRun(k.std, kQpsk, k.std == 2 ? 5 : 2, k.rs, k.fs, k.esn0, k.secs);
    rc.sig.tx.rollOff = k.roll;
    // the fault is applied before the receiver sees the signal: runCase has no hook, so the signal is built here
    uint64_t pn = 0;
    DvbsSignalConfig c = rc.sig;
    c.ts = [&pn](uint8_t* p) { testPacket(pn++, p); };
    DvbsSignal sig(c);
    std::vector<cf32> x((size_t)(k.secs * k.fs));
    sig.generate(x.data(), x.size());
    if (k.off != 0) impair::shift(x, k.off, k.fs);
    if (k.ppm != 0) x = impair::clock(x, k.ppm);
    for (auto& v : x) { auto q = [](float a) { return std::round(std::min(127.f, std::max(-128.f, a * 128.f))) / 128.f; }; v = cf32(q(v.real()), q(v.imag())); }
    DvbsReceiver rx;
    rx.setBlocking(true);
    rx.configure(k.fs);
    std::vector<std::string> log;
    uint64_t good = 0, bad = 0;
    rx.setPacketCallback([&](const uint8_t* p, size_t n, double) {
        for (size_t i = 0; i < n; i++, p += 188) {
            const uint64_t idx = ((uint64_t)p[4] << 24) | ((uint64_t)p[5] << 16) | ((uint64_t)p[6] << 8) | p[7];
            uint8_t ex[188];
            testPacket(idx, ex);
            if ((p[1] & 0x80) || memcmp(p, ex, 188) != 0) bad++; else good++;
        }
    });
    rx.setLogCallback([&](const std::string& s) { log.push_back(s); });
    DvbsTelemetry tel;
    uint64_t seq = 0;
    for (size_t i = 0; i < x.size(); i += 65536) {
        rx.feed(x.data() + i, std::min<size_t>(65536, x.size() - i));
        DvbsTelemetry u;
        if (rx.telemetry(u, seq)) { seq = u.seq; tel = u; }
    }
    rx.flush();
    DvbsTelemetry u;
    if (rx.telemetry(u, 0)) tel = u;
    char w[128];
    snprintf(w, sizeof w, "S%d %.1f Msym/s at %.0f Msps, %+.1f MHz, %+.0f ppm, roll-off %.2f, %.1f dB", k.std, k.rs / 1e6, k.fs / 1e6, k.off / 1e6, k.ppm, k.roll, k.esn0);
    const double want = k.rs * (1 - k.ppm * 1e-6);
    const bool rateOk = std::fabs(tel.symbolRate / want - 1) < 0.015, decOk = good > 0 && bad == 0;
    jprintf("%-72s rate %.4f Msym/s, %llu good %llu bad%s\n", w, tel.symbolRate / 1e6, (unsigned long long)good, (unsigned long long)bad, rateOk && decOk ? "" : "  <--");
    if (!(rateOk && decOk)) for (const auto& s : log) jprintf("      log: %s\n", s.c_str());
    CHECK(rateOk, "%s: symbol rate %.4f Msym/s, wanted %.4f", w, tel.symbolRate / 1e6, want / 1e6);
    CHECK(decOk, "%s: %llu good, %llu damaged packets", w, (unsigned long long)good, (unsigned long long)bad);
}

int main() {
    const bool lng = std::getenv("ONAIR_TEST_LONG") != nullptr;
    testjobs::Jobs jobs;
    std::vector<Case> cs;
    // the case that failed, and its mirror, without and with the clock error, DVB-S2 and DVB-S
    for (int s : {2, 1}) for (double off : {-3e6, 3e6}) for (double ppm : {80.0, 0.0}) cs.push_back({s, 2e6, 10e6, off, ppm, 0.35, 16, 3.5});
    if (lng) {
        for (double rs : {1e6, 2e6, 5e6, 10e6, 27.5e6}) {
            const double fs = rs <= 2e6 ? 10e6 : rs <= 5e6 ? 16e6 : rs <= 10e6 ? 25e6 : 50e6;
            for (double roll : {0.20, 0.25, 0.35}) {
                if (rs > 10e6 && roll != 0.35) continue;
                const double hw = 0.5 * rs * (1 + roll);
                for (double off : {-4e6, -3e6, -1e6, 0.0, 1e6, 3e6, 4e6}) {
                    if (rs > 10e6 && std::fabs(off) > 3e6) continue;
                    if (std::fabs(off) + hw > 0.46 * fs) continue;
                    for (double ppm : {-100.0, 100.0}) cs.push_back({2, rs, fs, off, ppm, roll, 16, rs > 5e6 ? 1.5 : 3.0});
                }
            }
        }
        // noise: down to the QEF point of the code in a span that holds little more than the carrier
        for (double d : {0.0, 1.0, 3.0})
            for (double off : {-1e6, 0.0, 1e6}) for (double ppm : {-100.0, 100.0})   // off-centre at 6 Msps: at 4 Msps the 2.7 MHz carrier would stick out of the input
                cs.push_back({2, 2e6, off == 0 ? 4e6 : 6e6, off, ppm, 0.35, s2QefEsN0(kQpsk, 5, false) + d, 4.0});
    }
    for (const Case& k : cs) jobs.add([k] { runOne(k); });
    jobs.run();
    jprintf(fails ? "dvbs srsearch: FAILED (%d)\n" : "dvbs srsearch: ok\n", fails.load());
    return fails ? 1 : 0;
}

// CMMB test signal: the level, the spectrum, the carrier offset, the noise and the packet source.
#include "dect2/cmmb/cmmb_gen.h"
#include "dect2/cmmb/cmmb_ofdm.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

using namespace dect2;
using namespace dect2::cmmb;

static int failures = 0;
#define CHECK(c, ...) do { if (!(c)) { failures++; printf("FAIL line %d: %s  ", __LINE__, #c); printf(__VA_ARGS__); printf("\n"); } } while (0)

namespace {

constexpr int kFft = 4096;

// The average power spectrum of the signal: one value per bin of a 4096 point transform at 10 MHz.
// The sum of the values is the mean power of the samples.
std::vector<double> periodogram(const std::vector<cf32>& x, Fft& fft) {
    std::vector<double> p((size_t)kFft, 0.0);
    std::vector<cf32> blk((size_t)kFft), f((size_t)kFft);
    size_t blocks = 0;
    for (size_t off = 0; off + (size_t)kFft <= x.size(); off += (size_t)kFft) {
        std::memcpy(blk.data(), &x[off], sizeof(cf32) * (size_t)kFft);
        fft.forward(blk.data(), f.data());
        for (int k = 0; k < kFft; k++) p[(size_t)k] += (double)std::norm(f[(size_t)k]) / (double)(kFft * kFft);
        blocks++;
    }
    for (auto& v : p) v /= (double)blocks;
    return p;
}

// The bins the carriers of a slot use: 1..1538 and 2558..4095 (5.7)
bool isCarrierBin(int k) { return (k >= 1 && k <= 1538) || (k >= 2558 && k <= 4095); }

} // namespace

int main() {
    // ---- the numbered test packets
    {
        auto src = testPacketSource(12345);
        uint8_t pkt[188];
        uint32_t expect = 0;
        for (int i = 0; i < 20; i++) {
            src(pkt);
            uint32_t num = 0xFFFFFFFFu;
            CHECK(checkTestPacket(pkt, 12345, &num), "the test packet %d does not check", i);
            CHECK(num == expect, "the test packet %d carries the number %u", i, num);
            expect++;
        }
        src(pkt);
        uint8_t copy[188];
        std::memcpy(copy, pkt, 188);
        copy[100] ^= 0x40;
        uint32_t num = 0xFFFFFFFFu;
        CHECK(!checkTestPacket(copy, 12345, &num), "a corrupted packet checks");
        num = 0xFFFFFFFFu;
        CHECK(!checkTestPacket(copy, 999, &num), "a packet of another seed checks");
        // the number that does not come is reported
        num = 7;
        CHECK(!checkTestPacket(copy, 12345, &num) && num != 7, "the number is not updated");
    }

    // ---- the level and the spectrum of the test signal
    Fft fft;
    {
        SignalConfig sc;
        sc.rate = 10e6;
        sc.snrDb = 200;                 // no noise: the spectrum is the signal alone
        sc.tx.mod = Modulation::Qpsk;
        sc.tx.rate = LdpcRate::Half;
        sc.tx.rs = RsCode::R224;
        Signal sig(sc, testPacketSource(1));
        std::vector<cf32> x(250000);
        sig.generate(x.data(), x.size());

        // the rms of the output is the configured one
        double p = 0.0;
        float peak = 0.f;
        for (size_t i = 20000; i < x.size(); i++) {
            p += (double)x[i].real() * x[i].real() + (double)x[i].imag() * x[i].imag();
            peak = std::max(peak, std::max(std::fabs(x[i].real()), std::fabs(x[i].imag())));
        }
        p /= (double)(x.size() - 20000);
        const double rms = std::sqrt(p);
        CHECK(std::fabs(rms - sc.rms) < 0.01, "the rms is %.4f", rms);
        CHECK(peak < 0.9f, "the peak is %.3f", peak);

        // the spectrum: the carriers are on the bins of 5.7 and the virtual bins are empty
        const std::vector<double> sp = periodogram(x, fft);
        double sigPow = 0.0, noisePow = 0.0;
        int nEmpty = 0;
        for (int k = 0; k < kFft; k++) {
            if (isCarrierBin(k)) sigPow += sp[(size_t)k];
            else { noisePow += sp[(size_t)k]; nEmpty++; }
        }
        const double noisePerBin = noisePow / nEmpty;
        const double carrierMean = (sigPow - noisePerBin * 3076.0) / 3076.0;
        CHECK(carrierMean > 20.0 * noisePerBin, "the carriers are only %.1f times the noise", carrierMean / noisePerBin);
        CHECK(noisePerBin < carrierMean / 20.0, "the virtual bins are not empty");
        // the sum of the spectrum is the mean power of the samples
        double total = 0.0;
        for (int k = 0; k < kFft; k++) total += sp[(size_t)k];
        CHECK(std::fabs(total - rms * rms) < 0.2 * rms * rms, "the spectrum sums to %.5f, the power is %.5f", total, rms * rms);
    }

    // ---- the carrier offset: the spectrum moves
    {
        auto edgeBin = [&](double cfoHz) {
            SignalConfig sc;
            sc.rate = 10e6;
            sc.snrDb = 200;
            sc.cfoHz = cfoHz;
            Signal sig(sc, testPacketSource(1));
            std::vector<cf32> x(150000);
            sig.generate(x.data(), x.size());
            const std::vector<double> sp = periodogram(x, fft);
            double carrier = 0.0;                       // the level of a carrier
            for (int k = 100; k < 1400; k++) carrier += sp[(size_t)k];
            carrier /= 1300.0;
            int last = 0;
            for (int k = 1; k <= 2048; k++) if (sp[(size_t)k] > 0.3 * carrier) last = k;
            return last;
        };
        const int plain = edgeBin(0.0);
        CHECK(plain >= 1534 && plain <= 1542, "the highest carrier is at the bin %d, expected 1538", plain);
        const int shifted = edgeBin(100e3);
        const int expect = plain + (int)std::lround(100e3 / (10e6 / kFft));
        CHECK(std::abs(shifted - expect) <= 2, "the carrier offset moved the edge to the bin %d, expected %d", shifted, expect);
        CHECK(shifted > plain, "the carrier offset did not move the spectrum");
    }

    // ---- the noise: the C/N in the 8 MHz channel
    {
        SignalConfig sc;
        sc.rate = 10e6;
        sc.snrDb = 20;
        Signal sig(sc, testPacketSource(1));
        std::vector<cf32> x(250000);
        sig.generate(x.data(), x.size());
        const std::vector<double> sp = periodogram(x, fft);
        double sigPow = 0.0, noisePow = 0.0;
        int nEmpty = 0;
        for (int k = 0; k < kFft; k++) {
            if (isCarrierBin(k)) sigPow += sp[(size_t)k];
            else { noisePow += sp[(size_t)k]; nEmpty++; }
        }
        const double noisePerBin = noisePow / nEmpty;
        const double signal = sigPow - noisePerBin * 3076.0;
        // the noise in the 8 MHz channel: the bins are 10 MHz / 4096 wide
        const double noiseInChannel = noisePerBin * (8e6 / (10e6 / kFft));
        const double cn = signal / noiseInChannel;
        const double want = std::pow(10.0, sc.snrDb / 10.0);
        CHECK(std::fabs(10.0 * std::log10(cn / want)) < 1.0, "the C/N is %.1f dB, expected %.1f dB",
              10.0 * std::log10(cn), sc.snrDb);
    }

    // ---- the echo channel: the delayed copy comes back
    {
        SignalConfig sc;
        sc.rate = 10e6;
        sc.snrDb = 200;
        sc.echoes.push_back({10.0, 500.0});        // a weak echo 500 samples later
        Signal sig(sc, testPacketSource(1));
        std::vector<cf32> x(200000);
        sig.generate(x.data(), x.size());
        double p = 0.0;
        for (size_t i = 20000; i < x.size(); i++) p += (double)x[i].real() * x[i].real() + (double)x[i].imag() * x[i].imag();
        p /= (double)(x.size() - 20000);
        const double rms = std::sqrt(p);
        CHECK(std::fabs(rms - sc.rms) < 0.01, "the rms with the echo is %.4f", rms);
    }

    // ---- the test signal of the engine
    {
        SynthConfig cfg;
        cfg.modeOpt[4] = 1;                       // the numbered test packets
        CHECK(makeCmmbSynth(cfg, 7.9e6) == nullptr, "there is a synth below 8 Msps");
        auto synth = makeCmmbSynth(cfg, 10e6);
        CHECK(synth != nullptr, "there is no synth at 10 Msps");
        if (synth) {
            CHECK(std::fabs(synth->sampleRate() - 10e6) < 1.0, "the sample rate is %.1f", synth->sampleRate());
            std::vector<cf32> buf(8192);
            synth->generate(buf.data(), buf.size());
            double p = 0.0;
            for (size_t i = 4000; i < buf.size(); i++) p += (double)buf[i].real() * buf[i].real() + (double)buf[i].imag() * buf[i].imag();
            p /= (double)(buf.size() - 4000);
            CHECK(std::fabs(std::sqrt(p) - 0.22) < 0.02, "the rms of the synth is %.4f", std::sqrt(p));
        }
    }

    printf(failures ? "cmmb_gen: %d FAILED\n" : "cmmb_gen: all passed\n", failures);
    return failures ? 1 : 0;
}

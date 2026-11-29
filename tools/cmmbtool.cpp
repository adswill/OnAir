// cmmbtool: the CMMB test signal and the receiver on files.
//   cmmbtool gen out.cs8 [signal options] [--seconds 2] [--rate 10e6] [--format cs8|cf32]
//   cmmbtool rx <iq-file> [--rate 10e6] [--format cs8|cu8|cs16|cf32] [--seconds n] [--ts out.ts] [--check] [--threads n] [--chunk n] [--verbose]
//   cmmbtool sweep [signal options] --from 10 --to 24 --step 2 [--seconds 3]     (generator -> receiver in memory, packets checked)
// Signal options: --mod bpsk|qpsk|qam16  --rate-code half|threeq  --rs 240|224|192|176  --scrambler n  --txid n
//   --snr dB  --cfo Hz  --ppm ppm  --echo dB:samples (repeatable; negative samples arrive before the main path)
//   --payload demo|test  --seed n  --level rms
// --check on rx: the packets are the numbered test packets of `gen --payload test`; counts good, wrong and missing ones.
// A WAV file of IQ data is read as it is: the probe finds the samples and the rate in the file, so
// --format and --rate are only needed for a raw stream.
//
// The signal is the broadcast channel of GY/T 220.1-2006 in its 8 MHz variant: 10 MHz sample rate, 4096 point
// transform, a beacon (the transmitter identification and the two sync signals) and 53 OFDM symbols per 25 ms slot.
#include "dect2/cmmb/cmmb_gen.h"
#include "dect2/cmmb/cmmb_chain.h"
#include "dect2/cmmb/cmmb_rx.h"
#include "dect2/cmmb/cmmb_tel.h"
#include "dect2/source/iq_file.h"
#include "dect2/tv/demo_ts.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <string>
#include <vector>

using namespace dect2;
using namespace dect2::cmmb;

namespace {

struct Args {
    int argc; char** argv; int i;
    bool more() const { return i < argc; }
    std::string next() { return argv[i++]; }
};

struct SigOpts {
    SignalConfig sc;
    bool testPayload = false;
    double seconds = 2.0;
    std::string format = "cs8";
    uint32_t seed = 1;
};

const char* modName(Modulation m) { return m == Modulation::Bpsk ? "BPSK" : m == Modulation::Qpsk ? "QPSK" : "16QAM"; }

// The payload of one slot for the configuration of Annex E, in bits (the "每时隙净荷" column is in kbit per slot).
double netBitrate(Modulation mod, LdpcRate rate, RsCode rs) {
    for (const Payload& p : payloadTable())
        if (p.mod == mod && p.rate == rate && p.rs == rs) return p.kbpsPerSlot * 1000.0 / 40.0;   // the table is in kbit per slot, a slot is 25 ms
    return 0;
}

// Returns 1 when the option was a signal option and was consumed, 0 when it is not one, -1 on a bad value
int signalOption(const std::string& a, Args& g, SigOpts& o) {
    SignalConfig& sc = o.sc;
    auto val = [&]() -> std::string { return g.more() ? g.next() : std::string(); };
    if (a == "--mod") {
        const std::string v = val();
        if (v == "bpsk") sc.tx.mod = Modulation::Bpsk; else if (v == "qpsk") sc.tx.mod = Modulation::Qpsk;
        else if (v == "qam16" || v == "16qam") sc.tx.mod = Modulation::Qam16; else return -1;
    } else if (a == "--rate-code") {
        const std::string v = val();
        if (v == "half" || v == "0.5") sc.tx.rate = LdpcRate::Half; else if (v == "threeq" || v == "0.75" || v == "threequarters") sc.tx.rate = LdpcRate::ThreeQuarters; else return -1;
    } else if (a == "--rs") {
        const std::string v = val();
        if (v == "240") sc.tx.rs = RsCode::R240; else if (v == "224") sc.tx.rs = RsCode::R224;
        else if (v == "192") sc.tx.rs = RsCode::R192; else if (v == "176") sc.tx.rs = RsCode::R176; else return -1;
    } else if (a == "--scrambler") sc.tx.scramblerOption = atoi(val().c_str());
    else if (a == "--txid") sc.tx.txIdIndex = atoi(val().c_str());
    else if (a == "--snr") sc.snrDb = atof(val().c_str());
    else if (a == "--cfo") sc.cfoHz = atof(val().c_str());
    else if (a == "--ppm") sc.sroPpm = atof(val().c_str());
    else if (a == "--echo") {
        const std::string v = val();
        const size_t c = v.find(':');
        if (c == std::string::npos) return -1;
        sc.echoes.push_back({atof(v.substr(0, c).c_str()), atof(v.substr(c + 1).c_str())});
    } else if (a == "--payload") { const std::string v = val(); if (v == "test") o.testPayload = true; else if (v == "demo") o.testPayload = false; else return -1; }
    else if (a == "--seed") { o.seed = (uint32_t)atol(val().c_str()); sc.seed = o.seed; }
    else if (a == "--level") sc.rms = (float)atof(val().c_str());
    else if (a == "--seconds") o.seconds = atof(val().c_str());
    else if (a == "--rate") sc.rate = atof(val().c_str());
    else if (a == "--format") o.format = val();
    else return 0;
    return 1;
}

FrameTx::TsSource makeSource(const SigOpts& o) {
    if (o.testPayload) return testPacketSource(o.seed);
    return demoTsSource(netBitrate(o.sc.tx.mod, o.sc.tx.rate, o.sc.tx.rs));
}

double threadCpu() { timespec ts; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts); return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9; }

void describe(const SigOpts& o) {
    const TxConfig& t = o.sc.tx;
    printf("signal: %s, LDPC %s, RS(240,%d), scrambler %d, TxID %d, %.3f Mbit/s, C/N %.1f dB, cfo %.0f Hz, clock %.1f ppm, %zu echo(es), %s, %.4g Msps\n",
           modName(t.mod), t.rate == LdpcRate::Half ? "1/2" : "3/4", rsInfoBytes(t.rs), t.scramblerOption, t.txIdIndex,
           netBitrate(t.mod, t.rate, t.rs) / 1e6, o.sc.snrDb, o.sc.cfoHz, o.sc.sroPpm, o.sc.echoes.size(),
           o.testPayload ? "numbered test packets" : "test programme", o.sc.rate / 1e6);
}

int cmdGen(Args& g) {
    SigOpts o;
    std::string path;
    while (g.more()) {
        const std::string a = g.next();
        const int r = signalOption(a, g, o);
        if (r < 0) { fprintf(stderr, "bad value for %s\n", a.c_str()); return 1; }
        if (r == 0) { if (a[0] == '-' || !path.empty()) { fprintf(stderr, "unknown option %s\n", a.c_str()); return 1; } path = a; }
    }
    if (path.empty()) { fprintf(stderr, "usage: cmmbtool gen out.cs8 [options]\n"); return 1; }
    if (o.sc.rate < 8e6) { fprintf(stderr, "the channel is 8 MHz wide: --rate 8e6 or more\n"); return 1; }
    describe(o);
    Signal sig(o.sc, makeSource(o));
    std::ofstream f(path, std::ios::binary);
    if (!f) { fprintf(stderr, "cannot write %s\n", path.c_str()); return 1; }
    const size_t total = (size_t)(o.seconds * o.sc.rate), block = 1 << 16;
    std::vector<cf32> x(block);
    std::vector<int8_t> b8;
    for (size_t done = 0; done < total;) {
        const size_t n = std::min(block, total - done);
        sig.generate(x.data(), n);
        if (o.format == "cf32") f.write((const char*)x.data(), (std::streamsize)(n * sizeof(cf32)));
        else {
            b8.resize(n * 2);
            for (size_t i = 0; i < n; i++) {
                b8[2 * i] = (int8_t)std::lround(std::max(-1.f, std::min(127.f / 128.f, x[i].real())) * 128.f);
                b8[2 * i + 1] = (int8_t)std::lround(std::max(-1.f, std::min(127.f / 128.f, x[i].imag())) * 128.f);
            }
            f.write((const char*)b8.data(), (std::streamsize)b8.size());
        }
        done += n;
    }
    printf("wrote %.2f s (%zu samples, %s) to %s\n", o.seconds, total, o.format.c_str(), path.c_str());
    return 0;
}

// Packet bookkeeping for --check
struct Checker {
    bool on = false;
    uint64_t good = 0, wrong = 0, missing = 0, backwards = 0, total = 0;
    uint32_t expect = 0xFFFFFFFFu;
    uint32_t seed = 1;
    std::vector<uint8_t> ts;
    bool keep = false;
    void packets(const uint8_t* p, size_t n) {
        // MFS mode from the chain: count is the byte length of one multiplex frame.
        if (n >= 4 && p[0] == 0 && p[1] == 0 && p[2] == 0 && p[3] == 1) {
            total += 1;
            if (keep) ts.insert(ts.end(), p, p + n);
            return;
        }
        total += n;
        if (keep) ts.insert(ts.end(), p, p + n * 188);
        if (!on) return;
        for (size_t i = 0; i < n; i++) {
            uint32_t num = 0xFFFFFFFFu;
            if (checkTestPacket(p + i * 188, seed, &num)) {
                good++;
                if (expect != 0xFFFFFFFFu) { if (num < expect) backwards++; else missing += num - expect; }
                expect = num + 1;
            } else wrong++;
        }
    }
};

void printTelemetry(const Telemetry& t) { printf("  %s\n", cmmbSummary(t).c_str()); }

int cmdRx(Args& g) {
    std::string path, out, format;   // the format and the rate are taken from the file when it says them
    double rate = 0;
    double seconds = -1;             // how much of the file to read; all of it when it is negative
    int threads = -1;
    size_t chunk = 16384;
    bool verbose = false;
    TxConfig cfg;                       // the physical layer configuration the chain runs in
    Checker chk;
    while (g.more()) {
        const std::string a = g.next();
        if (a == "--rate" && g.more()) rate = atof(g.next().c_str());
        else if (a == "--seconds" && g.more()) seconds = atof(g.next().c_str());
        else if (a == "--format" && g.more()) format = g.next();
        else if (a == "--ts" && g.more()) out = g.next();
        else if (a == "--threads" && g.more()) threads = atoi(g.next().c_str());
        else if (a == "--chunk" && g.more()) chunk = (size_t)std::max(1L, atol(g.next().c_str()));
        else if (a == "--mod" && g.more()) {
            const std::string v = g.next();
            if (v == "bpsk") cfg.mod = Modulation::Bpsk;
            else if (v == "qpsk") cfg.mod = Modulation::Qpsk;
            else if (v == "16qam") cfg.mod = Modulation::Qam16;
            else { fprintf(stderr, "unknown modulation %s\n", v.c_str()); return 1; }
        }
        else if (a == "--rate-code" && g.more()) {
            const std::string v = g.next();
            if (v == "1/2" || v == "half") cfg.rate = LdpcRate::Half;
            else if (v == "3/4" || v == "three-quarters") cfg.rate = LdpcRate::ThreeQuarters;
            else { fprintf(stderr, "unknown rate %s\n", v.c_str()); return 1; }
        }
        else if (a == "--rs" && g.more()) {
            const std::string v = g.next();
            if (v == "240") cfg.rs = RsCode::R240;
            else if (v == "224") cfg.rs = RsCode::R224;
            else if (v == "192") cfg.rs = RsCode::R192;
            else if (v == "176") cfg.rs = RsCode::R176;
            else { fprintf(stderr, "unknown Reed-Solomon code %s\n", v.c_str()); return 1; }
        }
        else if (a == "--scrambler" && g.more()) cfg.scramblerOption = atoi(g.next().c_str());
        else if (a == "--check") chk.on = true;
        else if (a == "--verbose") verbose = true;
        else if (a[0] != '-' && path.empty()) path = a;
        else { fprintf(stderr, "unknown option %s\n", a.c_str()); return 1; }
    }
    if (path.empty()) { fprintf(stderr, "usage: cmmbtool rx <iq-file> [--rate 10e6] [--format cs8|cu8|cs16|cf32] [--seconds n] [--ts out.ts] [--check] [--mod bpsk|qpsk|16qam] [--rate-code 1/2|3/4] [--rs 240|224|192|176] [--scrambler 0..7]\n"); return 1; }
    std::ifstream f(path, std::ios::binary);
    if (!f) { fprintf(stderr, "cannot open %s\n", path.c_str()); return 1; }
    // The file is often a WAV: the probe finds where the samples start and what they are, so the
    // header is not read as samples (and the rate comes from the file when it says one).
    IqFileInfo info;
    std::string perr;
    uint64_t offset = 0;
    if (probeIqFile(path, info, perr, false) && info.dataPath == path) {
        offset = info.offsetBytes;
        if (format.empty()) format = info.format == FileFormat::CI16 ? "cs16" : info.format == FileFormat::CU8 ? "cu8"
                                        : info.format == FileFormat::CF32 ? "cf32" : "cs8";
        if (rate <= 0 && info.sampleRate > 0) rate = info.sampleRate;
    }
    if (format.empty()) format = "cs8";
    if (rate <= 0) rate = 10e6;
    f.seekg((std::streamoff)offset);
    chk.keep = !out.empty();
    CmmbReceiver rx;
    rx.configure(rate, 8.0);
    rx.setConfig(cfg);
    if (!rx.ready()) { fprintf(stderr, "the sample rate is too low: the channel needs 8 Msps or more\n"); return 1; }
    if (threads >= 0) rx.setDecoderThreads(threads);
    rx.setLossless(true);   // a file or a generated signal: wait for the decoders
    rx.setPacketCallback([&](const uint8_t* p, size_t n, double) { chk.packets(p, n); });
    rx.setLogCallback([](const std::string& s) { printf("  [log] %s\n", s.c_str()); });
    const size_t bps = format == "cf32" ? 8 : format == "cs16" ? 4 : 2, block = 1 << 18;
    std::vector<unsigned char> raw(block * bps);
    std::vector<cf32> x(block);
    uint64_t total = 0, lastSeq = 0;
    double cpu = 0, lastPrint = 0;
    const auto t0 = std::chrono::steady_clock::now();
    Telemetry t;
    while (f) {
        if (seconds > 0 && (double)total / rate >= seconds) break;
        f.read((char*)raw.data(), (std::streamsize)raw.size());
        const size_t got = (size_t)f.gcount() / bps;
        if (!got) break;
        for (size_t i = 0; i < got; i++) {
            if (format == "cf32") { float re, im; memcpy(&re, &raw[i * 8], 4); memcpy(&im, &raw[i * 8 + 4], 4); x[i] = cf32(re, im); }
            else if (format == "cs16") { int16_t re, im; memcpy(&re, &raw[i * 4], 2); memcpy(&im, &raw[i * 4 + 2], 2); x[i] = cf32(re / 32768.f, im / 32768.f); }
            else if (format == "cu8") x[i] = cf32(((int)raw[2 * i] - 127.5f) / 127.5f, ((int)raw[2 * i + 1] - 127.5f) / 127.5f);
            else x[i] = cf32((int8_t)raw[2 * i] / 128.f, (int8_t)raw[2 * i + 1] / 128.f);
        }
        for (size_t at = 0; at < got; at += chunk) {
            const size_t n = std::min(chunk, got - at);
            const double c0 = threadCpu();
            rx.feed(x.data() + at, n);
            cpu += threadCpu() - c0;
            total += n;
            if (rx.telemetry(t, lastSeq)) {
                lastSeq = t.seq;
                const double now = (double)total / rate;
                if (verbose && now - lastPrint >= 1.0) { lastPrint = now; printf("t=%.1f s", now); printTelemetry(t); }
            }
        }
    }
    rx.flush();
    const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    rx.telemetry(t, 0);
    printf("read %.2f s of signal in %.2f s (feed() on one thread: %.1fx real time, whole run %.1fx)\n", (double)total / rate, wall, (double)total / rate / std::max(cpu, 1e-9), (double)total / rate / std::max(wall, 1e-9));
    printTelemetry(t);
    printf("  slot %d, C/N %.1f dB, MER %.1f dB, CFO %.0f Hz, LDPC %d iterations, codewords ok %llu bad %llu, RS errors %llu, %.3f Mbit/s\n",
           t.slotNumber, t.snrDb, t.merDb, t.cfoHz, t.ldpcIterations, (unsigned long long)t.blocksOk, (unsigned long long)t.blocksBad,
           (unsigned long long)t.rsErrors, t.netMbps);
    printf("  TEMPORARY slots dropped: %llu\n", (unsigned long long)dect2::cmmb::gSlotsDropped);
    {   // TEMPORARY: the share of the ones in the raw decision and in the decoded codeword. A raw
        // decision that is almost all ones means the soft bits are inverted.
        const auto& r = dect2::cmmb::gRawOnes;
        const auto& d = dect2::cmmb::gDecOnes;
        if (!r.empty() && r.size() == d.size()) {
            double sr = 0, sd = 0;
            int allOnes = 0, allZero = 0;
            for (size_t i = 0; i < r.size(); i++) {
                sr += r[i]; sd += d[i];
                if (d[i] == kLdpcLength) allOnes++;
                if (d[i] == 0) allZero++;
            }
            printf("  the ones: the raw decision %.2f%%, the decoded codeword %.2f%%, the all-ones codewords %d, the all-zero %d\n",
                   100.0 * sr / (double)(r.size() * kLdpcLength), 100.0 * sd / (double)(d.size() * kLdpcLength),
                   allOnes, allZero);
        }
    }
    {   // TEMPORARY: the share of the ones in the raw decision, per slot and per codeword: a codeword
        // whose decision is almost all ones has its bits inverted.
        printf("  the ones of the raw decision (per 100), the slots by the codewords:\n");
        const auto& m = dect2::cmmb::gSlotOnes;
        for (size_t s = 0; s < m.size() && s < 16; s++) {
            if (m[s].empty()) continue;
            printf("   slot %2zu:", s);
            for (int v : m[s]) printf(" %3d", v * 100 / kLdpcLength);
            printf("\n");
        }
    }
    {   // TEMPORARY diagnostic: the bit errors of the input against the decoded output
        for (int k = 0; k < 2; k++) {
            if (dect2::cmmb::gErrHist[k].empty()) continue;
            std::vector<int> v = dect2::cmmb::gErrHist[k];
            std::sort(v.begin(), v.end());
            size_t nz = 0; double sum = 0; int mx = 0;
            for (int e : v) { if (e) nz++; sum += e; if (e > mx) mx = e; }
            printf("  the codewords that %s: %zu, the bit errors: the mean %.1f  the median %d  the worst %d  the share with none %.1f%%\n",
                   k ? "converged" : "failed", v.size(), sum / (double)v.size(), v[v.size()/2], mx, 100.0 * (v.size()-nz)/v.size());
        }
    }
    {   // TEMPORARY: the syndrome of the raw decision, per slot and per codeword: it needs no
        // ground truth, and it says how many bit errors the channel made (about three broken
        // checks per error). The rows are the slots, the columns the codewords.
        printf("  the syndrome of the raw decision, the slots by the codewords:\n");
        const auto& m = dect2::cmmb::gSlotMatrix;
        for (size_t s = 0; s < m.size() && s < 24; s++) {
            if (m[s].empty()) continue;
            printf("   slot %2zu:", s);
            for (int v : m[s]) printf(" %4d", v);
            printf("\n");
        }
    }
    {   // TEMPORARY: the bit errors per slot and per codeword
        printf("  the bit errors, the slots by the codewords:\n");
        const auto& m = dect2::cmmb::gSlotErrMatrix;
        for (size_t s = 0; s < m.size() && s < 24; s++) {
            if (m[s].empty()) continue;
            printf("   slot %2zu:", s);
            for (int v : m[s]) printf(" %4d", v);
            printf("\n");
        }
    }
    {   // TEMPORARY: the bit errors per slot
        std::vector<double> per(400, 0.0);
        std::vector<int> cnt(400, 0);
        for (auto& pr : dect2::cmmb::gSlotErr) {
            if (pr.first < 0 || pr.first >= (int)per.size()) continue;
            per[pr.first] += pr.second; cnt[pr.first]++;
        }
        printf("  the bit errors per slot: ");
        for (size_t i = 0; i < per.size() && i < 24; i++)
            if (cnt[i]) printf("%zu:%.0f ", i, per[i]/cnt[i]);
        printf("\n");
    }
    printf("upper layer: %llu frames/packets", (unsigned long long)chk.total);
    if (chk.on) printf(" (%llu good, %llu wrong, %llu missing between good ones, %llu out of order)", (unsigned long long)chk.good, (unsigned long long)chk.wrong, (unsigned long long)chk.missing, (unsigned long long)chk.backwards);
    printf("\n");
    if (!out.empty()) { std::ofstream o(out, std::ios::binary); o.write((const char*)chk.ts.data(), (std::streamsize)chk.ts.size()); printf("written to %s\n", out.c_str()); }
    if (chk.on) return chk.good > 0 && chk.wrong == 0 ? 0 : 2;
    return chk.total ? 0 : 2;
}

// Generator -> receiver in memory over a range of C/N values: packets are checked, so a number here is a measured result
int cmdSweep(Args& g) {
    SigOpts o;
    o.testPayload = true;
    o.seconds = 3.0;
    double from = 10, to = 24, step = 2;
    int threads = -1;
    while (g.more()) {
        const std::string a = g.next();
        if (a == "--from" && g.more()) from = atof(g.next().c_str());
        else if (a == "--to" && g.more()) to = atof(g.next().c_str());
        else if (a == "--step" && g.more()) step = atof(g.next().c_str());
        else if (a == "--threads" && g.more()) threads = atoi(g.next().c_str());
        else {
            const int r = signalOption(a, g, o);
            if (r <= 0) { fprintf(stderr, "bad option %s\n", a.c_str()); return 1; }
        }
    }
    o.testPayload = true;
    describe(o);
    printf("   C/N   first pkt   packets good  wrong  missing   codewords ok/bad  LDPC it     MER   slot\n");
    for (double snr = from; snr <= to + 1e-9; snr += step) {
        SigOpts s = o;
        s.sc.snrDb = snr;
        Signal sig(s.sc, makeSource(s));
        CmmbReceiver rx;
        rx.configure(s.sc.rate, 8.0);
        // the receiver runs in the configuration of the signal it is given
        rx.setConfig(s.sc.tx);
        if (threads >= 0) rx.setDecoderThreads(threads);
        rx.setLossless(true);
        Checker chk; chk.on = true; chk.seed = s.seed;
        double first = -1, now = 0;
        rx.setPacketCallback([&](const uint8_t* p, size_t n, double) { chk.packets(p, n); if (first < 0 && chk.good) first = now; });
        const size_t total = (size_t)(s.seconds * s.sc.rate), block = 16384;
        std::vector<cf32> x(block);
        for (size_t done = 0; done < total;) {
            const size_t n = std::min(block, total - done);
            sig.generate(x.data(), n);
            for (auto& v : x) v = cf32(std::round(v.real() * 128.f) / 128.f, std::round(v.imag() * 128.f) / 128.f);
            now = (double)done / s.sc.rate;
            rx.feed(x.data(), n);
            done += n;
        }
        rx.flush();
        Telemetry t;
        rx.telemetry(t, 0);
        printf("  %5.1f   %8.2f   %9llu  %5llu  %7llu   %8llu/%-6llu  %7d   %5.1f   %3d\n", snr, first, (unsigned long long)chk.good, (unsigned long long)chk.wrong, (unsigned long long)chk.missing,
               (unsigned long long)t.blocksOk, (unsigned long long)t.blocksBad, t.ldpcIterations, t.merDb, t.slotNumber);
        fflush(stdout);
    }
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: cmmbtool gen|rx|sweep ... (see the top of tools/cmmbtool.cpp)\n");
        return 1;
    }
    Args g{argc, argv, 2};
    const std::string cmd = argv[1];
    if (cmd == "gen") return cmdGen(g);
    if (cmd == "rx") return cmdRx(g);
    if (cmd == "sweep") return cmdSweep(g);
    fprintf(stderr, "unknown command %s\n", cmd.c_str());
    return 1;
}

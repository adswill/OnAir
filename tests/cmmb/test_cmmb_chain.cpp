// CMMB receiver chain: the carriers of a slot in, the transport stream packets out.
// The transmitter model builds the carriers and the chain decodes them: no radio in between, so
// this checks the numbers of the standard (5.1 to 5.4) and the order of the packets.
#include "dect2/cmmb/cmmb_chain.h"
#include "dect2/cmmb/cmmb_defs.h"
#include "dect2/cmmb/cmmb_gen.h"
#include "dect2/cmmb/cmmb_tx.h"
#include "dect2/common/stable_random.h"

#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

using namespace dect2;
using namespace dect2::cmmb;

static int failures = 0;
#define CHECK(c, ...) do { if (!(c)) { failures++; printf("FAIL line %d: %s  ", __LINE__, #c); printf(__VA_ARGS__); printf("\n"); } } while (0)

struct Outcome {
    uint64_t good = 0, wrong = 0, missing = 0, backwards = 0;
    uint64_t packetsAt[16] = {};     // the packets after every slot
    Chain::Stats st;
};

// The packets of one slot: MI/2 rows of K information bytes, and the packets do not line up with
// the slots, so the count is a floor.
static uint64_t packetsOf(int slots, const TxConfig& cfg) {
    const int mi = byteInterleaverRows((int)cfg.mod, (int)cfg.rate);
    const int krs = rsInfoBytes(cfg.rs);
    const uint64_t bytes = (uint64_t)slots * (uint64_t)(mi / 2) * (uint64_t)krs;
    return bytes / 188;
}

// The carriers of the slots of the transmitter into the chain: the numbered packets come out.
static Outcome run(const TxConfig& cfg, int slots, int workers, uint32_t seed, double snrDb) {
    // the slots are pushed in a burst, faster than real time: wait for the workers instead of dropping
    Outcome o;
    FrameTx tx(cfg, testPacketSource(seed));
    Chain chain(cfg, workers);
    chain.setBlocking(true);
    std::vector<cf32> slot((size_t)geometry().slotSamples);
    std::vector<cf32> carriers;
    std::mt19937 rng(21);
    dect2::normal_distribution<float> nd(0.f, 1.f);
    const float sd = snrDb > 0 ? (float)std::sqrt(std::pow(10.0, -snrDb / 10.0) / 2.0) : 0.f;
    uint32_t expect = 0xFFFFFFFFu;
    auto cb = [&](const uint8_t* p, size_t n, double) {
        for (size_t i = 0; i < n; i++) {
            uint32_t num = 0xFFFFFFFFu;
            if (checkTestPacket(p + i * 188, seed, &num)) {
                o.good++;
                if (expect != 0xFFFFFFFFu) {
                    if (num < expect) o.backwards++;
                    else o.missing += num - expect;
                }
                expect = num + 1;
            } else o.wrong++;
        }
    };
    for (int s = 0; s < slots; s++) {
        tx.nextSlot(slot.data());
        const std::vector<cf32>& c = tx.lastCarriers();
        carriers = c;
        if (sd > 0.f) {
            for (auto& v : carriers) v += cf32(sd * nd(rng), sd * nd(rng));
        }
        chain.pushSlot(carriers.data(), carriers.size());
        chain.poll(cb);
        o.packetsAt[s] = o.good;
    }
    chain.flush(cb);
    o.st = chain.stats();
    return o;
}

int main() {
    TxConfig cfg;                      // QPSK, rate 1/2, RS(240,240), scrambler option 0

    // ---- the numbers of the standard: the packet count of a slot
    {
        const int mi = byteInterleaverRows((int)cfg.mod, (int)cfg.rate);
        const int krs = rsInfoBytes(cfg.rs);
        const int bps = bitsPerSymbol(cfg.mod);
        const int kldpc = ldpcInfoBits(cfg.rate);
        // 5.5.3: 138240 carriers carry symbols, 15 * bps LDPC codewords of 9216 bits
        CHECK(138240 * bps == 15 * bps * kLdpcLength, "the coded bits of a slot");
        // 5.1: MI rows of 240 bytes, and the block spans two slots
        CHECK(mi * 240 == 2 * (15 * bps * kldpc / 8), "the byte interleaver block is two slots");
        // Annex E: the payload of a slot. The table gives it in kbit per slot; the row of QPSK,
        // rate 1/2 and RS(240,240) is 138.240 kbit a slot (table E1), and the arithmetic of the
        // byte interleaver has to land on the number of the table.
        const double kbitPerSlot = (double)(mi / 2) * (double)krs * 8.0 / 1000.0;
        double annexE = 0.0;
        for (const auto& p : payloadTable()) {
            if (p.mod == cfg.mod && p.rate == cfg.rate && p.rs == cfg.rs) annexE = p.kbpsPerSlot;
        }
        printf("  QPSK 1/2 RS(240,240): %d rows, %d payload bytes a slot, %.3f kbit a slot (Annex E: %.3f), %.5f Mbit/s\n",
               mi, mi / 2 * krs, kbitPerSlot, annexE, kbitPerSlot * 40.0 / 1000.0);
        CHECK(std::fabs(kbitPerSlot - annexE) < 0.01, "the payload of a slot is %.3f kbit, the table says %.3f",
              kbitPerSlot, annexE);
        CHECK(std::fabs(kbitPerSlot - 138.240) < 0.01, "the payload of a slot is %.3f kbit", kbitPerSlot);
    }

    // ---- the chain on its own: no noise, the packets in order
    for (int workers : {0, 2}) {
        char name[64];
        snprintf(name, sizeof name, "chain, %d worker threads", workers);
        Outcome o = run(cfg, 8, workers, 5, 0);
        printf("  %-38s %llu good, %llu wrong, %llu missing, %llu backwards; codewords %llu/%llu, RS %llu/%llu\n", name,
               (unsigned long long)o.good, (unsigned long long)o.wrong, (unsigned long long)o.missing,
               (unsigned long long)o.backwards, (unsigned long long)o.st.codewordsOk, (unsigned long long)o.st.codewordsBad,
               (unsigned long long)o.st.rsBlocksOk, (unsigned long long)o.st.rsBlocksBad);
        CHECK(o.good == packetsOf(8, cfg), "%llu packets, expected %llu", (unsigned long long)o.good,
              (unsigned long long)packetsOf(8, cfg));
        CHECK(o.wrong == 0, "%llu wrong packets", (unsigned long long)o.wrong);
        CHECK(o.missing == 0, "%llu packets missing", (unsigned long long)o.missing);
        CHECK(o.backwards == 0, "the packets came out of order");
        CHECK(o.st.codewordsOk == 8 * 15 * 2, "%llu codewords decoded", (unsigned long long)o.st.codewordsOk);
        CHECK(o.st.codewordsBad == 0, "%llu codewords failed", (unsigned long long)o.st.codewordsBad);
        CHECK(o.st.codewordsDropped == 0, "%llu codewords dropped", (unsigned long long)o.st.codewordsDropped);
        CHECK(o.st.rsBlocksOk == 8 * 72, "%llu RS blocks", (unsigned long long)o.st.rsBlocksOk);
        CHECK(o.st.rsBlocksBad == 0, "%llu RS blocks failed", (unsigned long long)o.st.rsBlocksBad);
        // the byte interleaver spans two slots: the first packets come out of the second slot
        CHECK(o.packetsAt[0] == 0, "%llu packets after the first slot", (unsigned long long)o.packetsAt[0]);
        if (workers == 0) {
            // without workers the decoding happens inside pushSlot, so the block is out at once
            CHECK(o.packetsAt[1] == packetsOf(2, cfg), "%llu packets after the second slot", (unsigned long long)o.packetsAt[1]);
            CHECK(o.packetsAt[7] == packetsOf(8, cfg), "%llu packets after the eighth slot", (unsigned long long)o.packetsAt[7]);
        }
    }

    // ---- with noise: the soft bits still decode
    for (double snr : {25.0, 20.0, 15.0}) {
        char name[64];
        snprintf(name, sizeof name, "chain, %.0f dB", snr);
        Outcome o = run(cfg, 8, 2, 5, snr);
        printf("  %-38s %llu good, %llu wrong, %llu missing; codewords %llu/%llu\n", name, (unsigned long long)o.good,
               (unsigned long long)o.wrong, (unsigned long long)o.missing, (unsigned long long)o.st.codewordsOk,
               (unsigned long long)o.st.codewordsBad);
        CHECK(o.good == packetsOf(8, cfg), "%llu packets, expected %llu (codewords %llu ok, %llu bad, %llu dropped)", (unsigned long long)o.good,
              (unsigned long long)packetsOf(8, cfg), (unsigned long long)o.st.codewordsOk, (unsigned long long)o.st.codewordsBad,
              (unsigned long long)o.st.codewordsDropped);
        CHECK(o.wrong == 0, "%llu wrong packets", (unsigned long long)o.wrong);
        CHECK(o.missing == 0, "%llu packets missing", (unsigned long long)o.missing);
        CHECK(o.backwards == 0, "the packets came out of order");
        CHECK(o.st.slotsDropped == 0, "%llu slots dropped", (unsigned long long)o.st.slotsDropped);
    }

    // ---- overload: a live chain drops slots and says so; a blocking one drops none
    for (bool blocking : {false, true}) {
        const int slots = 24, nCw = 15 * bitsPerSymbol(cfg.mod);
        FrameTx tx(cfg, testPacketSource(5));
        std::vector<cf32> slot((size_t)geometry().slotSamples);
        std::vector<std::vector<cf32>> all;
        std::mt19937 rng(21);
        dect2::normal_distribution<float> nd(0.f, 1.f);
        const float sd = (float)std::sqrt(std::pow(10.0, -0.3) / 2.0);   // 3 dB: no codeword decodes, every one runs all its iterations
        for (int i = 0; i < slots; i++) {
            tx.nextSlot(slot.data());
            all.push_back(tx.lastCarriers());
            for (auto& v : all.back()) v += cf32(sd * nd(rng), sd * nd(rng));
        }
        Chain chain(cfg, 1);
        chain.setBlocking(blocking);
        // the worker holds its slots while the burst comes in: the queue keeps kQueueLimit of them, so the drops are exact
        if (!blocking) chain.pauseWorkerForTest(true);
        for (auto& c : all) chain.pushSlot(c.data(), c.size());
        chain.pauseWorkerForTest(false);
        chain.flush([](const uint8_t*, size_t, double) {});
        const Chain::Stats st = chain.stats();
        printf("  overload, %-12s %llu slots dropped, codewords %llu ok, %llu bad, %llu dropped\n", blocking ? "blocking:" : "non-blocking:",
               (unsigned long long)st.slotsDropped, (unsigned long long)st.codewordsOk, (unsigned long long)st.codewordsBad,
               (unsigned long long)st.codewordsDropped);
        CHECK(st.codewordsOk + st.codewordsBad + st.codewordsDropped == (uint64_t)slots * (uint64_t)nCw, "every codeword is decoded or counted as dropped");
        CHECK(st.codewordsDropped == st.slotsDropped * (uint64_t)nCw, "%llu slots, %llu codewords dropped", (unsigned long long)st.slotsDropped,
              (unsigned long long)st.codewordsDropped);
        if (blocking) CHECK(st.slotsDropped == 0, "%llu slots dropped with back-pressure", (unsigned long long)st.slotsDropped);
        else {
            const uint64_t kQueueLimit = 4;   // the slots a worker keeps waiting (cmmb_chain.cpp)
            CHECK(st.slotsDropped == (uint64_t)slots - kQueueLimit, "%llu slots dropped, expected %d", (unsigned long long)st.slotsDropped,
                  slots - (int)kQueueLimit);
            CHECK(st.codewordsOk + st.codewordsBad == kQueueLimit * (uint64_t)nCw, "the %llu kept slots decode",
                  (unsigned long long)kQueueLimit);
        }
    }

    printf(failures ? "cmmb_chain: %d FAILED\n" : "cmmb_chain: all passed\n", failures);
    return failures ? 1 : 0;
}

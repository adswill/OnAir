// CMMB (GY/T 220.1-2006): the receiver's forward error correction (see cmmb_chain.h).
//
// The chain walks the standard backwards:
//
//   the carriers of a slot (descrambled) -> the data carriers -> the soft demapper (5.4) -> the
//   bit de-interleaver (5.3) -> the LDPC decoder (5.2) -> the byte de-interleaver (5.1) -> the
//   Reed-Solomon decoder -> the payload -> the transport stream packets
//
// The numbers of a slot (8 MHz channel, 10 MHz sample rate, 4.3.1 and 5.5.3):
//
//   53 OFDM symbols of 3076 valid carriers; 2610 data carriers per symbol, 138330 per slot of
//   which the first 138240 carry symbols; 138240 * bps coded bits per slot; 15 * bps LDPC
//   codewords of 9216 bits; MI/2 Reed-Solomon codewords per slot, because the byte interleaver
//   block of MI rows spans two slots.
//
// The LDPC decoding runs on the worker threads. The slots come back in order through poll(), so a
// slot that is late never reorders the packets; when the workers are too far behind the oldest
// waiting slot is dropped (the stream keeps flowing) and counted.
#include "dect2/cmmb/cmmb_chain.h"
#include "dect2/common/stage_prof.h"
#include <cstdlib>
#include <cstdio>

#include "dect2/cmmb/cmmb_fec.h"
#include "dect2/cmmb/cmmb_mfs.h"
#include "dect2/cmmb/cmmb_ofdm.h"
#include "cmmb_slotinfo.h"
#include "dect2/common/thread_name.h"

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <thread>

namespace dect2::cmmb {

namespace {

// One slot is 25 ms (4.3.1).
constexpr double kSlotSeconds = 0.025;
// The slots waiting for a worker: four, about 100 ms of signal.
constexpr size_t kQueueLimit = 4;
// The transport stream packet of the physical layer (loopback / legacy).
constexpr size_t kTsPacket = 188;

// GY/T 220.2 Annex A: MPEG-style CRC-32, poly x^32+x^26+...+1, init all-ones,
// MSB first; after consuming the header including the CRC field the register is 0.
uint32_t crc32Mpeg2(const uint8_t* data, size_t n) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) {
        crc ^= (uint32_t)data[i] << 24;
        for (int b = 0; b < 8; b++) {
            if (crc & 0x80000000u) crc = (crc << 1) ^ 0x04C11DB7u;
            else crc <<= 1;
        }
    }
    return crc;
}

// Parse a GY/T 220.2 multiplex-frame header at p. Returns total header bytes
// including CRC (hdr_len+4), MF_ID, and the sum of subframe lengths; 0 on failure.
struct MfsHead {
    int total = 0;       // hdr_len + 4
    int mfId = -1;
    int payload = 0;     // sum of subframe lengths
};
MfsHead parseMfs(const uint8_t* p, size_t n) {
    MfsHead h;
    if (n < 9) return h;
    if (p[0] != 0 || p[1] != 0 || p[2] != 0 || p[3] != 1) return h;
    const int hdrLen = p[4];
    if (hdrLen < 12 || hdrLen > 80) return h;
    if (n < (size_t)hdrLen + 4) return h;
    const uint32_t stored = (uint32_t)p[hdrLen] << 24 | (uint32_t)p[hdrLen + 1] << 16 |
                            (uint32_t)p[hdrLen + 2] << 8 | (uint32_t)p[hdrLen + 3];
    if (crc32Mpeg2(p, (size_t)hdrLen) != stored) return h;
    int bitPos = 0;
    auto take = [&](int nbits) -> int {
        int v = 0;
        for (int i = 0; i < nbits; i++) {
            const int bi = 40 + bitPos++;
            v = (v << 1) | ((p[bi >> 3] >> (7 - (bi & 7))) & 1);
        }
        return v;
    };
    take(5);
    take(5);
    const int mfId = take(6);
    take(2);
    const int next = take(1);
    take(3);
    take(2);
    for (int i = 0; i < 6; i++) take(4);
    take(4);
    const int nsf = take(4);
    if (nsf < 1 || nsf > 15) return h;
    int payload = 0;
    for (int s = 0; s < nsf; s++) payload += take(24);
    if (next) take(40);
    h.total = hdrLen + 4;
    h.mfId = mfId;
    h.payload = payload;
    return h;
}

} // namespace

// The nearest scattered pilot of every carrier: the scattered pilots only depend on the parity of
// the symbol number, so the table is built once.
// ---------------------------------------------------------------------------------------------------
// The state of the chain: the configuration, the worker threads, their queues and the counters.
struct ChainState {
    struct Job {
        uint64_t seq = 0;
        bool sync = false;            // the byte interleaver starts a new block in this slot
        std::vector<float> llr;      // the coded bits of the slot, in the transmitted order
    };
    struct Result {
        uint64_t seq = 0;
        std::vector<uint8_t> bytes;  // the bytes of the byte interleaver that this slot carries
        std::vector<uint8_t> allBits;  // TEMPORARY: every decoded bit of the slot, codeword after codeword
        int ok = 0, bad = 0;         // the codewords that decoded and the ones that did not
        int iterations = 0;
        bool sync = false;
        bool dropped = false;
    };

    TxConfig cfg;
    int bps = 2;                    // the bits per symbol of the constellation
    int mi = 0;                     // the rows of the byte interleaver (Table 2)
    int krs = 0;                    // the information bytes of the Reed-Solomon code
    int kldpc = 0;                  // the information bits of the LDPC code
    int nCw = 0;                    // the LDPC codewords of a slot: 15 * bps
    int slotBytes = 0;              // the bytes of the byte interleaver that a slot carries
    int blockBytes = 0;             // the byte interleaver block: MI * 240 bytes, two slots
    // Annex C: the codeword position of every transmitted bit, and the other way round
    std::vector<uint16_t> colOrder, varIndex;
    int colMode = 0;              // TEMPORARY: where the information bits sit (0 tail, 1 Annex C, 2 inverse)
    int byteOrder = 0;            // TEMPORARY: the bit order inside a byte (0 the low bit first)
    int cwOrder = 0;              // TEMPORARY: the order of the codewords in the slot

    // the worker pool
    int workers = 0;
    std::vector<std::thread> threads;
    std::unique_ptr<LdpcDecoder> inlineDec;
    std::mutex mu;
    std::condition_variable cv, doneCv, spaceCv;
    std::atomic<bool> blocking{false};
    std::atomic<bool> paused{false};   // test hook: the workers take no slot while set
    std::deque<Job> queue;
    std::map<uint64_t, Result> done;
    uint64_t nextSeq = 0, nextOut = 0;
    int running = 0;
    bool stop = false;

    // the buffers of the collector: the bytes of the byte interleaver and the payload
    std::mutex bufMu;
    std::vector<uint8_t> byteBuf, tsBuf, rows, packets;
    bool aligned = false;
    int dumpedBlocks = 0;   // TEMPORARY: the number of payload blocks written out
    // TEMPORARY: GY/T 220.2 MFS → MPEG-TS so the existing TV player path can show H.264.
    MfsToTs mfsToTs;
    bool mfsToTsReady = false;
    std::vector<uint8_t> tsOut;

    Chain::Stats st;
    double pendingSecs = 0;

    // the working buffers of pushSlot
    std::vector<char> isContinuous;
    std::vector<cf32> symBuf;
    std::vector<float> llrBuf, deintBuf;

    void start(const TxConfig& c, int w);
    void shutdown();
    void workerLoop();
    void decodeSlot(LdpcDecoder& dec, const Job& job, Result& r);
    void submit(Job&& j);
    void collect(const Chain::PacketCb& cb, bool wait);
    void processBlocks(const Chain::PacketCb& cb);
    void pushSlot(const cf32* carriers, size_t count);
};

void ChainState::start(const TxConfig& c, int w) {
    cfg = c;
    bps = bitsPerSymbol(cfg.mod);
    mi = byteInterleaverRows((int)cfg.mod, (int)cfg.rate);
    if (const char* e = std::getenv("CMMB_MI")) mi = atoi(e);   // TEMPORARY: the rows of the byte interleaver
    krs = rsInfoBytes(cfg.rs);
    kldpc = ldpcInfoBits(cfg.rate);
    nCw = 15 * bps;
    slotBytes = nCw * kldpc / 8;          // the bytes of the byte interleaver in one slot
    blockBytes = mi * 240;                // the block of 5.1: it spans two slots
    // TEMPORARY: real IQ needs COL_ORDER (eq.10); default on. CMMB_COL=0 disables.
    colMode = 1;
    if (const char* e = std::getenv("CMMB_COL")) colMode = std::atoi(e);
    if (const char* e = std::getenv("CMMB_BORDER")) byteOrder = std::atoi(e);   // TEMPORARY
    if (const char* e = std::getenv("CMMB_CWORD")) cwOrder = std::atoi(e);   // TEMPORARY
    {
        const uint16_t* col = (cfg.rate == LdpcRate::Half) ? kColOrderHalf : kColOrderThreeQuarters;
        colOrder.assign(col, col + kLdpcLength);
        varIndex.assign(kLdpcLength, 0);
        for (int i = 0; i < kLdpcLength; i++) varIndex[colOrder[(size_t)i]] = (uint16_t)i;
    }
    workers = std::max(0, w);
    const Geometry& g = geometry();
    isContinuous.assign((size_t)g.validCarriers, 0);
    for (int p : continuousPilotPositions()) isContinuous[(size_t)p] = 1;
    inlineDec = std::make_unique<LdpcDecoder>(cfg.rate);
    for (int i = 0; i < workers; i++) threads.emplace_back(dect2::namedThread("onair-cmmb-w", [this] { workerLoop(); }));
}

void ChainState::shutdown() {
    {
        std::lock_guard<std::mutex> lk(mu);
        stop = true;
    }
    cv.notify_all();
    doneCv.notify_all();
    spaceCv.notify_all();
    for (auto& t : threads) t.join();
    threads.clear();
}

// ---------------------------------------------------------------------------------------------------
// The decoding of one slot: the LDPC codewords of the slot, then the bytes of the byte interleaver.
std::vector<int> gErrHist[2];   // TEMPORARY diagnostic
std::vector<std::pair<int,int>> gSlotErr;   // TEMPORARY: the slot and the bit errors
std::atomic<uint64_t> gSlotSeq{0};   // TEMPORARY
std::vector<int> gCodeSyn;   // TEMPORARY: the syndrome of the raw decision of every codeword
std::vector<int> gCodeCw;    // TEMPORARY: the index of the codeword inside its slot
std::mutex gDiagMu;   // TEMPORARY: the diagnostics below are filled by the workers

// TEMPORARY: one row per slot, one column per codeword: the syndrome of the raw decision.
std::vector<std::vector<int>> gSlotMatrix;   // TEMPORARY
std::vector<std::vector<int>> gSlotErrMatrix;   // TEMPORARY
std::vector<std::vector<int>> gSlotOnes;   // TEMPORARY: the ones of the raw decision per codeword
uint64_t gSlotsDropped = 0;   // TEMPORARY
std::vector<int> gRawOnes;   // TEMPORARY: the ones of the raw decision of every codeword
std::vector<int> gDecOnes;   // TEMPORARY: the ones of the decoded codeword: the bit errors per codeword

void ChainState::decodeSlot(LdpcDecoder& dec, const Job& job, Result& r) {
    r.bytes.assign((size_t)nCw * (size_t)kldpc / 8, 0);
    std::vector<uint8_t> bits((kLdpcLength + 7) / 8, 0);
    // TEMPORARY: the decoded codewords of the first slot, to compare them with the soft bits
    std::vector<uint8_t> dumpCw;
    // the diagnostics below cost more than the decoder itself (a mutex, three scans of every codeword, vectors that grow for ever): only with CMMB_DIAG=1
    static const bool diag = std::getenv("CMMB_DIAG") != nullptr;
    static const bool dumpBits = std::getenv("CMMB_DUMPBITS") != nullptr;
    static const bool dump3 = std::getenv("CMMB_DUMP3") != nullptr;
    const bool dump = std::getenv("CMMB_DUMP2") != nullptr;
    if (dump) dumpCw.reserve((size_t)nCw * (kLdpcLength + 7) / 8);
    for (int c = 0; c < nCw; c++) {
        const float* cl = &job.llr[(size_t)c * kLdpcLength];
        bool ok;
        { DECT2_STAGE("cmmb.ldpc"); ok = dec.decode(cl, bits.data()); }
        r.iterations = dec.iterations();
        if (ok) r.ok++;
        else r.bad++;
        if (dump) dumpCw.insert(dumpCw.end(), bits.begin(), bits.end());
        if (dumpBits) r.allBits.insert(r.allBits.end(), bits.begin(), bits.end());
        // TEMPORARY diagnostic: the bit errors of the input against the decoded output
        if (diag) {
            int err = 0;
            int rawOnes = 0;
            for (int i = 0; i < kLdpcLength; i++) {
                const int inBit = cl[i] < 0.f ? 1 : 0;
                const int outBit = (bits[(size_t)(i >> 3)] >> (i & 7)) & 1;
                rawOnes += inBit;
                if (inBit != outBit) err++;
            }
            int decOnes = 0;
            for (int i = 0; i < kLdpcLength; i++)
                decOnes += (bits[(size_t)(i >> 3)] >> (i & 7)) & 1;
            gRawOnes.push_back(rawOnes);
            gDecOnes.push_back(decOnes);
            gErrHist[ok ? 1 : 0].push_back(err);
            gSlotErr.push_back({(int)gSlotSeq, err});
            const int syn = dec.syndrome(cl);
            gCodeSyn.push_back(syn);
            gCodeCw.push_back(c);
            // TEMPORARY: the matrix of the syndromes, one row per slot
            {
                std::lock_guard<std::mutex> lk(gDiagMu);
                if ((int)gSlotMatrix.size() <= (int)job.seq) {
                    gSlotMatrix.resize((size_t)job.seq + 1);
                    gSlotErrMatrix.resize((size_t)job.seq + 1);
                    gSlotOnes.resize((size_t)job.seq + 1);
                }
                gSlotMatrix[(size_t)job.seq].resize((size_t)nCw, -1);
                gSlotErrMatrix[(size_t)job.seq].resize((size_t)nCw, -1);
                gSlotMatrix[(size_t)job.seq][(size_t)c] = syn;
                gSlotErrMatrix[(size_t)job.seq][(size_t)c] = err;
                gSlotOnes[(size_t)job.seq].resize((size_t)nCw, -1);
                gSlotOnes[(size_t)job.seq][(size_t)c] = rawOnes;
            }
        }
        // 5.2, equation (10): the transmitted order carries the parity bits first and the
        // information bits last, so the information of the codeword is the tail of the hard bits.
        // Annex C scatters that tail: the information bit s_m sits in the codeword position
        // COL_ORDER(9216-K+m), so 45% of the information bits are outside the tail.
        for (int j = 0; j < kldpc; j++) {
            const int m = kLdpcLength - kldpc + j;
            int i = m;
            if (colMode == 1) i = colOrder[(size_t)m];
            else if (colMode == 2) i = varIndex[(size_t)m];
            if (!((bits[(size_t)(i >> 3)] >> (i & 7)) & 1u)) continue;
            int cc = c;
            if (cwOrder == 1) cc = nCw - 1 - c;
            const int b = cc * kldpc + j;
            const int bit = (byteOrder == 1) ? (7 - (b & 7)) : (b & 7);
            r.bytes[(size_t)(b >> 3)] |= (uint8_t)(1u << bit);
        }
    }
    // TEMPORARY: the decoded codewords of the first slots
    if (dump && job.seq < 2) {
        FILE* f = std::fopen("/Volumes/data-ext/tmp/cmmb_cw.bin", job.seq == 0 ? "wb" : "ab");
        if (f) {
            std::fwrite(dumpCw.data(), 1, dumpCw.size(), f);
            std::fclose(f);
        }
    }
    // TEMPORARY: the raw byte stream of the first slots, before the byte interleaver is undone
    if (dump3 && job.seq < 40) {
        FILE* f = std::fopen("/Volumes/data-ext/tmp/cmmb_raw.bin", "ab");
        if (f) {
            std::fwrite(r.bytes.data(), 1, r.bytes.size(), f);
            std::fclose(f);
        }
    }
    // TEMPORARY: every decoded bit of the first slots, codeword after codeword, in codeword order.
    // Nothing is extracted or permuted here: this is the payload of the slot as the LDPC gives it,
    // so the position of the transport stream grid can be found from the data itself.
    if (dumpBits && job.seq < 2) {
        FILE* f = std::fopen("/Volumes/data-ext/tmp/cmmb_bits.bin", "ab");
        if (f) {
            std::fwrite(r.allBits.data(), 1, r.allBits.size(), f);
            std::fclose(f);
        }
    }
}

void ChainState::workerLoop() {
    LdpcDecoder dec(cfg.rate);
    for (;;) {
        Job job;
        {
            std::unique_lock<std::mutex> lk(mu);
            cv.wait(lk, [this] { return stop || (!paused.load() && !queue.empty()); });
            if (stop) return;
            job = std::move(queue.front());
            queue.pop_front();
            running++;
            spaceCv.notify_one();
        }
        Result r;
        r.seq = job.seq;
        r.sync = job.sync;
        decodeSlot(dec, job, r);
        {
            std::lock_guard<std::mutex> lk(mu);
            running--;
            done[r.seq] = std::move(r);
        }
        doneCv.notify_all();
    }
}

void ChainState::submit(Job&& j) {
    std::unique_lock<std::mutex> lk(mu);
    if (workers > 0 && blocking.load()) spaceCv.wait(lk, [this] { return stop || queue.size() < kQueueLimit; });
    j.seq = nextSeq++;
    if (workers == 0) {                   // no workers: the decoding happens inside the call
        Result r;
        r.seq = j.seq;
        r.sync = j.sync;
        decodeSlot(*inlineDec, j, r);
        done[r.seq] = std::move(r);
        doneCv.notify_all();
        return;
    }
    if (queue.size() >= kQueueLimit) {
        // the workers are behind: the oldest waiting slot goes, the newest is the most useful
        Result r;
        r.seq = queue.front().seq;
        r.dropped = true;
        done[r.seq] = std::move(r);
        queue.pop_front();
    }
    queue.push_back(std::move(j));
    cv.notify_one();
}

// ---------------------------------------------------------------------------------------------------
// The byte interleaver block (5.1) and the payload it carries.
void ChainState::processBlocks(const Chain::PacketCb& cb) {
    rows.assign((size_t)mi * 240, 0);
    while ((int)byteBuf.size() >= blockBytes) {
        byteDeinterleave(mi, byteBuf.data(), (size_t)blockBytes, rows.data());
        // every row of the block is one RS(240,K) codeword
        int good = 0;
        std::vector<uint8_t> info((size_t)krs, 0);
        std::vector<uint8_t> block((size_t)mi * (size_t)krs, 0);
        for (int r = 0; r < mi; r++) {
            if (!rsDecode(cfg.rs, &rows[(size_t)r * 240], info.data())) continue;
            good++;
            // 5.1: the upper layer filled the information region column by column, so the
            // payload of the block is the information region read the same way
            for (int j = 0; j < krs; j++) block[(size_t)(j * mi + r)] = info[(size_t)j];
        }
        const bool blockOk = good == mi;
        {
            std::lock_guard<std::mutex> lk(mu);
            st.rsBlocksOk += (uint64_t)good;
            st.rsBlocksBad += (uint64_t)(mi - good);
        }
        if (!blockOk) {
            if (!aligned) {
                // still looking for the start of a block: shift by half a block (one slot) and try
                byteBuf.erase(byteBuf.begin(), byteBuf.begin() + (long)slotBytes);
                continue;
            }
            byteBuf.erase(byteBuf.begin(), byteBuf.begin() + (long)blockBytes);
            continue;
        }
        aligned = true;
        byteBuf.erase(byteBuf.begin(), byteBuf.begin() + (long)blockBytes);
        // TEMPORARY: the payload of the first blocks, to look at the byte stream itself
        if (std::getenv("CMMB_DUMP2") && dumpedBlocks < 2) {
            dumpedBlocks++;
            FILE* f = std::fopen("/Volumes/data-ext/tmp/cmmb_payload.bin", dumpedBlocks == 1 ? "wb" : "ab");
            if (f) {
                // the whole matrix of the byte interleaver, the MI rows of 240 bytes: the
                // information region and the parity region of every row
                std::fwrite(rows.data(), 1, (size_t)blockBytes, f);
                std::fclose(f);
            }
        }
        // GY/T 220.2: the PHY payload is a multiplex frame stream (MFS), start code 0x00000001.
        // Prefer a CRC-valid MFS header; fall back to the legacy 0x47 / 188 grid so in-tree
        // loopback tests that still feed bare MPEG-TS keep working (or set CMMB_TS=1).
        tsBuf.insert(tsBuf.end(), block.begin(), block.end());
        const bool forceTs = std::getenv("CMMB_TS") && std::atoi(std::getenv("CMMB_TS")) != 0;
        while (!tsBuf.empty()) {
            size_t mfsAt = (size_t)-1;
            MfsHead head;
            size_t tsAt = (size_t)-1;
            if (!forceTs) {
                for (size_t p = 0; p + 9 < tsBuf.size(); p++) {
                    if (tsBuf[p] || tsBuf[p + 1] || tsBuf[p + 2] || tsBuf[p + 3] != 1) continue;
                    head = parseMfs(tsBuf.data() + p, tsBuf.size() - p);
                    if (!head.total) continue;
                    mfsAt = p;
                    break;
                }
            }
            if (forceTs || mfsAt == (size_t)-1) {
                const bool canConfirm = tsBuf.size() >= 2 * kTsPacket;
                if (!canConfirm) {
                    if (tsBuf.size() >= kTsPacket && tsBuf[0] == 0x47) tsAt = 0;
                } else {
                    for (size_t p = 0; p + kTsPacket < tsBuf.size(); p++) {
                        if (tsBuf[p] != 0x47) continue;
                        if (tsBuf[p + kTsPacket] != 0x47) continue;
                        tsAt = p;
                        break;
                    }
                }
            }
            if (mfsAt != (size_t)-1 && (tsAt == (size_t)-1 || mfsAt <= tsAt)) {
                const size_t frameBytes = (size_t)head.total + (size_t)std::max(0, head.payload);
                if (mfsAt + frameBytes > tsBuf.size()) {
                    if (mfsAt) tsBuf.erase(tsBuf.begin(), tsBuf.begin() + (long)mfsAt);
                    break;
                }
                packets.assign(tsBuf.begin() + (long)mfsAt,
                               tsBuf.begin() + (long)(mfsAt + frameBytes));
                {
                    std::lock_guard<std::mutex> lk(mu);
                    st.packets += 1;
                    st.bytes += (uint64_t)frameBytes;
                }
                if (std::getenv("CMMB_DUMP_MFS")) {
                    static int mfsDumped = 0;
                    if (mfsDumped < 8) {
                        FILE* f = std::fopen("/Volumes/data-ext/tmp/cmmb_mfs.bin",
                                             mfsDumped == 0 ? "wb" : "ab");
                        if (f) {
                            std::fwrite(packets.data(), 1, packets.size(), f);
                            std::fclose(f);
                        }
                        mfsDumped++;
                    }
                }
                // TEMPORARY: remux MFS → MPEG-TS for the player (CMMB_RAW_MFS=1 keeps the old blob).
                const bool rawMfs = std::getenv("CMMB_RAW_MFS") && std::atoi(std::getenv("CMMB_RAW_MFS")) != 0;
                if (rawMfs) {
                    cb(packets.data(), packets.size(), pendingSecs);
                } else {
                    if (!mfsToTsReady) {
                        if (const char* mf = std::getenv("CMMB_MF")) mfsToTs.setMfFilter(std::atoi(mf));
                        mfsToTs.setSink([this](const uint8_t* pkt) {
                            tsOut.insert(tsOut.end(), pkt, pkt + 188);
                        });
                        mfsToTsReady = true;
                    }
                    tsOut.clear();
                    mfsToTs.feedFrame(packets.data(), packets.size());
                    if (!tsOut.empty()) {
                        const size_t np = tsOut.size() / 188;
                        {
                            std::lock_guard<std::mutex> lk(mu);
                            st.packets += (uint64_t)np;   // also count remuxed TS packets
                            st.bytes += (uint64_t)tsOut.size();
                        }
                        cb(tsOut.data(), np, pendingSecs);
                    }
                }
                pendingSecs = 0;
                packets.clear();
                tsBuf.erase(tsBuf.begin(), tsBuf.begin() + (long)(mfsAt + frameBytes));
                continue;
            }
            if (tsAt != (size_t)-1) {
                packets.assign(tsBuf.begin() + (long)tsAt,
                               tsBuf.begin() + (long)(tsAt + kTsPacket));
                {
                    std::lock_guard<std::mutex> lk(mu);
                    st.packets += 1;
                    st.bytes += (uint64_t)kTsPacket;
                }
                cb(packets.data(), 1, pendingSecs);
                pendingSecs = 0;
                packets.clear();
                tsBuf.erase(tsBuf.begin(), tsBuf.begin() + (long)(tsAt + kTsPacket));
                continue;
            }
            if (tsBuf.size() > 512)
                tsBuf.erase(tsBuf.begin(), tsBuf.end() - 256);
            break;
        }
    }
}

// ---------------------------------------------------------------------------------------------------
// The slots, in order.
void ChainState::collect(const Chain::PacketCb& cb, bool wait) {
    for (;;) {
        Result r;
        {
            std::unique_lock<std::mutex> lk(mu);
            if (wait)
                doneCv.wait(lk, [this] {
                    return done.count(nextOut) || (queue.empty() && running == 0 && nextOut >= nextSeq);
                });
            auto it = done.find(nextOut);
            if (it == done.end()) return;
            r = std::move(it->second);
            done.erase(it);
            nextOut++;
            if (r.dropped) { st.codewordsDropped += (uint64_t)nCw; gSlotsDropped++; st.slotsDropped++; }
            else {
                st.codewordsOk += (uint64_t)r.ok;
                st.codewordsBad += (uint64_t)r.bad;
            }
            if (r.iterations) st.iterations = r.iterations;
        }
        pendingSecs += kSlotSeconds;
        std::lock_guard<std::mutex> lk(bufMu);
        if (r.sync) {
            // the byte interleaver starts a new block in this slot (5.5.1, bit 6)
            byteBuf.clear();
            aligned = true;
        }
        byteBuf.insert(byteBuf.end(), r.bytes.begin(), r.bytes.end());
        processBlocks(cb);
    }
}

// ---------------------------------------------------------------------------------------------------
// One slot of carriers in: the data carriers, the soft bits, the bit de-interleaver, the LDPC.
void ChainState::pushSlot(const cf32* carriers, size_t count) {
    const Geometry& g = geometry();
    const size_t slotCarriers = (size_t)g.symbols * (size_t)g.validCarriers;
    if (count < slotCarriers) return;

    // the pilots: the transmission indication information and the noise variance
    TxInfo info;
    slotTxInfo(carriers, info);
    // The gain of the channel from the scattered pilots: they carry 1 + 0j, so their mean is the
    // gain. The front end has already divided the data carriers by the channel, so they arrive with
    // the scale of the constellation of 5.4 (unit mean power) and must not be scaled again.
    const cf32 gain = slotGain(carriers);
    if (std::abs(gain) < 1e-12f) return;            // no signal at all
    // The noise of the equalised carriers is measured from the carriers themselves, further down:
    // the spread of the pilots would not do, because the pilots are not equalised and their spread
    // is the variation of the channel across the band, which is much larger than the noise.

    // the data carriers: the first 138240 of the 138330 carry symbols (5.5.3)
    symBuf.resize((size_t)g.payloadCarriers);
    int p = 0;
    for (int n = 0; n < g.symbols && p < g.payloadCarriers; n++) {
        const cf32* c = carriers + (size_t)n * (size_t)g.validCarriers;
        for (int i = 0; i < g.validCarriers && p < g.payloadCarriers; i++) {
            if (isContinuous[(size_t)i]) continue;
            if (isScatteredPilot(n, i)) continue;
            symBuf[(size_t)p++] = c[i];
        }
    }
    if (p < g.payloadCarriers) return;
    // TEMPORARY: the scattered pilots as the front end leaves them. 5.5.2: every scattered pilot
    // carries 1 + 0j, so the phase of these values is the phase error of the receiver, and their
    // magnitude is the gain. A flat 180 degrees here is a sign the constellation is turned.
    if (std::getenv("CMMB_DUMPP")) {
        static int done = 0;
        if (done < 1) {
            done++;
            FILE* f = std::fopen("/Volumes/data-ext/tmp/cmmb_pilots.txt", "w");
            if (f) {
                for (int n = 0; n < g.symbols; n++) {
                    const cf32* c = carriers + (size_t)n * (size_t)g.validCarriers;
                    for (int i = 0; i < g.validCarriers; i++) {
                        if (!isScatteredPilot(n, i)) continue;
                        std::fprintf(f, "%d %d %.6f %.6f\n", n, i, (double)c[i].real(), (double)c[i].imag());
                    }
                }
                std::fclose(f);
            }
        }
    }

    // The noise of the equalised carriers: the distance of every symbol to the nearest point of the
    // constellation is the error the receiver has, the noise of the channel and the error of the
    // channel estimate together. That is the scale the soft bits need.
    float noiseVar = 1e-6f;
    {
        const QamPoint* cp = constellation(cfg.mod);
        const int cn = constellationSize(cfg.mod);
        if (cp && cn > 0) {
            double acc = 0;
            for (size_t i = 0; i < symBuf.size(); i++) {
                double best = 1e30;
                for (int k = 0; k < cn; k++) {
                    const double dr = (double)symBuf[i].real() - cp[k].re;
                    const double di = (double)symBuf[i].imag() - cp[k].im;
                    const double d = dr * dr + di * di;
                    if (d < best) best = d;
                }
                acc += best;
            }
            noiseVar = (float)std::max(acc / (double)symBuf.size(), 1e-12);
        }
    }

    // the soft demapper (5.4): the first bit of a symbol is the least significant bit of its label
    llrBuf.resize((size_t)g.payloadCarriers * (size_t)bps);
    demodulate(cfg.mod, symBuf.data(), (size_t)g.payloadCarriers, noiseVar, llrBuf.data());
    // TEMPORARY: the hypothesis that the constellation is turned by 180 degrees, which turns both
    // bits of every symbol and leaves the constellation itself unchanged
    if (std::getenv("CMMB_INV")) {
        for (size_t i = 0; i < llrBuf.size(); i++) llrBuf[i] = -llrBuf[i];
    }
    // TEMPORARY: the hypotheses for the order of the bits, to be scanned on the real IQ.
    // 1: the two bits of every symbol swapped.
    {
        const char* hyp = std::getenv("CMMB_HYP");
        if (hyp && atoi(hyp) == 1) {
            for (size_t s = 0; s < (size_t)g.payloadCarriers; s++) {
                const size_t a = s * (size_t)bps, b = a + 1;
                const float t = llrBuf[a]; llrBuf[a] = llrBuf[b]; llrBuf[b] = t;
            }
        }
    }
    if (std::getenv("CMMB_DBG")) {
        double m = 0, sym = 0, err = 0;
        for (size_t i = 0; i < llrBuf.size(); i++) m += std::fabs((double)llrBuf[i]);
        for (size_t i = 0; i < symBuf.size(); i++) sym += std::abs(symBuf[i]);
        // the distance of every equalised symbol to the nearest point of the constellation: that is
        // the error the receiver really has, the noise and the error of the channel estimate together
        for (size_t i = 0; i < symBuf.size(); i++) {
            const cf32 v = symBuf[i];
            const double er = std::fabs(v.real()) - 0.70710678118654752;
            const double ei = std::fabs(v.imag()) - 0.70710678118654752;
            err += std::sqrt(er * er + ei * ei);
        }
        err /= (double)symBuf.size();
        // a dump of the equalised carriers, so the structure of the error can be looked at
        if (std::getenv("CMMB_DUMP")) {
            static int dumped = 0;
            if (dumped < 2) {
                dumped++;
                FILE* f = std::fopen("/tmp/eq_dump.txt", dumped == 1 ? "w" : "a");
                if (f) {
                    for (size_t i = 0; i < symBuf.size() && i < 40000; i++)
                        std::fprintf(f, "%zu %.6f %.6f\n", i, (double)symBuf[i].real(), (double)symBuf[i].imag());
                    std::fclose(f);
                }
            }
        }
        std::fprintf(stderr, "[dbg] chain: gain=%.4f noiseVar=%.6g mean|llr|=%.4g mean|sym|=%.4f err=%.4f (%dB)\n",
                     (double)std::abs(gain), (double)noiseVar, m / (double)llrBuf.size(),
                     sym / (double)symBuf.size(), err,
                     (int)(20.0 * std::log10(std::max(0.70710678118654752 / std::max(err, 1e-12), 1.0))));
    }

    // the bit de-interleaver (5.3): a 384 x 360 block, bps blocks per slot. The FEC module has the
    // same permutation for hard bits; the soft values are moved with the same index arithmetic so
    // that the LDPC decoder keeps the soft information.
    deintBuf.resize(llrBuf.size());
    {
        const size_t rowsN = (size_t)bitInterleaverRows();
        const size_t colsN = (size_t)bitInterleaverCols();
        const size_t blockBits = rowsN * colsN;
        for (int b = 0; b < bps; b++) {
            const float* in = &llrBuf[(size_t)b * blockBits];
            float* out = &deintBuf[(size_t)b * blockBits];
            for (size_t i = 0; i < blockBits; i++) {
                const size_t row = i / colsN, col = i % colsN;
                out[i] = in[col * rowsN + row];
            }
        }
    }

    Job job;
    // TEMPORARY: the hypotheses for the order of the bits, to be scanned on the real IQ.
    // 2: the two interleaver blocks of the slot swapped.
    // 3: the two halves of every codeword swapped (the parity and the information part).
    {
        const char* hyp = std::getenv("CMMB_HYP");
        const int h = hyp ? atoi(hyp) : 0;
        const size_t blockBits = (size_t)bitInterleaverRows() * (size_t)bitInterleaverCols();
        if (h == 2) {
            for (size_t i = 0; i < blockBits; i++) {
                const float t = deintBuf[i]; deintBuf[i] = deintBuf[blockBits + i]; deintBuf[blockBits + i] = t;
            }
        } else if (h == 3) {
            const size_t half = (size_t)kLdpcLength / 2;
            for (int c = 0; c < nCw; c++)
                for (size_t i = 0; i < half; i++) {
                    const size_t a = (size_t)c * kLdpcLength + i, b = a + half;
                    const float t = deintBuf[a]; deintBuf[a] = deintBuf[b]; deintBuf[b] = t;
                }
        }
    }
    gSlotSeq++;
    job.sync = info.byteInterleaverSync;
    job.llr = deintBuf;
    // TEMPORARY: the de-interleaved soft bits and the decoded codewords of the first slot, so the
    // place of the bits of a codeword in the soft bit stream can be looked at
    if (std::getenv("CMMB_DUMP2")) {
        static int dumped = 0;
        if (dumped < 1) {
            dumped++;
            FILE* f = std::fopen("/Volumes/data-ext/tmp/cmmb_slot.bin", "wb");
            if (f) {
                std::fwrite(deintBuf.data(), sizeof(float), deintBuf.size(), f);
                std::fclose(f);
            }
        }
    }
    submit(std::move(job));
}

} // namespace dect2::cmmb

namespace dect2::cmmb {

// The chain.
Chain::Chain(const TxConfig& cfg, int workers) : state_(std::make_shared<ChainState>()) {
    state_->start(cfg, workers);
}

Chain::~Chain() {
    if (state_) state_->shutdown();
}

void Chain::pushSlot(const cf32* carriers, size_t count) { state_->pushSlot(carriers, count); }

void Chain::poll(const PacketCb& cb) { state_->collect(cb, false); }

void Chain::flush(const PacketCb& cb) { state_->collect(cb, true); }

void Chain::setBlocking(bool on) { state_->blocking = on; }

void Chain::pauseWorkerForTest(bool on) {
    {
        std::lock_guard<std::mutex> lk(state_->mu);
        state_->paused = on;
    }
    state_->cv.notify_all();
}

Chain::Stats Chain::stats() const {
    std::lock_guard<std::mutex> lk(state_->mu);
    return state_->st;
}

} // namespace dect2::cmmb

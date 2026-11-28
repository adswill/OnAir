// CMMB transmitter model (see cmmb_tx.h).
//
// GY/T 220.1-2006: transport stream packets -> RS and byte interleaving (5.1) -> LDPC (5.2) ->
// bit interleaving (5.3) -> constellation mapping (5.4) -> the carriers of the slot with the pilots
// (5.5) -> the scrambler (5.6) -> the OFDM modulation (5.7) -> the beacon and the 53 symbols of the
// slot (4.3).
//
// The numbers: one slot is 25 ms at 10 MHz, so 250000 samples; it holds the beacon (4.3.2) and 53
// OFDM symbols (4.3.3). 4504 + 53 * 4632 = 250000, so the slot closes exactly.
#include "dect2/cmmb/cmmb_tx.h"
#include "dect2/cmmb/cmmb_fec.h"
#include "dect2/cmmb/cmmb_ofdm.h"
#include "dect2/common/mathconst.h"
#include <cmath>
#include <cstring>
#include <utility>

namespace dect2::cmmb {

namespace {

// The guard interval of 4.3.4: 2.4 us, 24 samples at 10 MHz.
constexpr int kGi = 24;

// ---------------------------------------------------------------------------------------------------
// The beacon transforms (4.3.2)
//
// The Fft of the frozen header only does the 4096 point transform of the OFDM symbols. The
// transmitter identification signal (256 carriers, 39.0625 kHz apart) and the sync signal (2048
// carriers, 4.8828125 kHz apart) have their own transforms, so they are done here: a radix-2 inverse
// transform, scaled by 1/N as (1) and (5) ask.
void inverseTransform(std::vector<cf32>& a) {
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; i++) {           // the bit reversal
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1) {        // the butterflies, with the e^{+j} exponent
        const double ang = 2.0 * dect2::math::kPi / (double)len;
        const cf32 wlen((float)std::cos(ang), (float)std::sin(ang));
        for (size_t i = 0; i < n; i += len) {
            cf32 w(1.0f, 0.0f);
            for (size_t k = 0; k < len / 2; k++) {
                const cf32 u = a[i + k];
                const cf32 v = a[i + k + len / 2] * w;
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
                w *= wlen;
            }
        }
    }
    const float s = 1.0f / (float)n;
    for (auto& v : a) v *= s;
}

// The window of (9): the rising cosine over the first guard interval, flat in the middle and the
// falling cosine over the last one. `len` is the length of the windowed segment.
float windowAt(int t, int len) {
    if (t <= kGi) return (float)(0.5 * (1.0 - std::cos(dect2::math::kPi * (double)t / kGi)));
    if (t >= len - kGi) return (float)(0.5 * (1.0 - std::cos(dect2::math::kPi * (double)(len - t) / kGi)));
    return 1.0f;
}

// The transform of 5.7. The tables of the Fft are built once, so it is shared; a thread local one
// keeps two transmitters in two threads apart.
Fft& sharedFft() {
    thread_local Fft f;
    return f;
}

// The LDPC code of 5.2. The parity part of H is inverted once, when the code is built.
const LdpcCode& ldpcFor(LdpcRate r) {
    static const LdpcCode half(LdpcRate::Half);
    static const LdpcCode three(LdpcRate::ThreeQuarters);
    return r == LdpcRate::Half ? half : three;
}

// ---------------------------------------------------------------------------------------------------
// 4.3.4: one segment, windowed, added into the slot
//
// The segment is the leading guard interval (a copy of the body just before the cyclic prefix) ++
// the cyclic prefix ++ the body ++ the trailing guard interval (a copy of the head of the body).
// Consecutive segments overlap by the guard interval and their tails are added.
void addSegment(std::vector<cf32>& slot, int start, const std::vector<cf32>& body, int t0, int t1, int len) {
    const int lead = t0 - t1 - kGi;      // the first sample of the leading guard interval
    for (int t = 0; t < len; t++) {
        const cf32* v;
        if (t < kGi) v = &body[(size_t)(lead + t)];
        else if (t < kGi + t1) v = &body[(size_t)(t0 - t1 + t - kGi)];
        else if (t < kGi + t1 + t0) v = &body[(size_t)(t - kGi - t1)];
        else v = &body[(size_t)(t - kGi - t1 - t0)];
        slot[(size_t)(start + t)] += windowAt(t, len) * (*v);
    }
}

} // namespace

// ---------------------------------------------------------------------------------------------------
// The state of one transmitter: the interleavers, the LDPC code, the payload buffer and the carriers
// of the slot.
struct FrameTxState {
    void init(const TxConfig& c);

    // 5.1: the payload bytes of the upper layer that the byte interleaver has not taken yet
    std::vector<uint8_t> payload;
    size_t payloadPos = 0;
    // the interleaved bytes of the byte interleaver block (MI x 240) and the half of it that the next
    // slot takes: the block spans two slots and its B0,0 byte starts a slot
    std::vector<uint8_t> block, rsBlock;
    int blockHalf = 0;
    // 5.5: the carriers of the last slot, before the scrambler
    std::vector<cf32> carriers;
    // the slot being built
    std::vector<cf32> slot;
    // the samples of the last symbol that reach into the next slot (4.3.4)
    cf32 tail[kGi] = {};
    int slotIndex = 0;              // the slots generated so far
    // the beacon (4.3.2)
    std::vector<cf32> txidBody, syncBody;
    // 5.5.1: the pilot tables
    std::vector<char> isContinuous;     // 3076 flags
    std::vector<int> txInfoBit;         // the bit of the indication information at a pilot position
    std::vector<char> isPilotEven;      // the scattered pilots of an even symbol
    std::vector<char> isPilotOdd;       // the scattered pilots of an odd symbol
    std::vector<int> binOf;             // 5.7: the bin of every valid carrier
    // the working buffers
    std::vector<uint8_t> info, coded, il;
    std::vector<cf32> symbols, bins, body;
};

void FrameTxState::init(const TxConfig& c) {
    const Geometry& g = geometry();
    // the transmitter identification signal: the 256 point inverse transform of X_ID, (3)
    const std::vector<uint8_t>& txid = txIdSequence(c.txIdIndex);
    txidBody.assign((size_t)g.txidBody, cf32(0, 0));
    for (int i = 0; i < g.txidBody; i++) {
        float v = 0.0f;
        if (i >= 1 && i <= 95) v = 1.0f - 2.0f * (float)txid[(size_t)(i - 1)];
        else if (i >= 160 && i <= 255) v = 1.0f - 2.0f * (float)txid[(size_t)(i - 65)];
        txidBody[(size_t)i] = cf32(v, 0.0f);
    }
    inverseTransform(txidBody);
    // the sync signal: the 2048 point inverse transform of X_b, (7), twice back to back
    const std::vector<int8_t>& chips = syncSequence();
    std::vector<cf32> xb((size_t)g.syncIdft, cf32(0, 0));
    for (int i = 0; i < g.syncIdft; i++) xb[(size_t)i] = cf32((float)chips[(size_t)i], 0.0f);
    inverseTransform(xb);
    syncBody.assign((size_t)g.syncBody, cf32(0, 0));
    for (int i = 0; i < g.syncIdft; i++) {
        syncBody[(size_t)i] = xb[(size_t)i];
        syncBody[(size_t)(i + g.syncIdft)] = xb[(size_t)i];
    }
    // 5.5: the pilot tables
    isContinuous.assign((size_t)g.validCarriers, 0);
    txInfoBit.assign((size_t)g.validCarriers, -1);
    for (int p : continuousPilotPositions()) isContinuous[(size_t)p] = 1;
    const std::vector<int>& infoPos = txInfoPilotPositions();
    for (int b = 0; b < 16; b++)
        for (int k = 0; k < 4; k++) txInfoBit[(size_t)infoPos[(size_t)(b * 4 + k)]] = b;
    isPilotEven.assign((size_t)g.validCarriers, 0);
    isPilotOdd.assign((size_t)g.validCarriers, 0);
    for (int i = 0; i < g.validCarriers; i++) {
        isPilotEven[(size_t)i] = isScatteredPilot(0, i) ? 1 : 0;
        isPilotOdd[(size_t)i] = isScatteredPilot(1, i) ? 1 : 0;
    }
    binOf.assign((size_t)g.validCarriers, 0);
    for (int i = 0; i < g.validCarriers; i++) binOf[(size_t)i] = carrierBin(i);
}

namespace {

// ---------------------------------------------------------------------------------------------------
// 5.1: the byte interleaver block
//
// The block is MI x 240 bytes and spans two slots. The upper layer fills the information region
// column by column (column k from the top row to the bottom row), every row is one RS(240,K)
// codeword whose parity fills the rest of the row, and the block leaves column by column.
void buildBlock(FrameTxState& st, const TxConfig& cfg, FrameTx::TsSource& ts, int mi, int krs) {
    const size_t need = (size_t)mi * (size_t)krs;
    while (st.payload.size() - st.payloadPos < need) {
        uint8_t pkt[188];
        if (ts) ts(pkt);
        else std::memset(pkt, 0, sizeof(pkt));
        st.payload.insert(st.payload.end(), pkt, pkt + 188);
    }
    st.rsBlock.assign((size_t)mi * 240, 0);
    for (int r = 0; r < mi; r++) {
        uint8_t info[240];
        for (int j = 0; j < krs; j++)
            info[j] = st.payload[st.payloadPos + (size_t)j * (size_t)mi + (size_t)r];
        rsEncode(cfg.rs, info, &st.rsBlock[(size_t)r * 240]);
    }
    st.payloadPos += need;
    if (st.payloadPos > (1u << 16)) {                 // the buffer of the upper layer
        st.payload.erase(st.payload.begin(), st.payload.begin() + (long)st.payloadPos);
        st.payloadPos = 0;
    }
    st.block.assign((size_t)mi * 240, 0);
    byteInterleave(mi, st.rsBlock.data(), st.rsBlock.size(), st.block.data());
}

} // namespace

// ---------------------------------------------------------------------------------------------------
// The transmitter

FrameTx::FrameTx(const TxConfig& cfg, TsSource ts)
    : cfg_(cfg), ts_(std::move(ts)), state_(std::make_shared<FrameTxState>()) {
    state_->init(cfg_);
}

void FrameTx::nextSlot(cf32* out) {
    FrameTxState& st = *state_;
    const Geometry& g = geometry();
    const int bps = bitsPerSymbol(cfg_.mod);
    const int mi = byteInterleaverRows((int)cfg_.mod, (int)cfg_.rate);
    const int krs = rsInfoBytes(cfg_.rs);
    const int nvalid = g.validCarriers;
    const int slotBytes = mi * 120;              // half of the byte interleaver block

    // --- 5.1: the bytes of this slot out of the byte interleaver
    if (st.blockHalf == 0) buildBlock(st, cfg_, ts_, mi, krs);
    const uint8_t* bytes = st.block.data() + (size_t)st.blockHalf * (size_t)slotBytes;
    st.blockHalf ^= 1;

    // --- 5.2: the LDPC codewords of the slot (15 * bps of them)
    // The bits are packed, the least significant bit of a byte first: the bit i of the stream is the
    // bit i & 7 of the byte i / 8.
    const int kldpc = ldpcInfoBits(cfg_.rate);
    const int nCw = 15 * bps;
    st.info.assign((size_t)((nCw * kldpc + 7) / 8), 0);
    st.coded.assign((size_t)((nCw * kLdpcLength + 7) / 8), 0);
    for (int i = 0; i < nCw * kldpc; i++)
        if ((bytes[i >> 3] >> (i & 7)) & 1) st.info[(size_t)(i >> 3)] |= (uint8_t)(1u << (i & 7));
    for (int c = 0; c < nCw; c++)
        ldpcFor(cfg_.rate).encode(&st.info[(size_t)((c * kldpc) >> 3)], &st.coded[(size_t)((c * kLdpcLength) >> 3)]);

    // --- 5.3: the bit interleaver, bps blocks of 384 x 360 bits
    const size_t blockBytes = (size_t)g.payloadCarriers / 8;
    st.il.assign((size_t)g.payloadCarriers * (size_t)bps / 8, 0);
    for (int b = 0; b < bps; b++)
        bitInterleave(&st.coded[(size_t)b * blockBytes], (size_t)g.payloadCarriers, &st.il[(size_t)b * blockBytes]);

    // --- 5.4: the constellation of the symbols
    const QamPoint* pts = constellation(cfg_.mod);
    st.symbols.resize((size_t)g.payloadCarriers);
    for (int s = 0; s < g.payloadCarriers; s++) {
        uint8_t b[4] = {0, 0, 0, 0};
        for (int k = 0; k < bps; k++) {
            const size_t j = (size_t)s * bps + k;
            b[k] = (uint8_t)((st.il[j >> 3] >> (j & 7)) & 1);
        }
        const QamPoint& q = pts[labelFromBits(cfg_.mod, b)];
        st.symbols[(size_t)s] = cf32(q.re, q.im);
    }

    // --- 5.5.1: the transmission indication information (Table 7)
    TxInfo txInfo;
    txInfo.slotNumber = (cfg_.slotNumber + st.slotIndex) % g.frameSlots;
    txInfo.byteInterleaverSync = (st.slotIndex % 2) == 0;   // the block spans two slots
    txInfo.configChange = false;
    bool bits[16];
    for (int i = 0; i < 6; i++) bits[i] = ((txInfo.slotNumber >> (5 - i)) & 1) != 0;
    bits[6] = txInfo.byteInterleaverSync;
    bits[7] = txInfo.configChange;
    for (int i = 8; i < 16; i++) bits[i] = false;

    // --- 5.5: the carriers of the slot, before the scrambler
    st.carriers.assign((size_t)g.symbols * (size_t)nvalid, cf32(0, 0));
    for (int n = 0; n < g.symbols; n++) {
        const char* isPilot = (n % 2) == 0 ? st.isPilotEven.data() : st.isPilotOdd.data();
        int data = 0;
        const size_t base = (size_t)n * (size_t)nvalid;
        for (int i = 0; i < nvalid; i++) {
            cf32 v(0.0f, 0.0f);
            if (isPilot[i]) v = cf32(1.0f, 0.0f);                        // 5.5.2: the scattered pilots
            else if (st.isContinuous[(size_t)i]) {                       // 5.5.1: the continuous pilots
                const int b = st.txInfoBit[(size_t)i];
                const QamPoint& q = constellation(Modulation::Bpsk)[b >= 0 && bits[b] ? 1 : 0];
                v = cf32(q.re, q.im);
            } else {
                const int p = n * g.dataCarriers + data;                // the data carriers of the slot
                data++;
                if (p < g.payloadCarriers) v = st.symbols[(size_t)p];    // the last 90 carry 0 + 0j
            }
            st.carriers[base + (size_t)i] = v;
        }
    }

    // --- 4.3.4: the slot, the beacon and the 53 symbols
    st.slot.assign((size_t)g.slotSamples + kGi + 8, cf32(0, 0));
    for (int i = 0; i < kGi; i++) st.slot[(size_t)i] += st.tail[i];      // the tail of the last symbol
    addSegment(st.slot, 0, st.txidBody, g.txidBody, g.txidCp, g.txidWindow);
    // the sync signal starts where the TxID's trailing guard interval ends (384)
    addSegment(st.slot, g.txidWindow - g.txidGi, st.syncBody, g.syncBody, 0, g.syncWindow);

    // --- 5.6 and 5.7: the scrambler and the OFDM modulation
    const std::vector<cf32>& pn = scramblerSequence(cfg_.scramblerOption);
    st.bins.assign((size_t)g.fft, cf32(0, 0));
    st.body.assign((size_t)g.fft, cf32(0, 0));
    for (int n = 0; n < g.symbols; n++) {
        std::fill(st.bins.begin(), st.bins.end(), cf32(0, 0));
        const size_t base = (size_t)n * (size_t)nvalid;
        for (int i = 0; i < nvalid; i++)
            st.bins[(size_t)st.binOf[(size_t)i]] = st.carriers[base + (size_t)i] * pn[base + (size_t)i];
        sharedFft().inverse(st.bins.data(), st.body.data());
        addSegment(st.slot, g.firstSymbol + g.ofdmStep * n, st.body, g.ofdmBody, g.ofdmCp, g.ofdmWindow);
    }

    // the samples of the last symbol that reach into the next slot
    for (int i = 0; i < kGi; i++) st.tail[i] = st.slot[(size_t)(g.slotSamples + i)];
    std::memcpy(out, st.slot.data(), sizeof(cf32) * (size_t)g.slotSamples);
    st.slotIndex++;
}

const std::vector<cf32>& FrameTx::lastCarriers() const {
    return state_->carriers;
}

} // namespace dect2::cmmb

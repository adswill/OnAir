// CMMB transmitter model: the frame geometry (4.3), the pilots (5.5), the scrambler (5.6), the
// constellations (5.4) and the interleavers (5.1, 5.3).
#include "dect2/cmmb/cmmb_tx.h"
#include "dect2/cmmb/cmmb_fec.h"
#include "dect2/cmmb/cmmb_ofdm.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <vector>

using namespace dect2;
using namespace dect2::cmmb;

static int failures = 0;
#define CHECK(c, ...) do { if (!(c)) { failures++; printf("FAIL line %d: %s  ", __LINE__, #c); printf(__VA_ARGS__); printf("\n"); } } while (0)

namespace {

bool near(float a, float b, float eps = 1e-5f) { return std::fabs(a - b) <= eps; }
bool nearC(cf32 a, cf32 b, float eps = 1e-5f) { return near(a.real(), b.real(), eps) && near(a.imag(), b.imag(), eps); }

// A transport stream source that counts the packets and fills them with a known pattern.
struct Counter {
    int packets = 0;
    std::function<void(uint8_t*)> src() {
        return [this](uint8_t* p) {
            for (int i = 0; i < 188; i++) p[i] = (uint8_t)((packets * 188 + i) & 0xFF);
            packets++;
        };
    }
};

} // namespace

int main() {
    const Geometry& g = geometry();

    // ---- the frame of 4.3: the slot is 25 ms at 10 MHz and closes exactly
    CHECK(g.slotSamples == 250000, "the slot is %d samples", g.slotSamples);
    CHECK(g.frameSlots == 40, "%d slots per frame", g.frameSlots);
    CHECK(g.firstSymbol + g.symbols * g.ofdmStep == g.slotSamples, "the slot does not close: %d + %d * %d = %d",
          g.firstSymbol, g.symbols, g.ofdmStep, g.firstSymbol + g.symbols * g.ofdmStep);
    CHECK(g.firstSymbol == 4504 && g.ofdmStep == 4632 && g.symbols == 53, "the symbol layout");
    // the windows: guard interval + cyclic prefix + body + guard interval
    CHECK(g.txidWindow == g.txidGi + g.txidCp + g.txidBody + g.txidGi, "the TxID window is %d", g.txidWindow);
    CHECK(g.syncWindow == g.syncGi + g.syncBody + g.syncGi, "the sync window is %d", g.syncWindow);
    CHECK(g.ofdmWindow == g.ofdmGi + g.ofdmCp + g.ofdmBody + g.ofdmGi, "the OFDM window is %d", g.ofdmWindow);
    CHECK(g.txidWindow == 408 && g.syncWindow == 4144 && g.ofdmWindow == 4656, "the windows of 4.3.4");
    // the carriers (5.5)
    CHECK(g.validCarriers == 3076, "%d valid carriers", g.validCarriers);
    CHECK(g.continuousPilots == 82 && g.scatteredPilots == 384, "the pilots");
    CHECK(g.dataCarriers == 2610 && g.dataPerSlot == 138330 && g.payloadCarriers == 138240, "the data carriers");
    CHECK(g.dataCarriers * g.symbols == g.dataPerSlot, "the data carriers of a slot");
    CHECK(g.dataPerSlot - g.payloadCarriers == 90, "the carriers that carry nothing");

    // ---- the counts of the payload of a slot (the table of docs/cmmb-chain.md section 3)
    for (int m = 0; m < 3; m++) {
        for (int r = 0; r < 2; r++) {
            const Modulation mod = (Modulation)m;
            const LdpcRate rate = (LdpcRate)r;
            const int bps = bitsPerSymbol(mod);
            const int mi = byteInterleaverRows(m, r);
            const int kldpc = ldpcInfoBits(rate);
            const int codedBits = 15 * bps * kLdpcLength;
            CHECK(codedBits == g.payloadCarriers * bps, "%d %d: %d coded bits", m, r, codedBits);
            // the bytes of the slot: MI * 120, and they are the RS coded bytes of the slot
            CHECK(mi * 120 == 15 * bps * kldpc / 8, "%d %d: %d bytes per slot", m, r, mi * 120);
            // the byte interleaver block spans two slots
            CHECK(mi * 240 == 2 * mi * 120, "%d %d: the block", m, r);
        }
    }

    // ---- the transmitter
    Counter cnt;
    TxConfig cfg;
    cfg.mod = Modulation::Qpsk;
    cfg.rate = LdpcRate::Half;
    cfg.rs = RsCode::R224;
    cfg.slotNumber = 7;
    FrameTx tx(cfg, cnt.src());
    std::vector<cf32> slot((size_t)g.slotSamples);
    tx.nextSlot(slot.data());

    // ---- the beacon: the cyclic prefix of the TxID is a copy of the last 104 samples of its body
    // (4.3.4), so the samples 24..128 are the samples 280..384
    int bad = 0;
    for (int k = 0; k < g.txidCp; k++)
        if (!nearC(slot[(size_t)(g.txidGi + k)], slot[(size_t)(g.txidGi + g.txidBody + k)], 0.f)) bad++;
    CHECK(bad == 0, "%d of the %d samples of the TxID cyclic prefix are wrong", bad, g.txidCp);
    // the window of (9) starts at zero: the leading guard interval of the TxID is a rising cosine
    CHECK(nearC(slot[0], cf32(0, 0), 0.f), "the first sample of the slot is %g", slot[0].real());
    CHECK(std::fabs(slot[1].real()) > 0.f || std::fabs(slot[1].imag()) > 0.f, "the slot is empty");

    // ---- the sync signal: the two copies are back to back (4.3.2.2)
    const int syncBody = g.syncGi + g.txidWindow - g.txidGi;      // 408: the body of the sync signal
    bad = 0;
    for (int k = 0; k < g.syncIdft; k++)
        if (!nearC(slot[(size_t)(syncBody + k)], slot[(size_t)(syncBody + g.syncIdft + k)], 0.f)) bad++;
    CHECK(bad == 0, "%d of the %d samples of the second sync signal are wrong", bad, g.syncIdft);

    // ---- the OFDM symbols: the cyclic prefix is a copy of the last 512 samples of the body
    bad = 0;
    for (int n = 0; n < g.symbols; n++) {
        const int start = g.firstSymbol + g.ofdmStep * n;
        for (int k = 0; k < g.ofdmCp; k++)
            if (!nearC(slot[(size_t)(start + g.ofdmGi + k)],
                       slot[(size_t)(start + g.ofdmGi + g.ofdmBody + k)], 0.f)) bad++;
    }
    CHECK(bad == 0, "%d of the cyclic prefix samples of the symbols are wrong", bad);

    // ---- the carriers of the slot
    const std::vector<cf32>& carriers = tx.lastCarriers();
    CHECK(carriers.size() == (size_t)(g.symbols * g.validCarriers), "%zu carriers", carriers.size());
    const std::vector<cf32> firstCarriers = carriers;   // the carriers of the first slot

    // the scrambler (5.6) and the OFDM modulation (5.7): the body of a symbol is the inverse
    // transform of the scrambled carriers
    {
        Fft fft;
        std::vector<cf32> body((size_t)g.fft), bins((size_t)g.fft), imp((size_t)g.fft, cf32(0, 0)), fwd((size_t)g.fft);
        imp[0] = cf32(1, 0);
        fft.forward(imp.data(), fwd.data());
        const float scale = std::abs(fwd[0]);            // the scale of the forward transform
        CHECK(scale > 0.f, "the forward transform is empty");
        const std::vector<cf32>& pn = scramblerSequence(cfg.scramblerOption);
        double err = 0, errConj = 0, virt = 0, mag = 0;
        for (int n = 0; n < g.symbols; n += 7) {
            const int start = g.firstSymbol + g.ofdmStep * n + g.ofdmGi + g.ofdmCp;
            std::memcpy(body.data(), &slot[(size_t)start], sizeof(cf32) * (size_t)g.ofdmBody);
            fft.forward(body.data(), fwd.data());
            for (int i = 0; i < g.validCarriers; i++) {
                const cf32 want = carriers[(size_t)n * g.validCarriers + i] * pn[(size_t)n * g.validCarriers + i];
                const cf32 got = fwd[(size_t)carrierBin(i)] / scale;
                err += std::norm(got - want);
                errConj += std::norm(std::conj(got) - want);
                mag += std::norm(want);
            }
            for (int b = 0; b < g.fft; b++)
                if (validIndexOfBin(b) < 0) virt += std::norm(fwd[(size_t)b] / scale);
        }
        CHECK(err / mag < 1e-6, "the scrambler: the relative error is %g", err / mag);
        CHECK(errConj > err * 100, "the sign of the transform is wrong");
        CHECK(virt / mag < 1e-6, "the virtual carriers are not empty: %g", virt / mag);
    }

    // ---- the pilots (5.5)
    const std::vector<int>& contPos = continuousPilotPositions();
    const std::vector<int>& infoPos = txInfoPilotPositions();
    CHECK(contPos.size() == 82, "%zu continuous pilots", contPos.size());
    CHECK(infoPos.size() == 64, "%zu information pilots", infoPos.size());
    std::vector<char> isCont((size_t)g.validCarriers, 0);
    for (int p : contPos) isCont[(size_t)p] = 1;
    const QamPoint* bpsk = constellation(Modulation::Bpsk);
    const QamPoint* pts = constellation(cfg.mod);
    int nCont = 0, nScat = 0, nData = 0, badPoint = 0, badPilot = 0;
    int nContEven = 0, nScatEven = 0, nContOdd = 0, nScatOdd = 0;
    for (int n = 0; n < g.symbols; n++) {
        int data = 0;
        for (int i = 0; i < g.validCarriers; i++) {
            const cf32 v = carriers[(size_t)n * g.validCarriers + i];
            if (isScatteredPilot(n, i)) {
                nScat++;
                if (n % 2 == 0) nScatEven++; else nScatOdd++;
                if (!nearC(v, cf32(1, 0))) badPilot++;
            } else if (isCont[(size_t)i]) {
                nCont++;
                if (n % 2 == 0) nContEven++; else nContOdd++;
                if (!nearC(v, cf32(bpsk[0].re, bpsk[0].im)) && !nearC(v, cf32(bpsk[1].re, bpsk[1].im))) badPilot++;
            } else {
                nData++;
                const int p = n * g.dataCarriers + data;   // the data carrier of the slot
                data++;
                if (p >= g.payloadCarriers) continue;       // the last 90 carry 0 + 0j (5.5.3)
                bool ok = false;
                for (int k = 0; k < constellationSize(cfg.mod); k++)
                    if (nearC(v, cf32(pts[k].re, pts[k].im))) { ok = true; break; }
                if (!ok) badPoint++;
            }
        }
    }
    CHECK(nCont + nScat == 466 * g.symbols, "%d pilot carriers in the slot", nCont + nScat);
    CHECK(nData == 2610 * g.symbols, "%d data carriers in the slot", nData);
    CHECK(badPilot == 0, "%d pilots carry the wrong value", badPilot);
    CHECK(badPoint == 0, "%d data carriers are not a point of the constellation", badPoint);
    // 5.5.2: rule (13) gives 384 scattered pilots per symbol and Table 5 gives 82 continuous ones.
    // The bounds of rule (13) matter: the carriers 1537, 1538 and 3075 are continuous pilots (Table 5),
    // so a loose bound would count them twice and the symbol would have 386 scattered pilots.
    const int evenSyms = (g.symbols + 1) / 2, oddSyms = g.symbols / 2;
    const int contOdd = nContOdd / oddSyms, scatOdd = nScatOdd / oddSyms;
    const int contEven = nContEven / evenSyms, scatEven = nScatEven / evenSyms;
    CHECK(contOdd == 82 && scatOdd == 384, "an odd symbol: %d continuous and %d scattered pilots", contOdd, scatOdd);
    CHECK(contEven == 82 && scatEven == 384, "an even symbol: %d continuous and %d scattered pilots", contEven, scatEven);
    printf("  the pilots per symbol: %d continuous and %d scattered in an even symbol, %d and %d in an odd one"
           " (rule 13: 82 + 384)\n", contEven, scatEven, contOdd, scatOdd);

    // the last 90 data carriers of the slot carry 0 + 0j (5.5.3)
    bad = 0;
    {
        for (int n = 0; n < g.symbols; n++) {
            int data = 0;
            for (int i = 0; i < g.validCarriers; i++) {
                if (isScatteredPilot(n, i) || isCont[(size_t)i]) continue;
                const int p = n * g.dataCarriers + data;
                data++;
                if (p >= g.payloadCarriers && !nearC(carriers[(size_t)n * g.validCarriers + i], cf32(0, 0))) bad++;
            }
        }
    }
    CHECK(bad == 0, "%d of the 90 empty carriers are not zero", bad);

    // ---- the transmission indication information (Table 6 and Table 7)
    auto readInfo = [&](int n) {
        bool bits[16];
        for (int b = 0; b < 16; b++) {
            const cf32 v = carriers[(size_t)n * g.validCarriers + infoPos[(size_t)(b * 4)]];
            bits[b] = nearC(v, cf32(bpsk[1].re, bpsk[1].im));
        }
        return decodeTxInfo(bits);
    };
    // the four positions of a bit carry the same bit
    bad = 0;
    for (int b = 0; b < 16; b++)
        for (int k = 1; k < 4; k++)
            if (!nearC(carriers[infoPos[(size_t)(b * 4 + k)]], carriers[infoPos[(size_t)(b * 4)]])) bad++;
    CHECK(bad == 0, "%d of the information pilots differ", bad);
    // the same information in every symbol of the slot
    bad = 0;
    for (int n = 1; n < g.symbols; n++) {
        for (int b = 0; b < 16; b++)
            if (!nearC(carriers[(size_t)n * g.validCarriers + infoPos[(size_t)(b * 4)]],
                       carriers[infoPos[(size_t)(b * 4)]])) bad++;
    }
    CHECK(bad == 0, "%d of the information pilots change inside the slot", bad);
    {
        const TxInfo info = readInfo(0);
        CHECK(info.slotNumber == cfg.slotNumber, "the slot number is %d", info.slotNumber);
        CHECK(info.byteInterleaverSync, "the byte interleaver flag is not set in the first slot of the block");
        CHECK(!info.configChange, "the configuration change flag is set");
    }
    // the payload of the block: MI * K bytes, so the packets of the first slot
    {
        const int mi = byteInterleaverRows((int)cfg.mod, (int)cfg.rate);
        const int need = mi * rsInfoBytes(cfg.rs);
        const int packets = (need + 187) / 188;
        CHECK(cnt.packets == packets, "%d packets for %d payload bytes", cnt.packets, need);
    }

    // ---- the second slot of the byte interleaver block: no packets and the flag is off
    tx.nextSlot(slot.data());
    {
        // the trailing guard interval of the last symbol reaches into the next slot (4.3.4), so the
        // first samples of the second slot are not empty any more
        bool empty = true;
        for (int i = 0; i < 24; i++) if (!nearC(slot[(size_t)i], cf32(0, 0), 0.f)) empty = false;
        CHECK(!empty, "the tail of the last symbol did not reach into the next slot");
        const TxInfo info = readInfo(0);
        CHECK(info.slotNumber == (cfg.slotNumber + 1) % g.frameSlots, "the slot number is %d", info.slotNumber);
        CHECK(!info.byteInterleaverSync, "the byte interleaver flag is set in the second slot of the block");
    }
    {
        const int mi = byteInterleaverRows((int)cfg.mod, (int)cfg.rate);
        const int need = mi * rsInfoBytes(cfg.rs);
        CHECK(cnt.packets == (need + 187) / 188, "%d packets after two slots", cnt.packets);
    }

    // ---- the byte interleaver (5.1): the block is read column by column
    {
        const int mi = byteInterleaverRows((int)Modulation::Qpsk, (int)LdpcRate::Half);
        CHECK(mi == 144, "MI of QPSK and rate 1/2 is %d", mi);
        const size_t n = (size_t)mi * 240;
        std::vector<uint8_t> in(n), out(n), back(n);
        for (size_t i = 0; i < n; i++) in[i] = (uint8_t)(i * 7 + 3);
        byteInterleave(mi, in.data(), n, out.data());
        int bad = 0;
        for (int k = 0; k < 240; k++)
            for (int r = 0; r < mi; r++)
                if (out[(size_t)k * mi + r] != in[(size_t)r * 240 + k]) bad++;
        CHECK(bad == 0, "%d bytes of the interleaved block are in the wrong place", bad);
        byteDeinterleave(mi, out.data(), n, back.data());
        CHECK(std::memcmp(back.data(), in.data(), n) == 0, "the byte interleaver does not round trip");
    }

    // ---- the bit interleaver (5.3): the block is written row by row and read column by column
    // The bits are packed, the least significant bit of a byte first
    {
        const int rows = bitInterleaverRows(), cols = bitInterleaverCols();
        CHECK(rows == 384 && cols == 360, "the bit interleaver is %d x %d", rows, cols);
        const size_t n = (size_t)rows * cols;
        std::vector<uint8_t> in(n / 8, 0), out(n / 8, 0), back(n / 8, 0);
        for (size_t i = 0; i < n; i++) if (i % 251 == 3) in[i >> 3] |= (uint8_t)(1u << (i & 7));
        bitInterleave(in.data(), n, out.data());
        int bad = 0;
        for (size_t j = 0; j < n; j++) {
            const size_t i = (j % rows) * cols + j / rows;
            if (((out[j >> 3] >> (j & 7)) & 1) != ((in[i >> 3] >> (i & 7)) & 1)) bad++;
        }
        CHECK(bad == 0, "%d bits of the interleaved block are in the wrong place", bad);
        bitDeinterleave(out.data(), n, back.data());
        CHECK(std::memcmp(back.data(), in.data(), n / 8) == 0, "the bit interleaver does not round trip");
    }

    // ---- the constellations (5.4): the first bit of a symbol is the least significant bit of its
    // label
    for (int m = 0; m < 3; m++) {
        const Modulation mod = (Modulation)m;
        const int bps = bitsPerSymbol(mod);
        for (int label = 0; label < constellationSize(mod); label++) {
            uint8_t bits[4] = {0, 0, 0, 0};
            bitsFromLabel(mod, label, bits);
            int back = 0;
            for (int k = 0; k < bps; k++) back |= (int)bits[k] << k;
            CHECK(back == label, "%d: the bits of the label %d give %d", m, label, back);
            CHECK(labelFromBits(mod, bits) == label, "%d: the label %d does not come back", m, label);
        }
    }

    // ---- the bit path: the bits of the data carriers are the interleaved coded bits, and every
    // codeword of the slot is a valid LDPC codeword
    {
        const int bps = bitsPerSymbol(cfg.mod);
        const int kldpc = ldpcInfoBits(cfg.rate);
        const size_t nBits = (size_t)g.payloadCarriers * (size_t)bps;
        std::vector<uint8_t> il((nBits + 7) / 8, 0), coded((nBits + 7) / 8, 0);
        size_t bit = 0;
        for (int n = 0; n < g.symbols; n++) {
            int data = 0;
            for (int i = 0; i < g.validCarriers; i++) {
                if (isScatteredPilot(n, i) || isCont[(size_t)i]) continue;
                const int p = n * g.dataCarriers + data;
                data++;
                if (p >= g.payloadCarriers) continue;          // the last 90 carry nothing
                const cf32 v = firstCarriers[(size_t)n * g.validCarriers + i];
                int label = -1;
                for (int k = 0; k < constellationSize(cfg.mod); k++)
                    if (nearC(v, cf32(pts[k].re, pts[k].im), 1e-6f)) { label = k; break; }
                if (label < 0) continue;
                uint8_t b[4] = {0, 0, 0, 0};
                bitsFromLabel(cfg.mod, label, b);
                for (int k = 0; k < bps; k++)
                    if (b[k]) il[(bit + k) >> 3] |= (uint8_t)(1u << ((bit + k) & 7));
                bit += bps;
            }
        }
        CHECK(bit == nBits, "%zu bits out of the data carriers", bit);
        // the bit interleaver works on one block of 384 x 360 bits at a time
        for (int b = 0; b < bps; b++)
            bitDeinterleave(&il[(size_t)b * g.payloadCarriers / 8], (size_t)g.payloadCarriers,
                            &coded[(size_t)b * g.payloadCarriers / 8]);
        // (10): the information bit s_i sits at the codeword position COL_ORDER(9216-K+i)
        const LdpcCode code(cfg.rate);
        const uint16_t* col = cfg.rate == LdpcRate::Half ? kColOrderHalf : kColOrderThreeQuarters;
        std::vector<uint8_t> info((size_t)((kldpc + 7) / 8), 0), again((size_t)((kLdpcLength + 7) / 8), 0);
        int bad = 0;
        for (int c = 0; c < 15 * bps; c++) {
            const uint8_t* cw = &coded[(size_t)((c * kLdpcLength) >> 3)];
            std::fill(info.begin(), info.end(), 0);
            for (int i = 0; i < kldpc; i++) {
                const size_t b = col[(size_t)(kLdpcLength - kldpc + i)];   // the position in the codeword
                if ((cw[b >> 3] >> (b & 7)) & 1) info[(size_t)(i >> 3)] |= (uint8_t)(1u << (i & 7));
            }
            code.encode(info.data(), again.data());
            if (std::memcmp(again.data(), cw, again.size()) != 0) bad++;
        }
        CHECK(bad == 0, "%d of the %d codewords of the slot are not valid", bad, 15 * bps);
    }

    printf(failures ? "cmmb_tx: %d FAILED\n" : "cmmb_tx: all passed\n", failures);
    return failures ? 1 : 0;
}

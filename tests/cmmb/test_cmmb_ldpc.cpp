// CMMB LDPC: the encoder against the parity-check matrix of Annex D, the decoder round trip, the
// rank of the parity part of H.
#include "dect2/cmmb/cmmb_ldpc.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

using namespace dect2::cmmb;

static int failures = 0;
#define CHECK(c, ...) do { if (!(c)) { failures++; printf("FAIL line %d: %s  ", __LINE__, #c); printf(__VA_ARGS__); printf("\n"); } } while (0)

namespace {

inline bool bitAt(const uint8_t* buf, int i) { return (buf[i >> 3] >> (i & 7)) & 1u; }
inline void setBit(uint8_t* buf, int i) { buf[i >> 3] |= (uint8_t)(1u << (i & 7)); }

// The tables of Annex C and D.
const uint16_t* colOrder(LdpcRate rate) { return rate == LdpcRate::Half ? kColOrderHalf : kColOrderThreeQuarters; }
int matrixRows(LdpcRate rate) { return rate == LdpcRate::Half ? 4608 : 2304; }
int matrixDeg(LdpcRate rate) { return rate == LdpcRate::Half ? 6 : 12; }
const uint16_t* matrixRow(LdpcRate rate, int r) { return rate == LdpcRate::Half ? kH1[r] : kH3q[r]; }

// H * C^T = 0 (equation 11): the columns of H are the codeword positions, so the parity of every
// row of H over the codeword has to be zero. Equation (10) puts the parity bit p_i at the
// codeword position COL_ORDER(i) and the information bit s_j at COL_ORDER(9216-K+j), so the
// codeword the encoder writes is already in the position order the checks use.
bool syndromeZero(LdpcRate rate, const uint8_t* codeword) {
    const int rows = matrixRows(rate), deg = matrixDeg(rate);
    uint8_t cw[kLdpcLength];          // one byte per codeword position
    std::memset(cw, 0, sizeof cw);
    for (int i = 0; i < kLdpcLength; i++) {
        if (bitAt(codeword, i)) cw[i] = 1;
    }
    for (int r = 0; r < rows; r++) {
        int p = 0;
        const uint16_t* hr = matrixRow(rate, r);
        for (int i = 0; i < deg; i++) p ^= cw[hr[i]];
        if (p) return false;
    }
    return true;
}

// The rank of the parity part of H: the columns of the codeword positions COL_ORDER(0 .. 9215-K).
// Computed here on its own, without the encoder, so that the two agree.
int parityRank(LdpcRate rate) {
    const int rows = matrixRows(rate), deg = matrixDeg(rate);
    const int nsym = kLdpcLength - ldpcInfoBits(rate);
    const uint16_t* col = colOrder(rate);
    std::vector<int> index((size_t)kLdpcLength, -1);
    for (int i = 0; i < nsym; i++) index[col[i]] = i;
    const int w = (nsym + 63) / 64;
    std::vector<uint64_t> b((size_t)rows * w, 0);
    for (int r = 0; r < rows; r++) {
        const uint16_t* hr = matrixRow(rate, r);
        for (int i = 0; i < deg; i++) {
            const int p = index[hr[i]];
            if (p >= 0) b[(size_t)r * w + p / 64] |= 1ull << (p % 64);
        }
    }
    int rank = 0;
    for (int c = 0; c < nsym; c++) {
        int piv = -1;
        for (int r = rank; r < rows; r++) {
            if ((b[(size_t)r * w + c / 64] >> (c % 64)) & 1ull) { piv = r; break; }
        }
        if (piv < 0) continue;
        if (piv != rank) {
            for (int x = 0; x < w; x++) std::swap(b[(size_t)rank * w + x], b[(size_t)piv * w + x]);
        }
        const uint64_t* pb = &b[(size_t)rank * w];
        for (int r = 0; r < rows; r++) {
            if (r == rank) continue;
            uint64_t* rb = &b[(size_t)r * w];
            if (!((rb[c / 64] >> (c % 64)) & 1ull)) continue;
            for (int x = 0; x < w; x++) rb[x] ^= pb[x];
        }
        rank++;
    }
    return rank;
}

} // namespace

int main() {
    std::mt19937 rng(11);

    for (int r = 0; r < 2; r++) {
        const LdpcRate rate = (r == 0) ? LdpcRate::Half : LdpcRate::ThreeQuarters;
        const char* name = (r == 0) ? "1/2" : "3/4";

        // the one-time solve: the construction of the code
        const auto t0 = std::chrono::steady_clock::now();
        LdpcCode code(rate);
        const double build = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        const int K = code.infoBits();
        const int nsym = kLdpcLength - K;
        CHECK(K == ldpcInfoBits(rate), "%s: %d information bits", name, K);
        CHECK(code.codeLength() == kLdpcLength, "%s: %d codeword bits", name, code.codeLength());

        // the rank of the parity part of H, computed here on its own
        const int rank = parityRank(rate);
        printf("  LDPC %s: the parity part of H has the rank %d of %d, the solve took %.0f ms\n",
               name, rank, nsym, build * 1e3);
        CHECK(rank == nsym, "%s: the parity part of H has the rank %d of %d", name, rank, nsym);

        const size_t infoBytes = (size_t)((K + 7) / 8);
        const size_t cwBytes = (size_t)((kLdpcLength + 7) / 8);
        std::vector<uint8_t> info(infoBytes), cw(cwBytes), parity((size_t)((nsym + 7) / 8));
        std::vector<float> llr(kLdpcLength);

        // the encoder: the codeword has to satisfy every parity check
        int badSyndrome = 0, badParity = 0;
        for (int t = 0; t < 8; t++) {
            for (auto& x : info) x = (uint8_t)(rng() & 0xff);
            if (t == 0) std::memset(info.data(), 0, infoBytes);
            if (t == 1) std::memset(info.data(), 0xff, infoBytes);
            code.encode(info.data(), cw.data());
            if (!syndromeZero(rate, cw.data())) badSyndrome++;
            // the parity bits on their own have to be the same ones
            code.parityBits(info.data(), parity.data());
            for (int i = 0; i < nsym; i++) {
                if (bitAt(parity.data(), i) != bitAt(cw.data(), colOrder(rate)[i])) { badParity++; break; }
            }
        }
        CHECK(badSyndrome == 0, "%s: %d codewords do not satisfy H * C^T = 0", name, badSyndrome);
        CHECK(badParity == 0, "%s: %d codewords have the wrong parity bits", name, badParity);

        // the cost of one parity call
        {
            const int n = 200;
            const auto t1 = std::chrono::steady_clock::now();
            for (int i = 0; i < n; i++) code.parityBits(info.data(), parity.data());
            const double dt = std::chrono::duration<double>(std::chrono::steady_clock::now() - t1).count() / n;
            printf("  LDPC %s: parityBits takes %.0f us\n", name, dt * 1e6);
        }

        // the decoder: a clean codeword comes back
        LdpcDecoder dec(rate);
        std::vector<uint8_t> back(cwBytes);
        int badClean = 0, badFlip = 0, badIterations = 0;
        for (int t = 0; t < 5; t++) {
            for (auto& x : info) x = (uint8_t)(rng() & 0xff);
            code.encode(info.data(), cw.data());
            for (int i = 0; i < kLdpcLength; i++) llr[(size_t)i] = bitAt(cw.data(), i) ? -6.f : 6.f;
            if (!dec.decode(llr.data(), back.data(), 30)) { badClean++; continue; }
            // the information bits are the transmitted bits 9216-K .. 9215
            for (int i = 0; i < K; i++) {
                if (bitAt(back.data(), colOrder(rate)[nsym + i]) != bitAt(info.data(), i)) { badClean++; break; }
            }
            if (dec.iterations() < 1 || dec.iterations() > 30) badIterations++;
        }
        CHECK(badClean == 0, "%s: %d clean codewords do not come back", name, badClean);
        CHECK(badIterations == 0, "%s: the iteration count %d is out of range", name, badIterations);

        // the decoder: a codeword with a few flipped bits is corrected
        for (int t = 0; t < 20; t++) {
            for (auto& x : info) x = (uint8_t)(rng() & 0xff);
            code.encode(info.data(), cw.data());
            std::vector<uint8_t> broken = cw;
            const int nflip = 3 + (int)(rng() % 4);
            for (int e = 0; e < nflip; e++) {
                const int p = (int)(rng() % kLdpcLength);
                const int b = p >> 3, m = p & 7;
                broken[(size_t)b] ^= (uint8_t)(1u << m);
            }
            for (int i = 0; i < kLdpcLength; i++) llr[(size_t)i] = bitAt(broken.data(), i) ? -6.f : 6.f;
            if (!dec.decode(llr.data(), back.data(), 30)) { badFlip++; continue; }
            for (int i = 0; i < K; i++) {
                if (bitAt(back.data(), colOrder(rate)[nsym + i]) != bitAt(info.data(), i)) { badFlip++; break; }
            }
        }
        CHECK(badFlip == 0, "%s: %d codewords with a few flipped bits are not corrected", name, badFlip);

        // the decoder: noise is not a codeword
        {
            std::normal_distribution<float> nd(0.f, 1.f);
            for (int t = 0; t < 5; t++) {
                for (int i = 0; i < kLdpcLength; i++) llr[(size_t)i] = nd(rng);
                if (dec.decode(llr.data(), back.data(), 30)) badClean++;
            }
        }
        CHECK(badClean == 0, "%s: %d noise words were accepted", name, badClean);

        // the fast decoder (NEON on arm64) against the scalar reference: the same bits, the same verdict, the same iteration count
        {
            std::normal_distribution<float> nd(0.f, 1.f);
            int diff = 0, tried = 0;
            std::vector<uint8_t> ref(cwBytes);
            for (int t = 0; t < 24; t++) {
                for (auto& x : info) x = (uint8_t)(rng() & 0xff);
                code.encode(info.data(), cw.data());
                const float sigma = 0.55f + 0.1f * (float)(t % 8);   // from easy to hopeless: both the converged and the failed paths
                for (int i = 0; i < kLdpcLength; i++) llr[(size_t)i] = (bitAt(cw.data(), i) ? -2.f : 2.f) + sigma * 2.f * nd(rng);
                std::fill(back.begin(), back.end(), 0); std::fill(ref.begin(), ref.end(), 0);
                const bool a = dec.decode(llr.data(), back.data(), 30);
                const int ia = dec.iterations();
                const bool b = dec.decodeReference(llr.data(), ref.data(), 30);
                const int ib = dec.iterations();
                tried++;
                if (a != b || ia != ib || back != ref) diff++;
            }
            CHECK(diff == 0, "%s: decode differs from decodeReference in %d of %d noisy codewords", name, diff, tried);
        }
    }

    printf(failures ? "cmmb_ldpc: %d FAILED\n" : "cmmb_ldpc: all passed\n", failures);
    return failures ? 1 : 0;
}

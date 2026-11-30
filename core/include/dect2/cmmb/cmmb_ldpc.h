// CMMB (GY/T 220.1-2006): the LDPC code of 5.2, Annex C and Annex D.
#pragma once
#include "dect2/cmmb/cmmb_defs.h"
#include <cstdint>
#include <memory>
#include <vector>

namespace dect2::cmmb {

// The code of 5.2 and Annex C/D. The parity-check matrix has a column weight of three: six ones per
// row for the rate 1/2 code (4608 rows), twelve for the rate 3/4 code (2304 rows).
//
// The codeword bit order is the one the standard transmits: the bit in position i of the codeword is
// c[COL_ORDER[i]], and c[COL_ORDER(i)] = p_i for i <= 9215-K and = s_{i+K-9216} above that (10).
class LdpcCode {
public:
    explicit LdpcCode(LdpcRate rate);
    int infoBits() const;     // 4608 or 6912
    int codeLength() const;   // 9216

    // The parity bits of a codeword, for the systematic bits in `info` (infoBits() of them, the first
    // bit first). The result is 9216 - infoBits() bits.
    //
    // The parity part of H is invertible (its rank is 4608 of 4608 for the rate 1/2 code), so the
    // parity bits are the solution of a linear system over GF(2). Solve it once and keep the result;
    // do not solve it per codeword. The solve is allowed to take a second.
    void parityBits(const uint8_t* info, uint8_t* parity) const;

    // The whole codeword, in the transmitted order: bit i is the information bit or the parity bit
    // that COL_ORDER[i] points at.
    void encode(const uint8_t* info, uint8_t* codeword) const;

private:
    LdpcRate rate_ = LdpcRate::Half;
    // The solved parity matrix (B^-1 A) and the bit mapping of Annex C; shared between the copies of
    // the object, built once per rate.
    std::shared_ptr<const struct LdpcCodeData> data_;
};

// The decoder: belief propagation with the normalised min-sum rule over the 27648 edges of the graph.
class LdpcDecoder {
public:
    explicit LdpcDecoder(LdpcRate rate);
    // The soft bits of the codeword, in the transmitted order: 9216 of them, positive meaning a zero
    // bit (the usual log likelihood ratio convention). Writes the hard bits (1 = one) into `out`.
    // Returns false when the decoder did not converge.
    bool decode(const float* llr, uint8_t* out, int maxIterations = 30);
    // The scalar flooding decoder the fast decode() replaced: the same results bit for bit, kept as the test reference.
    bool decodeReference(const float* llr, uint8_t* out, int maxIterations = 30);
    int iterations() const;      // the iterations the last decode used
    bool converged() const;

    // TEMPORARY diagnostic: the number of parity checks that the hard decision of the soft bits
    // breaks. A codeword with E random bit errors breaks about 3*E of the checks, so this is a
    // measure of the channel that needs no ground truth.
    int syndrome(const float* llr) const;

private:
    LdpcRate rate_ = LdpcRate::Half;
    // The message arrays of the last decode (they are big: 9216 variables and 27648 edges).
    std::shared_ptr<struct LdpcDecoderState> state_;
};

} // namespace dect2::cmmb

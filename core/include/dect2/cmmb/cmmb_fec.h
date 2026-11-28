// CMMB (GY/T 220.1-2006): the forward error correction of the payload.
// RS(240,K) over GF(256) and the byte interleaver (5.1), the bit interleaver (5.3), the constellations (5.4).
#pragma once
#include "dect2/cmmb/cmmb_defs.h"
#include <cstdint>
#include <cstddef>
#include <vector>

namespace dect2::cmmb {

// ---- 5.1: the RS(240,K) codes -------------------------------------------------------------------
// RS over GF(256) with the field polynomial x^8 + x^4 + x^3 + x^2 + 1, shortened from RS(255, K+15)
// by putting fifteen zero bytes in front. Annex B has the generators: RS(240,240) has no parity at
// all (g_0 = 1 only), RS(240,224) sixteen parity bytes, RS(240,192) forty-eight, RS(240,176) sixty-four.
// The parity is at the end of the codeword.
void rsEncode(RsCode code, const uint8_t* info, uint8_t* codeword);

// Decodes a 240 byte codeword into K bytes. False when the syndromes are not zero. `info` may be
// null when the caller only wants the verdict.
bool rsDecode(RsCode code, const uint8_t* codeword, uint8_t* info);

// ---- 5.1: the byte interleaver ------------------------------------------------------------------
// A block interleaver with 240 columns and MI rows (Table 2). The information bytes are written
// column by column: the first K columns hold the information, column k filled from the top row to the
// bottom row; the parity bytes fill the rest of their row. The output is read column by column, from
// the top row to the bottom row. Interleaving and deinterleaving are each other's inverse.
void byteInterleave(int mi, const uint8_t* in, size_t bytes, uint8_t* out);
void byteDeinterleave(int mi, const uint8_t* in, size_t bytes, uint8_t* out);

// ---- 5.3: the bit interleaver --------------------------------------------------------------------
// A block interleaver with 384 rows and 360 columns (8 MHz, Table 4). The bits are written row by
// row and read column by column.
void bitInterleave(const uint8_t* in, size_t bits, uint8_t* out);
void bitDeinterleave(const uint8_t* in, size_t bits, uint8_t* out);

// ---- 5.4: the constellations ---------------------------------------------------------------------
// The label of the I axis comes first (its least significant bit is the first transmitted bit), then
// the Q axis; each axis uses the reflected Gray code of the level number. The points carry the
// normalisation factor of 5.4, so they have unit mean power.
int labelFromBits(Modulation m, const uint8_t* bits);
void bitsFromLabel(Modulation m, int label, uint8_t* bits);

} // namespace dect2::cmmb

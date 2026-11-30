// CCIR map coefficient tables for the NeQuick-G foF2 and M(3000)F2 models
// (EU JRC NeQuick-G reference implementation, EUPL-1.2, ccir11..ccir22 files).
// Index: [solar activity condition: 0 low, 1 high][spherical harmonic degree][order].
#pragma once

#include <cstddef>

namespace nequickg {

constexpr std::size_t kCcirConditions = 2;
constexpr std::size_t kCcirF2Degrees = 76;   // ITU_F2_COEFF_MAX_DEGREE
constexpr std::size_t kCcirF2Orders = 13;    // ITU_F2_COEFF_MAX_ORDER
constexpr std::size_t kCcirFm3Degrees = 49;  // ITU_FM3_COEFF_MAX_DEGREE
constexpr std::size_t kCcirFm3Orders = 9;    // ITU_FM3_COEFF_MAX_ORDER

using ccir_f2_table_t = double[kCcirConditions][kCcirF2Degrees][kCcirF2Orders];
using ccir_fm3_table_t = double[kCcirConditions][kCcirFm3Degrees][kCcirFm3Orders];

// month 1 (January) .. 12 (December) maps to the ccir11 .. ccir22 tables.
// Returns nullptr for a month outside 1..12.
const ccir_f2_table_t* ccir_get_f2(int month);
const ccir_fm3_table_t* ccir_get_fm3(int month);

}  // namespace nequickg

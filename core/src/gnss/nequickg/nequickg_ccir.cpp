// CCIR coefficient tables, generated from the EU JRC NeQuick-G ccirNN sources
// (EUPL-1.2) by splitting each g_NeQuickG_ccirNN_F2 / _Fm3 initializer.
#include "nequickg_ccir.h"

namespace nequickg {
namespace {

const ccir_f2_table_t kF2_m01 =
#include "data/ccir11_f2.inc"
;

const ccir_fm3_table_t kFm3_m01 =
#include "data/ccir11_fm3.inc"
;

const ccir_f2_table_t kF2_m02 =
#include "data/ccir12_f2.inc"
;

const ccir_fm3_table_t kFm3_m02 =
#include "data/ccir12_fm3.inc"
;

const ccir_f2_table_t kF2_m03 =
#include "data/ccir13_f2.inc"
;

const ccir_fm3_table_t kFm3_m03 =
#include "data/ccir13_fm3.inc"
;

const ccir_f2_table_t kF2_m04 =
#include "data/ccir14_f2.inc"
;

const ccir_fm3_table_t kFm3_m04 =
#include "data/ccir14_fm3.inc"
;

const ccir_f2_table_t kF2_m05 =
#include "data/ccir15_f2.inc"
;

const ccir_fm3_table_t kFm3_m05 =
#include "data/ccir15_fm3.inc"
;

const ccir_f2_table_t kF2_m06 =
#include "data/ccir16_f2.inc"
;

const ccir_fm3_table_t kFm3_m06 =
#include "data/ccir16_fm3.inc"
;

const ccir_f2_table_t kF2_m07 =
#include "data/ccir17_f2.inc"
;

const ccir_fm3_table_t kFm3_m07 =
#include "data/ccir17_fm3.inc"
;

const ccir_f2_table_t kF2_m08 =
#include "data/ccir18_f2.inc"
;

const ccir_fm3_table_t kFm3_m08 =
#include "data/ccir18_fm3.inc"
;

const ccir_f2_table_t kF2_m09 =
#include "data/ccir19_f2.inc"
;

const ccir_fm3_table_t kFm3_m09 =
#include "data/ccir19_fm3.inc"
;

const ccir_f2_table_t kF2_m10 =
#include "data/ccir20_f2.inc"
;

const ccir_fm3_table_t kFm3_m10 =
#include "data/ccir20_fm3.inc"
;

const ccir_f2_table_t kF2_m11 =
#include "data/ccir21_f2.inc"
;

const ccir_fm3_table_t kFm3_m11 =
#include "data/ccir21_fm3.inc"
;

const ccir_f2_table_t kF2_m12 =
#include "data/ccir22_f2.inc"
;

const ccir_fm3_table_t kFm3_m12 =
#include "data/ccir22_fm3.inc"
;

const ccir_f2_table_t* const kF2Tables[12] = {
    &kF2_m01,
    &kF2_m02,
    &kF2_m03,
    &kF2_m04,
    &kF2_m05,
    &kF2_m06,
    &kF2_m07,
    &kF2_m08,
    &kF2_m09,
    &kF2_m10,
    &kF2_m11,
    &kF2_m12,
};

const ccir_fm3_table_t* const kFm3Tables[12] = {
    &kFm3_m01,
    &kFm3_m02,
    &kFm3_m03,
    &kFm3_m04,
    &kFm3_m05,
    &kFm3_m06,
    &kFm3_m07,
    &kFm3_m08,
    &kFm3_m09,
    &kFm3_m10,
    &kFm3_m11,
    &kFm3_m12,
};

}  // namespace

const ccir_f2_table_t* ccir_get_f2(int month) {
  if (month < 1 || month > 12) {
    return nullptr;
  }
  return kF2Tables[month - 1];
}

const ccir_fm3_table_t* ccir_get_fm3(int month) {
  if (month < 1 || month > 12) {
    return nullptr;
  }
  return kFm3Tables[month - 1];
}

}  // namespace nequickg

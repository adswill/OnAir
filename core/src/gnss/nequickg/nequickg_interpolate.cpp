// Port of NeQuickG_JRC_interpolate.c (EU JRC NeQuick-G reference, EUPL-1.2).
#include "nequickg_internal.h"

#include <cmath>

namespace nequickg {

double interpolation_third_order(const double interpol_points[4], double offset) {
  constexpr double kEpsilon = 5.0e-11;
  constexpr double kFirstConst = 9.0;
  constexpr double kSecondConst = 16.0;
  if (std::fabs(offset) < kEpsilon) {
    return interpol_points[1];
  }
  const double sum_1_2 = interpol_points[2] + interpol_points[1];
  const double grad_2_1 = interpol_points[2] - interpol_points[1];
  const double sum_3_0 = interpol_points[3] + interpol_points[0];
  const double grad_3_0 = (interpol_points[3] - interpol_points[0]) / 3.0;
  double coefficients[4];
  coefficients[0] = (kFirstConst * sum_1_2) - sum_3_0;
  coefficients[1] = (kFirstConst * grad_2_1) - grad_3_0;
  coefficients[2] = sum_3_0 - sum_1_2;
  coefficients[3] = grad_3_0 - grad_2_1;
  const double delta = (2.0 * offset) - 1.0;
  double result = 0.0;
  for (int i = 3; i >= 0; i--) {
    result = (result * delta) + coefficients[i];
  }
  return result / kSecondConst;
}

}  // namespace nequickg

// Port of NeQuickG_JRC_math_utils.c (EU JRC NeQuick-G reference, EUPL-1.2).
#include "nequickg_internal.h"

#include <cmath>

namespace nequickg {

namespace {
constexpr double kExpMaxAbs = 80.0;
constexpr double kExpMaxValue = 5.5406e34;
constexpr double kExpMinValue = 1.8049e-35;
}  // namespace

double NeQuickG_exp(double power) {
  if (power > kExpMaxAbs) {
    return kExpMaxValue;
  }
  if (power < -kExpMaxAbs) {
    return kExpMinValue;
  }
  return std::exp(power);
}

double NeQuickG_func_join(double func1, double func2, double alpha, double x) {
  const double temp = NeQuickG_exp(alpha * x);
  return ((func1 * temp) + func2) / (temp + 1.0);
}

void NeQuickG_get_power_array(std::size_t grade, double first_term,
                              double negligible_value, double* p) {
  p[0] = first_term;
  for (std::size_t i = 1; i < grade; i++) {
    double term = p[i - 1] * p[0];
    if (std::fabs(term) <= negligible_value) {
      term = 0.0;
    }
    p[i] = term;
  }
}

double NeQuickG_square(double val) { return val * val; }

double get_cos_from_sin(double sin_rad) { return std::sqrt(1.0 - sin_rad * sin_rad); }

double get_sin_from_cos(double cos_rad) { return std::sqrt(1.0 - cos_rad * cos_rad); }

}  // namespace nequickg

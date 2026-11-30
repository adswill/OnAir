// Internal declarations for the NeQuick-G port (Galileo Single Frequency
// Ionospheric Correction, OS ICD Annex / NeQuick G reference).
// The code follows the EU Joint Research Centre NeQuick-G reference
// implementation (EUPL-1.2) and the Galileo OS ionospheric algorithm spec.
#pragma once

#include <cstddef>

namespace nequickg {

struct NeQuickG_time_t {
  int month = 0;
  double utc = 0.0;
};

// math_utils
double NeQuickG_exp(double power);
double NeQuickG_func_join(double func1, double func2, double alpha, double x);
void NeQuickG_get_power_array(std::size_t grade, double first_term,
                              double negligible_value, double* p);
double NeQuickG_square(double val);
double get_cos_from_sin(double sin_rad);
double get_sin_from_cos(double cos_rad);

// interpolate
double interpolation_third_order(const double interpol_points[4], double offset);

// time
void NeQuickG_time_init(NeQuickG_time_t* pTime);
bool NeQuickG_time_set(NeQuickG_time_t* pTime, int month, double utc);
double NeQuickG_time_get_day_of_year(const NeQuickG_time_t* pTime);
double NeQuickG_time_get_local(const NeQuickG_time_t* pTime, double longitude_degree);

}  // namespace nequickg

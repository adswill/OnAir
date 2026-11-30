// Port of NeQuickG_JRC_time.c (EU JRC NeQuick-G reference, EUPL-1.2).
#include "nequickg_internal.h"

#include <cmath>

namespace nequickg {

namespace {
constexpr double kAvgMonthInDays = 30.5;
constexpr double kMidMonthPointInDays = 15.0;
constexpr double kDayInHours = 24.0;
constexpr double kConstantToComputeDay = 18.0;
constexpr double kDegreePerHour = 15.0;
}  // namespace

void NeQuickG_time_init(NeQuickG_time_t* pTime) {
  pTime->month = 0;
  pTime->utc = 0.0;
}

bool NeQuickG_time_set(NeQuickG_time_t* pTime, int month, double utc) {
  if (month < 1 || month > 12 || utc < 0.0 || utc > kDayInHours) {
    return false;
  }
  pTime->month = month;
  pTime->utc = utc;
  return true;
}

double NeQuickG_time_get_day_of_year(const NeQuickG_time_t* pTime) {
  const double day_of_year_at_middle_of_month =
      kAvgMonthInDays * static_cast<double>(pTime->month) - kMidMonthPointInDays;
  double time_days = day_of_year_at_middle_of_month;
  time_days += (kConstantToComputeDay - pTime->utc) / kDayInHours;
  return time_days;
}

double NeQuickG_time_get_local(const NeQuickG_time_t* pTime, double longitude_degree) {
  double local_time = pTime->utc + (longitude_degree / kDegreePerHour);
  if (local_time < 0.0) {
    local_time += kDayInHours;
  } else if (local_time >= kDayInHours) {
    local_time -= kDayInHours;
  }
  return local_time;
}

}  // namespace nequickg

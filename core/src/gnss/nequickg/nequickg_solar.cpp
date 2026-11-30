// Port of NeQuickG_JRC_solar.c (EU JRC NeQuick-G reference, EUPL-1.2).
#include <cmath>

#include "nequickg_geometry.h"

namespace nequickg {

namespace {
constexpr double kMeanAnomalyDegreePerDay = 0.9856;
constexpr double kMeanAnomalyOffsetDegree = -3.289;
constexpr double kEclipticZeroCoeffDegree = 282.634;
constexpr double kEclipticFirstCoeffDegree = 1.916;
constexpr double kEclipticSecondCoeffDegree = 0.02;
constexpr double kSinEarthAxialTilt = 0.39782;
constexpr double kZenithAngleAtDayNightTransitionDegree = 86.23292796211615;
constexpr double kEffectiveZenithConst1 = 90.0;
constexpr double kEffectiveZenithConst2 = 0.24;
constexpr double kEffectiveZenithConst3 = 20.0;
constexpr double kEffectiveZenithConst4 = 0.2;
constexpr double kEffectiveZenithConst5 = 12.0;
constexpr double kHalfDayInHours = 12.0;
constexpr double kDegreePerHour = 15.0;
constexpr double kLongMaxValueDegree = 180.0;

double get_mean_anomaly(double time_days) {
  return degree_to_rad(kMeanAnomalyDegreePerDay * time_days + kMeanAnomalyOffsetDegree);
}

// Ecliptic longitude of the Sun: L + 1.916 sin(g) + 0.020 sin(2g).
double get_ecliptic_longitude(double time_days) {
  const double mean_anomaly_rad = get_mean_anomaly(time_days);
  double ecliptic_longitude_rad = mean_anomaly_rad + degree_to_rad(kEclipticZeroCoeffDegree);
  ecliptic_longitude_rad += degree_to_rad(kEclipticFirstCoeffDegree) * std::sin(mean_anomaly_rad);
  ecliptic_longitude_rad +=
      degree_to_rad(kEclipticSecondCoeffDegree) * std::sin(2.0 * mean_anomaly_rad);
  return ecliptic_longitude_rad;
}

// Cosine of the solar hour angle (0 at solar noon).
double get_cosinus_hour_angle(const NeQuickG_time_t* pTime, const position_t* pPosition) {
  const double local_time = NeQuickG_time_get_local(pTime, pPosition->longitude.degree);
  return std::cos((kPi * (kHalfDayInHours - local_time)) / kHalfDayInHours);
}

// Solar zenith angle chi [deg] at the given location.
angle_t get_zenith_angle(const position_t* pPosition, const NeQuickG_time_t* pTime,
                         const angle_restricted_t* pSolar_declination) {
  angle_t zenith;
  zenith.cos = (pPosition->latitude.sin * pSolar_declination->sin) +
               (pPosition->latitude.cos * pSolar_declination->cos *
                get_cosinus_hour_angle(pTime, pPosition));
  angle_set_fom_cos(&zenith);
  return zenith;
}

}  // namespace

angle_restricted_t solar_get_declination(const NeQuickG_time_t* pTime) {
  const double day_of_year = NeQuickG_time_get_day_of_year(pTime);
  const double ecliptic_longitude_rad = get_ecliptic_longitude(day_of_year);
  angle_restricted_t solar_declination;
  solar_declination.sin = kSinEarthAxialTilt * std::sin(ecliptic_longitude_rad);
  solar_declination.cos = get_cos_from_sin(solar_declination.sin);
  return solar_declination;
}

double solar_get_effective_zenith_angle(const position_t* pPosition,
                                        const NeQuickG_time_t* pTime,
                                        const angle_restricted_t* pSolar_declination) {
  const angle_t zenith_angle = get_zenith_angle(pPosition, pTime, pSolar_declination);
  const double func1 =
      kEffectiveZenithConst1 -
      kEffectiveZenithConst2 *
          NeQuickG_exp(kEffectiveZenithConst3 - (kEffectiveZenithConst4 * zenith_angle.degree));
  return NeQuickG_func_join(func1, zenith_angle.degree, kEffectiveZenithConst5,
                            zenith_angle.degree - kZenithAngleAtDayNightTransitionDegree);
}

double solar_get_longitude(const NeQuickG_time_t* pTime) {
  return degree_to_rad(kDegreePerHour * pTime->utc - kLongMaxValueDegree);
}

}  // namespace nequickg

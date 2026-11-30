// Geometry, solar and MODIP declarations for the NeQuick-G port (EU JRC NeQuick-G
// reference implementation, EUPL-1.2). Keep the names close to the JRC modules.
#pragma once

#include "nequickg_internal.h"

namespace nequickg {

constexpr double kPi = 3.14159265358979323846;

inline double degree_to_rad(double degree) { return degree * kPi / 180.0; }

struct angle_t {
  double degree = 0.0;
  double rad = 0.0;
  double sin = 0.0;
  double cos = 0.0;
};

struct angle_restricted_t {
  double sin = 0.0;
  double cos = 0.0;
};

struct position_t {
  angle_t latitude;
  angle_t longitude;
};

// geometry
void angle_set(angle_t* pAngle, double angle_degree);
void angle_set_fom_cos(angle_t* pAngle);

// solar
angle_restricted_t solar_get_declination(const NeQuickG_time_t* pTime);
double solar_get_effective_zenith_angle(const position_t* pPosition,
                                        const NeQuickG_time_t* pTime,
                                        const angle_restricted_t* pSolar_declination);
double solar_get_longitude(const NeQuickG_time_t* pTime);

// MODIP: modified dip latitude in degrees from the compiled-in grid
double modip_get_degree(const position_t* pPosition);

}  // namespace nequickg

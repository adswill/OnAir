// Port of NeQuickG_JRC_MODIP.c and NeQuickG_JRC_MODIP_grid.c (EU JRC NeQuick-G
// reference, EUPL-1.2). The grid is compiled in from data/modip_grid.inc.
#include <cmath>

#include "nequickg_geometry.h"

namespace nequickg {

namespace {
constexpr int kLatPointsCount = 39;
constexpr int kLongPointsCount = 39;
constexpr int kLongUniqueCount = 36;
constexpr double kLatStepDegree = 5.0;
constexpr double kLongStepDegree = 10.0;
constexpr double kLatOffsetCorrection = 1.0e-6;
constexpr double kLatMinValueDegree = -90.0;
constexpr double kLatMaxValueDegree = 90.0;
constexpr double kLongMaxValueDegree = 180.0;
constexpr int kInterpolatePointCount = 4;

// MODIP matrix, calculated at 300 km (Galileo Service Centre, ticket #569, 2018).
constexpr double kModipGrid[kLatPointsCount][kLongPointsCount] = {
#include "data/modip_grid.inc"
};

struct grid_position_t {
  int index;
  double offset;
};

// Longitude index wraps once around the 36 unique columns.
int grid_long_fix_index(int index) {
  if (index < 0) {
    return index + kLongUniqueCount;
  }
  if (index >= kLongUniqueCount) {
    return index - kLongUniqueCount;
  }
  return index;
}

// Third-order interpolation along latitude at one longitude column.
double grid_get_lon_interpol_point(const grid_position_t& latitude, int longitude_grid_index) {
  double lat_interpol_points[kInterpolatePointCount];
  for (int i = 0; i < kInterpolatePointCount; i++) {
    lat_interpol_points[i] = kModipGrid[latitude.index + i][longitude_grid_index];
  }
  return interpolation_third_order(lat_interpol_points, latitude.offset);
}

// Grid interpolation of MODIP, latitude in (-90, 90) exclusive.
double modip_grid_interpolate(double longitude_degree, double latitude_degree) {
  const double long_index_with_offset =
      (longitude_degree + kLongMaxValueDegree) / kLongStepDegree;
  const double long_floor = std::floor(long_index_with_offset);
  const int long_index = grid_long_fix_index(static_cast<int>(long_floor));
  const double long_offset = long_index_with_offset - long_floor;

  const double lat_index_with_offset = (latitude_degree + kLatMaxValueDegree) / kLatStepDegree;
  grid_position_t latitude;
  latitude.index = static_cast<int>(
      std::floor(lat_index_with_offset - kLatOffsetCorrection));
  latitude.offset = lat_index_with_offset - latitude.index;

  double lon_interpol_points[kInterpolatePointCount];
  for (int i = 0; i < kInterpolatePointCount; i++) {
    lon_interpol_points[i] = grid_get_lon_interpol_point(latitude, long_index + i);
  }
  return interpolation_third_order(lon_interpol_points, long_offset);
}

}  // namespace

double modip_get_degree(const position_t* pPosition) {
  if (pPosition->latitude.degree <= kLatMinValueDegree) {
    return kLatMinValueDegree;
  }
  if (pPosition->latitude.degree >= kLatMaxValueDegree) {
    return kLatMaxValueDegree;
  }
  return modip_grid_interpolate(pPosition->longitude.degree, pPosition->latitude.degree);
}

}  // namespace nequickg

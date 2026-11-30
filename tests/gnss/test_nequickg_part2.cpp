// NeQuick-G part 2 checks (solar declination, MODIP special cases, grid nodes and the longitude wrap).
// The MODIP reference is the same compiled-in grid, read from the .inc file, so the checks pin the indexing.
#include <cmath>
#include <cstdio>

#include "../../core/src/gnss/nequickg/nequickg_geometry.h"

using namespace nequickg;

namespace {

int g_fail = 0;

void check(bool ok, const char* what) {
  std::printf("%s: %s\n", ok ? "ok" : "FAIL", what);
  if (!ok) {
    g_fail++;
  }
}

constexpr double kRefModip[39][39] = {
#include "../../core/src/gnss/nequickg/data/modip_grid.inc"
};

position_t make_position(double latitude_degree, double longitude_degree) {
  position_t p;
  angle_set(&p.latitude, latitude_degree);
  angle_set(&p.longitude, longitude_degree);
  return p;
}

}  // namespace

int main() {
  NeQuickG_time_t t;
  NeQuickG_time_init(&t);

  NeQuickG_time_set(&t, 6, 12.0);
  const double dec_june = std::asin(solar_get_declination(&t).sin) * 180.0 / kPi;
  NeQuickG_time_set(&t, 12, 12.0);
  const double dec_december = std::asin(solar_get_declination(&t).sin) * 180.0 / kPi;
  check(std::fabs(dec_june - 23.4) < 1.0, "solar declination in mid June is near +23.4 deg");
  check(std::fabs(dec_december + 23.4) < 1.0, "solar declination in mid December is near -23.4 deg");

  const position_t north_pole = make_position(90.0, 0.0);
  check(modip_get_degree(&north_pole) == 90.0, "MODIP at +90 is 90");
  const position_t south_pole = make_position(-90.0, 0.0);
  check(modip_get_degree(&south_pole) == -90.0, "MODIP at -90 is -90");

  const position_t node_a = make_position(0.0, 0.0);
  check(std::fabs(modip_get_degree(&node_a) - kRefModip[19][19]) < 0.05,
        "MODIP at grid node (lat 0, lon 0) equals the table value");
  const position_t node_b = make_position(5.0, 10.0);
  check(std::fabs(modip_get_degree(&node_b) - kRefModip[20][20]) < 0.05,
        "MODIP at grid node (lat 5, lon 10) equals the table value");
  const position_t wrapped = make_position(0.0, 350.0);
  check(std::fabs(modip_get_degree(&wrapped) - kRefModip[19][18]) < 0.05,
        "MODIP at lon 350 wraps to the column of lon -10");

  std::printf("%s (%d failed)\n", g_fail == 0 ? "PASS" : "FAILED", g_fail);
  return g_fail == 0 ? 0 : 1;
}

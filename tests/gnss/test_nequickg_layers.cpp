// NeQuick-G layer checks: foF2, foE, hmF2 and NmF2 for two sample inputs must be finite and in physical ranges,
// and NmF2 must agree with foF2 (NmF2 = 0.124 * foF2^2 in 1e11 el/m3). All values are printed for the CI log.
#include <cmath>
#include <cstdio>

#include "../../core/src/gnss/nequickg/nequickg_layers.h"

using namespace nequickg;

namespace {

int g_fail = 0;

void check(bool ok, const char* what) {
  std::printf("%s: %s\n", ok ? "ok" : "FAIL", what);
  if (!ok) {
    g_fail++;
  }
}

position_t make_position(double latitude_degree, double longitude_degree) {
  position_t p;
  angle_set(&p.latitude, latitude_degree);
  angle_set(&p.longitude, longitude_degree);
  return p;
}

struct sample_t {
  const char* name;
  int month;
  double utc_hours;
  double az;
  double lat;
  double lon;
};

void run_sample(const sample_t& s) {
  const position_t pos = make_position(s.lat, s.lon);
  layers_t out;
  const bool ok = layers_compute(s.month, s.utc_hours, s.az, &pos, &out);
  std::printf("[%s] month=%d utc=%.1f az=%.1f lat=%.1f lon=%.1f\n", s.name, s.month, s.utc_hours, s.az, s.lat,
              s.lon);
  std::printf("  foE=%.4f MHz foF1=%.4f MHz foF2=%.4f MHz M3000F2=%.4f\n", out.foE, out.foF1, out.foF2,
              out.m3000F2);
  std::printf("  NmE=%.6f NmF1=%.6f NmF2=%.6f (1e11 m^-3) hmE=%.2f hmF1=%.2f hmF2=%.2f km\n", out.NmE, out.NmF1,
              out.NmF2, out.hmE, out.hmF1, out.hmF2);
  check(ok, "layers_compute returns true");

  const double values[] = {out.foE, out.foF1, out.foF2, out.m3000F2, out.NmE, out.NmF1,
                           out.NmF2, out.hmE, out.hmF1, out.hmF2};
  bool finite = true;
  for (double v : values) {
    finite = finite && std::isfinite(v);
  }
  check(finite, "all layer outputs are finite");
  check(out.foF2 >= 1.0 && out.foF2 <= 20.0, "foF2 is in 1-20 MHz");
  check(out.foE >= 0.5 && out.foE <= 5.0, "foE is in 0.5-5 MHz");
  check(out.hmF2 >= 200.0 && out.hmF2 <= 500.0, "hmF2 is in 200-500 km");
  const double nmf2_expected = 0.124 * out.foF2 * out.foF2;
  check(std::fabs(out.NmF2 - nmf2_expected) <= 1e-3 * nmf2_expected, "NmF2 matches 0.124 * foF2^2 to 1e-3 relative");
}

}  // namespace

int main() {
  const sample_t samples[] = {
      {"April 12 UT", 4, 0.0, 100.0, 50.0, 10.0},
      {"October 0 UT", 10, 0.0, 150.0, -20.0, 140.0},
  };
  for (const sample_t& s : samples) {
    run_sample(s);
  }

  std::printf("%s (%d failed)\n", g_fail == 0 ? "PASS" : "FAILED", g_fail);
  return g_fail == 0 ? 0 : 1;
}

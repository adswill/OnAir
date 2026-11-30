// Port of the NeQuick-G layer modules (EU JRC NeQuick-G reference, EUPL-1.2).
// The Legendre grades, the Fourier layout and the Epstein amplitude loop follow the
// reference C; the 0.124 * fc^2 density relation is the spec's Eq. 36 / Eq. 38.
#include "nequickg_layers.h"

#include <cmath>

#include "nequickg_ccir.h"

namespace nequickg {
namespace {

constexpr std::size_t kF2Orders = 13;
constexpr std::size_t kFm3Orders = 9;
constexpr std::size_t kF2HarmonicsCf2 = (kF2Orders - 1) / 2;   // 6
constexpr std::size_t kFm3HarmonicsCm3 = (kFm3Orders - 1) / 2;  // 4
constexpr std::size_t kHarmonics = 6;                           // max of the two
constexpr std::size_t kModipCoeffCount = 12;                    // max Legendre grade of foF2 and M3000
constexpr std::size_t kLongCoeffCount = 8;                      // 9 orders of foF2 minus one

constexpr int kCritFreqGrades[9] = {12, 12, 9, 5, 2, 1, 1, 1, 1};
constexpr int kTransGrades[7] = {7, 8, 6, 3, 2, 1, 1};

constexpr double kDensityPerFreq2 = 0.124;

// E layer
constexpr double kELatFactor = 0.3;
constexpr double kEConst1 = 1.112;
constexpr double kEConst2 = 0.019;
constexpr double kEConst4 = 0.49;
constexpr double kEMaxHeightKm = 120.0;
constexpr double kEBottomKm = 5.0;
constexpr double kEMinTopKm = 7.0;

// F1 layer
constexpr double kF1Titheridge = 1.4;
constexpr double kF1JoinFrac1 = 1000.0;
constexpr double kF1JoinFrac2 = 60.0;
constexpr double kF1HeightConst = 0.85;
constexpr double kF1LowerLimitMhz = 1.0e-6;
constexpr double kF1ThickTopFactor = 0.3;
constexpr double kF1ThickBottomFactor = 0.5;

// F2 layer
constexpr double kF2ThickBottomFactor = 0.385;
constexpr double kF2GradConst1 = 0.01;
constexpr double kF2GradConst2 = -3.467;
constexpr double kF2GradConst3 = 0.857;
constexpr double kF2GradConst4 = 2.02;
constexpr double kDudeneyConst1 = 1490.0;
constexpr double kDudeneyConst2 = 0.0196;
constexpr double kDudeneyConst3 = 1.2967;
constexpr double kDudeneyConst4 = -0.012;
constexpr double kDudeneyConst5 = 0.253;
constexpr double kDudeneyConst6 = 1.215;
constexpr double kDudeneyConst7 = -176.0;
constexpr double kDudeneyJoinConst = 20.0;
constexpr double kDudeneyJoinClipConst = 1.75;

// Amplitude loop
constexpr int kAmpIterations = 5;

double get_e_density(double fc_mhz) { return kDensityPerFreq2 * fc_mhz * fc_mhz; }

// Spec Eq. 3 without the normalisation constant: fepst(X, Y, Z, W).
double epstein(double x, double y, double z, double w) {
  const double e = NeQuickG_exp((w - y) / z);
  return x * e / ((1.0 + e) * (1.0 + e));
}

void legendre_coeff_modip(double modip_degree, double* pCoeff) {
  pCoeff[0] = 1.0;
  NeQuickG_get_power_array(kModipCoeffCount - 1,
                           std::sin(degree_to_rad(modip_degree)), 1.0e-30, &pCoeff[1]);
}

void legendre_coeff_longitude(const angle_t& lon, double* pSin, double* pCos) {
  pSin[0] = lon.sin;
  pCos[0] = lon.cos;
  for (std::size_t i = 1; i < kLongCoeffCount; i++) {
    const double n = static_cast<double>(i + 1) * lon.rad;
    pSin[i] = std::sin(n);
    pCos[i] = std::cos(n);
  }
}

double legendre_expansion(const double* F, const int* grades, std::size_t order_count,
                          const double* modip, const double* lsin, const double* lcos,
                          double cos_lat) {
  double parameter = 0.0;
  std::size_t d = 0;
  for (; d < static_cast<std::size_t>(grades[0]); d++) {
    parameter += F[d] * modip[d];
  }
  double lat = cos_lat;
  for (std::size_t i = 1; i < order_count; i++) {
    for (int j = 0; j < grades[i]; j++) {
      parameter += modip[j] * lat * ((F[d] * lcos[i - 1]) + (F[d + 1] * lsin[i - 1]));
      d += 2;
    }
    lat *= cos_lat;
  }
  return parameter;
}

// Interpolated and Fourier coefficients for foF2 (CF2) and M(3000)F2 (Cm3).
void f2_fourier(const ccir_f2_table_t* f2, const ccir_fm3_table_t* fm3, double az,
                double utc_hours, double* CF2, double* Cm3) {
  const double s = az / 100.0;
  const double t = degree_to_rad(15.0 * utc_hours - 180.0);
  for (std::size_t i = 0; i < kF2FourierDegrees; i++) {
    double a[kF2Orders];
    for (std::size_t k = 0; k < kF2Orders; k++) {
      a[k] = (*f2)[0][i][k] * (1.0 - s) + (*f2)[1][i][k] * s;
    }
    double v = a[0];
    for (std::size_t k = 1; k <= kF2HarmonicsCf2; k++) {
      v += a[2 * k - 1] * std::sin(static_cast<double>(k) * t) +
           a[2 * k] * std::cos(static_cast<double>(k) * t);
    }
    CF2[i] = v;
  }
  for (std::size_t i = 0; i < kFm3FourierDegrees; i++) {
    double a[kFm3Orders];
    for (std::size_t k = 0; k < kFm3Orders; k++) {
      a[k] = (*fm3)[0][i][k] * (1.0 - s) + (*fm3)[1][i][k] * s;
    }
    double v = a[0];
    for (std::size_t k = 1; k <= kFm3HarmonicsCm3; k++) {
      v += a[2 * k - 1] * std::sin(static_cast<double>(k) * t) +
           a[2 * k] * std::cos(static_cast<double>(k) * t);
    }
    Cm3[i] = v;
  }
}

double e_layer_critical_freq(const position_t* pos, const NeQuickG_time_t* time, double az) {
  const angle_restricted_t decl = solar_get_declination(time);
  const double chi = solar_get_effective_zenith_angle(pos, time, &decl);
  const double ee = NeQuickG_exp(kELatFactor * pos->latitude.degree);
  const double seas = [&]() {
    switch (time->month) {
      case 1: case 2: case 11: case 12: return -1.0;
      case 3: case 4: case 9: case 10: return 0.0;
      default: return 1.0;  // 5..8
    }
  }();
  const double lat_param = seas * (ee - 1.0) / (ee + 1.0);
  double f = (kEConst1 - kEConst2 * lat_param) * std::sqrt(std::sqrt(az));
  f *= NeQuickG_exp(std::log(std::cos(degree_to_rad(chi))) * 0.6);
  return std::sqrt(f * f + kEConst4);
}

double f1_critical_freq(double foE, double foF2) {
  double f1 = NeQuickG_func_join(kF1Titheridge * foE, 0.0, kF1JoinFrac1, foE - 2.0);
  f1 = NeQuickG_func_join(0.0, f1, kF1JoinFrac1, foE - f1);
  f1 = NeQuickG_func_join(f1, kF1HeightConst * f1, kF1JoinFrac2,
                          (kF1HeightConst * foF2) - f1);
  return (f1 < kF1LowerLimitMhz) ? 0.0 : f1;
}

}  // namespace

bool layers_compute(int month, double utc_hours, double az, const position_t* pPosition,
                    layers_t* pOut) {
  NeQuickG_time_t time;
  NeQuickG_time_init(&time);
  if (!NeQuickG_time_set(&time, month, utc_hours)) {
    return false;
  }
  const ccir_f2_table_t* f2 = ccir_get_f2(month);
  const ccir_fm3_table_t* fm3 = ccir_get_fm3(month);
  if (f2 == nullptr || fm3 == nullptr) {
    return false;
  }

  double CF2[kF2FourierDegrees];
  double Cm3[kFm3FourierDegrees];
  f2_fourier(f2, fm3, az, utc_hours, CF2, Cm3);

  double modip_coeff[kModipCoeffCount];
  legendre_coeff_modip(modip_get_degree(pPosition), modip_coeff);
  double lsin[kLongCoeffCount];
  double lcos[kLongCoeffCount];
  legendre_coeff_longitude(pPosition->longitude, lsin, lcos);
  const double cos_lat = pPosition->latitude.cos;

  layers_t& L = *pOut;
  L.foE = e_layer_critical_freq(pPosition, &time, az);
  L.NmE = get_e_density(L.foE);
  L.hmE = kEMaxHeightKm;

  L.foF2 = legendre_expansion(CF2, kCritFreqGrades, 9, modip_coeff, lsin, lcos, cos_lat);
  L.NmF2 = get_e_density(L.foF2);
  double M = legendre_expansion(Cm3, kTransGrades, 7, modip_coeff, lsin, lcos, cos_lat);
  M = (M > 1.0) ? M : 1.0;
  L.m3000F2 = M;

  // hmF2 (Dudeney form with the foF2/foE term when foE is not negligible)
  double denom = M + kDudeneyConst4;
  if (L.foE >= 1.0e-30) {
    double ratio = L.foF2 / L.foE;
    double e_term = NeQuickG_func_join(ratio, kDudeneyJoinClipConst, kDudeneyJoinConst,
                                       ratio - kDudeneyJoinClipConst);
    denom += kDudeneyConst5 / (e_term - kDudeneyConst6);
  }
  const double M2 = M * M;
  const double num = kDudeneyConst1 * M * std::sqrt(((kDudeneyConst2 * M2) + 1.0) /
                                                    ((kDudeneyConst3 * M2) - 1.0));
  L.hmF2 = (num / denom) + kDudeneyConst7;

  // F2 bottom thickness
  const double grad = kF2GradConst1 *
                      NeQuickG_exp(kF2GradConst2 + (kF2GradConst3 * std::log(L.foF2 * L.foF2)) +
                                   (kF2GradConst4 * std::log(M)));
  L.B2bot = (kF2ThickBottomFactor * L.NmF2) / grad;

  // F1
  L.foF1 = f1_critical_freq(L.foE, L.foF2);
  L.NmF1 = get_e_density(L.foF1);
  L.hmF1 = (L.hmF2 + L.hmE) / 2.0;
  L.B1top = kF1ThickTopFactor * (L.hmF2 - L.hmF1);
  L.B1bot = kF1ThickBottomFactor * (L.hmF1 - L.hmE);

  // E
  L.BEbot = kEBottomKm;
  L.BEtop = (L.B1bot < kEMinTopKm) ? kEMinTopKm : L.B1bot;

  // Epstein amplitudes (spec 2.5.6, the reference iono_profile loop)
  L.ampF2 = 4.0 * L.NmF2;
  L.ampF1 = 4.0 * L.NmF1;
  L.ampE = 4.0 * L.NmE;
  if (L.foF1 < 0.5) {
    L.ampF1 = 0.0;
    L.ampE = 4.0 * (L.NmE - epstein(L.ampF2, L.hmF2, L.B2bot, L.hmE));
  } else {
    for (int i = 0; i < kAmpIterations; i++) {
      L.ampF1 = 4.0 * (L.NmF1 - epstein(L.ampF2, L.hmF2, L.B2bot, L.hmF1) -
                       epstein(L.ampE, L.hmE, L.BEtop, L.hmF1));
      L.ampF1 = NeQuickG_func_join(L.ampF1, 0.8 * L.NmF1, 1.0, L.ampF1 - 0.8 * L.NmF1);
      L.ampE = 4.0 * (L.NmE - epstein(L.ampF1, L.hmF1, L.B1bot, L.hmE) -
                      epstein(L.ampF2, L.hmF2, L.B2bot, L.hmE));
    }
  }
  L.ampE = NeQuickG_func_join(L.ampE, 0.05, 60.0, L.ampE - 0.005);
  return true;
}

}  // namespace nequickg
